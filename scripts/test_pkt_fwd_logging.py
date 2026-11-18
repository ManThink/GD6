"""编译真实转发器日志函数，验证长 JSON 的串口输出、换行和参数副本。"""

import json
import subprocess
import tempfile
import unittest
from pathlib import Path

import tccbox

from scripts.test_pkt_fwd_thread_resources import function_body

ROOT = Path(__file__).resolve().parents[1]
PACKET = {
    "jver": 1, "tmst": 266172344, "time": "2026-11-18T07:26:59.484918Z",
    "chan": 1, "rfch": 0, "freq": 470.5, "mid": 0, "stat": 1,
    "modu": "LORA", "datr": "SF12BW125", "codr": "4/5", "rssis": -68,
    "lsnr": 5.2, "foff": 14, "rssi": -68, "size": 17, "data": "gAAAAAAAAAAAAAAAAAAAAAA=",
}


class PktFwdLoggingTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="gd6-pktfwd-log-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.build = Path(cls.temp.name)
        source = (ROOT / "components/packet_forwarder/src/pkt_fwd.c").read_text(encoding="utf-8")
        functions = ["static pkt_fwd_log_sink_t s_log_sink = NULL;"]
        for signature in (
            "void pkt_fwd_set_log_sink(pkt_fwd_log_sink_t sink)",
            "int pkt_fwd_log_printf(const char *fmt, ...)",
        ):
            name = signature.split("(")[0].split()[-1]
            functions.append(signature + function_body(source, name))
        (cls.build / "pkt_fwd_log.inc").write_text("\n".join(functions), encoding="utf-8")
        cls.payload = json.dumps({"rxpk": [PACKET]}, separators=(",", ":"))
        cls.batch = json.dumps({"rxpk": [PACKET] * 40}, separators=(",", ":"))
        (cls.build / "log_payloads.inc").write_text(
            f"static const char payload[] = {json.dumps(cls.payload)};\n"
            f"static const char batch[] = {json.dumps(cls.batch)};\n", encoding="utf-8",
        )

    def run_case(self, name):
        result = subprocess.run(
            [str(tccbox.tcc_bin_path()), f"-I{tccbox.tcc_include_dir()}",
             f"-L{tccbox.tcc_lib_dir()}", f"-I{self.build}", "-run",
             str(ROOT / "scripts/pkt_fwd_host/test_logging.c"), name],
            capture_output=True, text=True, timeout=15,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("ok", result.stderr)
        return result.stdout

    def test_短日志和多类型参数保持原样(self):
        self.assertEqual(self.run_case("short"), "INFO: count=7 temp=2.50 text=ok %\n")

    def test_用户场景的长JSON完整且后续日志另起一行(self):
        self.assertGreater(len(self.payload), 255)
        output = self.run_case("json")
        self.assertEqual(output, f"\nJSON up: {self.payload}\nINFO: next line\n")
        self.assertEqual(json.loads(output.splitlines()[1][9:]), {"rxpk": [PACKET]})

    def test_多包JSON超过8KiB也不受打印缓冲限制(self):
        self.assertGreater(len(self.batch), 8192)
        self.assertEqual(self.run_case("batch"), f"\nJSON up: {self.batch}\nINFO: next line\n")

    def test_未注册网页镜像时仍完整打印(self):
        self.assertEqual(self.run_case("no_sink"), self.payload + "\n")

    def test_并发打印保留每条长日志和换行(self):
        lines = self.run_case("concurrent").splitlines()
        self.assertEqual(len(lines), 80)
        for worker in (0, 1):
            self.assertEqual(lines.count(f"worker={worker},{self.payload},END"), 40)

    def test_串口输出失败返回错误但网页镜像仍完整(self):
        self.assertEqual(self.run_case("io_error"), "")


if __name__ == "__main__":
    unittest.main()
