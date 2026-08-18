"""Host 测试：编译并运行 Wi-Fi 期望态提交 seam。"""

import subprocess
import sys
import unittest
from pathlib import Path

import tccbox


ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "scripts" / "wifi_desired_host"
SRC = ROOT / "src"
PARSON = ROOT / "components" / "sx1302_hal" / "parson"
OUT = HOST / "test_commit.exe"


def compile_host() -> None:
    tcc = Path(tccbox.tcc_bin_path())
    cmd = [
        str(tcc),
        "-DWIFI_DESIRED_HOST_TEST",
        f"-I{SRC}",
        f"-I{PARSON}",
        f"-I{tccbox.tcc_include_dir()}",
        f"-L{tccbox.tcc_lib_dir()}",
        "-o",
        str(OUT),
        str(SRC / "wifi_desired.c"),
        str(PARSON / "parson.c"),
        str(HOST / "test_commit.c"),
    ]
    subprocess.run(cmd, check=True, cwd=HOST)


class WifiDesiredCommitHostTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        compile_host()

    def test_host_binary(self) -> None:
        result = subprocess.run([str(OUT)], cwd=HOST, capture_output=True, text=True)
        if result.returncode != 0:
            self.fail(result.stderr or result.stdout or f"exit {result.returncode}")


if __name__ == "__main__":
    unittest.main()
