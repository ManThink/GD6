"""Host 测试：有线静态 IP 且 PHY 未连接时，默认路由不得占用 ETH。"""

import subprocess
import unittest
from pathlib import Path

import tccbox


ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "scripts" / "net_route_host"
STUBS = HOST / "stubs"
SRC = ROOT / "src"
OUT = HOST / "test_static_ip_unplugged.exe"


def compile_host() -> None:
    tcc = Path(tccbox.tcc_bin_path())
    cmd = [
        str(tcc),
        f"-I{STUBS}",
        f"-I{SRC}",
        f"-I{tccbox.tcc_include_dir()}",
        f"-L{tccbox.tcc_lib_dir()}",
        "-o",
        str(OUT),
        str(SRC / "net_route_mgr.c"),
        str(HOST / "stubs.c"),
        str(HOST / "test_static_ip_unplugged.c"),
    ]
    subprocess.run(cmd, check=True, cwd=HOST)


class NetRouteStaticIpUnpluggedHostTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        compile_host()
        cls.route = (ROOT / "src" / "net_route_mgr.c").read_text(encoding="utf-8")
        cls.eth = (ROOT / "src" / "ethernet_w5500.c").read_text(encoding="utf-8")

    def test_host_binary(self) -> None:
        result = subprocess.run([str(OUT)], cwd=HOST, capture_output=True, text=True)
        if result.returncode != 0:
            self.fail(result.stderr or result.stdout or f"exit {result.returncode}")
        self.assertIn("ok", result.stdout)

    def test_eth_usable_requires_phy_link(self) -> None:
        self.assertIn("s.eth_link_up && netif_has_ip(s.eth)", self.route)
        self.assertIn("eth_usable()", self.route)

    def test_w5500_link_events_notify_route_mgr(self) -> None:
        self.assertIn("net_route_mgr_set_eth_link_up(true)", self.eth)
        self.assertGreaterEqual(self.eth.count("net_route_mgr_set_eth_link_up(false)"), 3)


if __name__ == "__main__":
    unittest.main()
