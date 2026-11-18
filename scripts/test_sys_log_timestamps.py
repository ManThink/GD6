"""编译真实日志实现，验证本地时间、原始串口输出及并发前缀的完整性。"""

import re
import subprocess
import tempfile
import unittest
from pathlib import Path

import tccbox

from scripts.test_pkt_fwd_thread_resources import function_body

ROOT = Path(__file__).resolve().parents[1]


class SysLogTimestampTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="gd6-sys-log-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.build = Path(cls.temp.name)
        for source, target in (("src/sys_log.h", "sys_log_types.inc"), ("src/sys_log.c", "sys_log_runtime.inc")):
            text = (ROOT / source).read_text(encoding="utf-8")
            text = re.sub(r"^#(?:include|pragma)[^\n]*\n", "", text, flags=re.M)
            (cls.build / target).write_text(text, encoding="utf-8")
        wrapper = (ROOT / "components/packet_forwarder/src/pkt_fwd.c").read_text(encoding="utf-8")
        functions = ["static pkt_fwd_log_sink_t s_log_sink = NULL;"]
        for signature in ("void pkt_fwd_set_log_sink(pkt_fwd_log_sink_t sink)", "int pkt_fwd_log_printf(const char *fmt, ...)"):
            name = signature.split("(")[0].split()[-1]
            functions.append(signature + function_body(wrapper, name))
        (cls.build / "pkt_fwd_log.inc").write_text("\n".join(functions), encoding="utf-8")
        web = (ROOT / "src/web_server.c").read_text(encoding="utf-8")
        functions = []
        for signature in (
            "static const char *log_level_str(char l)",
            "static char *log_entry_json(const sys_log_entry_t *entry)",
            "static esp_err_t api_logs_get(httpd_req_t *req)",
            "static esp_err_t api_logs_download_get(httpd_req_t *req)",
        ):
            name = signature.split("(")[0].split()[-1].lstrip("*")
            functions.append(signature + function_body(web, name))
        (cls.build / "log_http.inc").write_text("\n".join(functions), encoding="utf-8")

    def run_case(self, name):
        result = subprocess.run(
            [str(tccbox.tcc_bin_path()), f"-I{tccbox.tcc_include_dir()}",
             f"-L{tccbox.tcc_lib_dir()}", f"-I{self.build}", f"-I{ROOT / 'components/sx1302_hal/parson'}", "-run",
             str(ROOT / "scripts/sys_log_host/test_timestamps.c"), name],
            capture_output=True, text=True, timeout=15,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("ok", result.stdout)

    def test_未对时保留启动毫秒而不显示1970(self):
        self.run_case("unsynced")

    def test_本地时区变更仅影响新日志并保留原始字段(self):
        self.run_case("timezone")

    def test_长日志完整保存且竞争不丢失串口全文(self):
        self.run_case("long_busy")

    def test_并发打印的前缀和正文不会交错(self):
        self.run_case("concurrent")

    def test_转发器多行日志也记录采集时的本地时间(self):
        self.run_case("pktfwd")

    def test_150KiB_JSON经串口网页接口和下载后保持完整(self):
        self.run_case("full_json")

    def test_缓存按整条淘汰且清空不破坏在途快照(self):
        self.run_case("snapshot_budget")

    def test_字节分页和条数分页均不跳过未读日志(self):
        self.run_case("pagination")

    def test_分配失败和HTTP发送失败都能正确释放引用(self):
        self.run_case("failure_cleanup")

    def test_API和下载包含采集时的时间字段(self):
        source = (ROOT / "src/web_server.c").read_text(encoding="utf-8")
        self.assertIn('json_object_set_string(obj, "local_time", entry->local_time)',
                      function_body(source, "log_entry_json"))
        download = function_body(source, "api_logs_download_get")
        self.assertIn("ents[i]->local_time", download)
        self.assertIn("ents[i]->ts_ms", download)
        self.assertNotIn("localtime", download)


if __name__ == "__main__":
    unittest.main()
