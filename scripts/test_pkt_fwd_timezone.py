"""验证串口本地时间与上报 UTC 时间不会混用时区标签。"""

from datetime import datetime, timezone
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

import tccbox

from scripts.test_pkt_fwd_thread_resources import function_body


ROOT = Path(__file__).resolve().parents[1]


class PacketForwarderTimezoneTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (ROOT / "components/packet_forwarder/src/lora_pkt_fwd.c").read_text(encoding="utf-8")
        cls.main = function_body(cls.source, "lora_pkt_fwd_main")
        cls.up = function_body(cls.source, "thread_up")

    def run_format(self, zone, utc, expected_local):
        epoch = int(datetime.fromisoformat(utc).replace(tzinfo=timezone.utc).timestamp())
        declarations = "\n".join(re.findall(
            r"char (?:stat_timestamp|log_timestamp)\[\d+\];", self.main,
        ))
        block = re.search(r"t = time\(NULL\);\s*\{.*?\}", self.main, re.S).group()
        source = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <assert.h>
static struct tm *gmtime_r(const time_t *value, struct tm *out) {
    *out = *gmtime(value);
    return out;
}
static struct tm *localtime_r(const time_t *value, struct tm *out) {
    *out = *localtime(value);
    return out;
}
'''
        source += f"\n#define time(...) ((time_t){epoch}LL)\n"
        source += 'int main(void) {\n'
        source += f'assert(_putenv("TZ={zone}") == 0);\n_tzset();\ntime_t t;\n'
        source += declarations + '\n' + block + '\n'
        source += f'assert(strcmp(stat_timestamp, "{utc} GMT") == 0);\n'
        # Windows CRT 的 %z 与 newlib 不同；主机验证日期、时间与名称，固件使用 %z 输出数值偏移。
        source += f'assert(strncmp(log_timestamp, "{expected_local} ", {len(expected_local) + 1}) == 0);\n'
        source += 'puts("ok");\nreturn 0;\n}\n'
        with tempfile.TemporaryDirectory(prefix="gd6-timezone-test-") as directory:
            path = Path(directory) / "timezone.c"
            path.write_text(source, encoding="utf-8")
            result = subprocess.run(
                [str(tccbox.tcc_bin_path()), f"-I{tccbox.tcc_include_dir()}",
                 f"-L{tccbox.tcc_lib_dir()}", "-run", str(path)],
                capture_output=True, text=True, timeout=10,
            )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_用户日志中的UTC时间在串口显示为北京时间(self):
        self.run_format("CST-8", "2026-11-18 06:21:24", "2026-11-18 14:21:24 CST")

    def test_本地日期跨天不改变上报UTC日期(self):
        self.run_format("CST-8", "2026-11-18 20:21:24", "2026-11-19 04:21:24 CST")

    def test_系统时区为UTC时上报标签仍明确为GMT(self):
        self.run_format("UTC0", "2026-11-18 06:21:24", "2026-11-18 06:21:24 UTC")

    def test_半小时时区和负偏移不改变上报UTC(self):
        self.run_format("UTC-5:30", "2026-11-18 20:21:24", "2026-11-19 01:51:24 UTC")
        self.run_format("UTC5", "2026-11-18 02:21:24", "2026-11-17 21:21:24 UTC")

    def test_串口与上报使用各自时间字段(self):
        self.assertIn('printf("\\n##### %s #####\\n", log_timestamp)', self.main)
        reports = re.findall(r"snprintf\(status_report,.*?;", self.main)
        self.assertEqual(len(reports), 2)
        for report in reports:
            self.assertIn(", stat_timestamp,", report)
            self.assertNotIn("log_timestamp", report)
        self.assertRegex(self.up, r"strftime\(stat_timestamp,.*?localtime_r\(&t,")
        self.assertIn('"%Y-%m-%d %H:%M:%S %Z %z", localtime_r', self.main)
        self.assertIn('"%Y-%m-%d %H:%M:%S %Z %z", localtime_r', self.up)
        # rxpk.time 的 Z 后缀表示 UTC，仍应由 gmtime_r 生成。
        self.assertEqual(self.up.count("gmtime_r(&(pkt_utc_time.tv_sec)"), 2)

    def test_HAL的UTC调试记录不使用全局时区标签(self):
        source = (ROOT / "components/sx1302_hal/src/loragw_debug.c").read_text(encoding="utf-8")
        body = function_body(source, "dbg_log_buffer_to_file")
        self.assertIn('"%Y-%m-%d %H:%M:%S GMT", gmtime(&t)', body)
        self.assertNotIn("%Z", re.search(r"strftime\(.*?;", body).group())


if __name__ == "__main__":
    unittest.main()
