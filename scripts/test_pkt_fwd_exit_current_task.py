"""Host 测试：pkt_fwd wrapper 任务 abort 不得调用 pthread_exit。"""

import subprocess
import unittest
from pathlib import Path

import tccbox


ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "scripts" / "pkt_fwd_host"
SRC = ROOT / "components" / "packet_forwarder" / "src"
OUT = HOST / "test_exit_current_task.exe"


def compile_host() -> None:
    tcc = Path(tccbox.tcc_bin_path())
    cmd = [
        str(tcc),
        f"-I{SRC}",
        f"-I{tccbox.tcc_include_dir()}",
        f"-L{tccbox.tcc_lib_dir()}",
        "-o",
        str(OUT),
        str(HOST / "test_exit_current_task.c"),
    ]
    subprocess.run(cmd, check=True, cwd=HOST)


class PktFwdExitCurrentTaskHostTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        compile_host()

    def test_host_binary(self) -> None:
        result = subprocess.run([str(OUT)], cwd=HOST, capture_output=True, text=True)
        if result.returncode != 0:
            self.fail(result.stderr or result.stdout or f"exit {result.returncode}")
        self.assertIn("ok", result.stdout)
        self.assertIn("Failed to find pthread for current task", result.stderr)


if __name__ == "__main__":
    unittest.main()
