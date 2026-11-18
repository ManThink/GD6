"""编译实际 NTP 函数，验证槽位更新、任务退出和配置事务并发。"""

import re
import subprocess
import tempfile
import unittest
from pathlib import Path

import tccbox

from scripts.test_pkt_fwd_thread_resources import function_body


ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "scripts/ntp_host/test_lifecycle.c"
PARSON = ROOT / "components/sx1302_hal/parson"


class NtpLifecycleTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="gd6-ntp-test-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.build = Path(cls.temp.name)
        source = (ROOT / "src/ethernet_w5500.c").read_text(encoding="utf-8")
        start = source.index("_Static_assert(CONFIG_LWIP_SNTP_MAX_SERVERS")
        end = source.index("static esp_err_t http_event_cb", start)
        (cls.build / "ntp_runtime.inc").write_text(source[start:end], encoding="utf-8")

        header = (ROOT / "src/ethernet_w5500.h").read_text(encoding="utf-8")
        definitions = re.findall(
            r"^#define (?:W5500_SNTP_\w+|W5500_TIMEZONE|NTP_\w+)[^\r\n]*",
            header,
            re.M,
        )
        (cls.build / "ntp_constants.h").write_text("\n".join(definitions), encoding="utf-8")

        rpc = (ROOT / "src/config_rpc.c").read_text(encoding="utf-8")
        signatures = (
            "static JSON_Status json_serialize_to_file_checked(const JSON_Value *value, const char *filename)",
            "static esp_err_t respond(char **resp, int *status, int code, JSON_Value *body)",
            "static esp_err_t respond_err(char **resp, int *status, int code, const char *msg)",
            "static esp_err_t cr_ntp_get(char **resp, int *status)",
            "static esp_err_t cr_ntp_set(const char *body, char **resp, int *status)",
        )
        bodies = []
        for signature in signatures:
            name = signature.split("(", 1)[0].split()[-1]
            bodies.append(signature + function_body(rpc, name))
        (cls.build / "ntp_rpc.inc").write_text("\n".join(bodies), encoding="utf-8")

    def run_case(self, name):
        with tempfile.TemporaryDirectory(dir=self.build) as work:
            result = subprocess.run(
                [
                    str(tccbox.tcc_bin_path()),
                    f"-I{tccbox.tcc_include_dir()}",
                    f"-L{tccbox.tcc_lib_dir()}",
                    f"-I{self.build}",
                    f"-I{PARSON}",
                    "-run", str(HOST), name,
                ],
                cwd=work, capture_output=True, text=True, timeout=15,
            )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("ok", result.stdout)

    def test_服务器缩减后所有槽位均有效且退出后名字仍有效(self):
        self.run_case("servers")

    def test_初始化失败和同步超时均释放调用锁(self):
        self.run_case("sync_failures")

    def test_任务退出后再唤醒不会访问任务句柄(self):
        self.run_case("exit_wakeup")

    def test_同步中修改配置必须重新同步新代数(self):
        self.run_case("generation")

    def test_配置变更打断失败退避(self):
        self.run_case("backoff")

    def test_并发保存按事务顺序应用各自配置(self):
        self.run_case("concurrent_writes")

    def test_配置读取等待完整写入事务(self):
        self.run_case("concurrent_read")

    def test_写入失败不通知且释放配置锁(self):
        self.run_case("write_failure")

    def test_时区立即应用重启恢复且对时不会重置(self):
        self.run_case("timezone")

    def test_拒绝非法时区且不修改当前配置(self):
        self.run_case("invalid_timezone")

    def test_时区保存或应用失败不会误报成功(self):
        self.run_case("timezone_failure")

    def test_前后端支持的时区选项一致(self):
        source = (ROOT / "src/ethernet_w5500.c").read_text(encoding="utf-8")
        body = function_body(source, "ethernet_w5500_ntp_timezone_valid")
        backend = set(re.findall(r'"((?:UTC|CST)[^\"]+)"', body))
        frontend = (ROOT / "frontend/src/features/ntp/timezones.ts").read_text(encoding="utf-8")
        offsets = [int(value) for value in re.findall(r"-?\d+", frontend.split("[")[1].split("]")[0])]
        values = set()
        for offset in offsets:
            hours, minutes = divmod(abs(offset), 60)
            suffix = f":{minutes:02d}" if minutes else ""
            values.add("CST-8" if offset == 480 else f"UTC{'-' if offset > 0 else ''}{hours}{suffix}")
        self.assertEqual(values, backend)

    def test_启动时在网络任务前恢复时区(self):
        main = (ROOT / "src/main.c").read_text(encoding="utf-8")
        self.assertLess(main.index("bool spiffs_ok ="), main.index("ethernet_w5500_ntp_init_timezone()"))
        self.assertLess(main.index("ethernet_w5500_ntp_init_timezone()"), main.index("wifi_desired_boot()"))


if __name__ == "__main__":
    unittest.main()
