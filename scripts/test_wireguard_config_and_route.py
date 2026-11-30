"""Host 与源码契约测试：WireGuard 配置校验、路由表策略与系统集成边界。"""

import re
import subprocess
import tempfile
import unittest
from pathlib import Path

import tccbox


ROOT = Path(__file__).resolve().parents[1]
WG_SRC = ROOT / "components" / "esp_wireguard" / "src"
PARSON = ROOT / "components" / "sx1302_hal" / "parson"
SRC = ROOT / "src"
HOST = ROOT / "scripts" / "wireguard_host"


def function_body(source: str, name: str) -> str:
    match = re.search(rf"\b{re.escape(name)}\s*\([^;]*?\)\s*\{{", source, re.S)
    if not match:
        raise AssertionError(f"找不到函数 {name}")
    start = match.end() - 1
    depth = 0
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"函数 {name} 的花括号不完整")


class WireGuardConfigAndRouteTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.tmp = tempfile.TemporaryDirectory(prefix="gd6-wg-cfg-")
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.out = Path(cls.tmp.name) / "test_config_route.exe"

        tcc = Path(tccbox.tcc_bin_path())
        cmd = [
            str(tcc),
            "-DWIREGUARD_HOST_TEST",
            f"-I{WG_SRC}",
            f"-I{SRC}",
            f"-I{PARSON}",
            f"-I{tccbox.tcc_include_dir()}",
            f"-L{tccbox.tcc_lib_dir()}",
            "-o",
            str(cls.out),
            str(PARSON / "parson.c"),
            str(WG_SRC / "crypto" / "wg_crypto_util.c"),
            str(WG_SRC / "crypto" / "wg_blake2s.c"),
            str(WG_SRC / "crypto" / "wg_chachapoly.c"),
            str(WG_SRC / "crypto" / "wg_x25519.c"),
            str(WG_SRC / "wireguard_proto.c"),
            str(WG_SRC / "wireguard_route.c"),
            str(SRC / "wireguard_config.c"),
            str(HOST / "test_config_route.c"),
        ]
        subprocess.run(cmd, check=True, cwd=HOST)

    def test_host_config_and_route_binary(self) -> None:
        cfg_file = Path(self.tmp.name) / "wireguard_config.json"
        result = subprocess.run(
            [str(self.out), str(cfg_file)],
            cwd=HOST,
            capture_output=True,
            text=True,
            timeout=15,
        )
        if result.returncode != 0:
            self.fail(result.stderr or result.stdout or f"exit {result.returncode}")
        self.assertIn("ok", result.stdout)

    def test_factory_defaults_sync_across_four_files(self) -> None:
        self.assertTrue((ROOT / "data" / "wireguard_config.json").is_file())
        self.assertIn('"wireguard_config.json"', (ROOT / "scripts/embed_defaults_copy.py").read_text(encoding="utf-8"))
        self.assertIn(".embed_gen/wireguard_config.json", (ROOT / "platformio.ini").read_text(encoding="utf-8"))
        cmake = (ROOT / "src/CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(".embed_gen/wireguard_config.json", cmake)
        self.assertIn("esp_wireguard", cmake)
        factory = (ROOT / "src/factory_reset.c").read_text(encoding="utf-8")
        self.assertIn("_binary_wireguard_config_json_start", factory)
        self.assertIn('"/spiffs/wireguard_config.json"', factory)

    def test_sdkconfig_and_httpd_handler_budget(self) -> None:
        sdk = (ROOT / "sdkconfig.defaults").read_text(encoding="utf-8")
        m_stack = re.search(r"CONFIG_LWIP_TCPIP_TASK_STACK_SIZE=(\d+)", sdk)
        self.assertIsNotNone(m_stack)
        self.assertGreaterEqual(int(m_stack.group(1)), 6144)
        m_udp = re.search(r"CONFIG_LWIP_MAX_UDP_PCBS=(\d+)", sdk)
        self.assertIsNotNone(m_udp)
        self.assertGreaterEqual(int(m_udp.group(1)), 20)

        web = (ROOT / "src/web_server.c").read_text(encoding="utf-8")
        body = function_body(web, "web_server_start")
        m_max = re.search(r"cfg\.max_uri_handlers\s*=\s*(\d+)\s*;", body)
        self.assertIsNotNone(m_max)
        registered = len(re.findall(r"\bregister_handler\s*\(", body))
        self.assertGreaterEqual(int(m_max.group(1)), registered)

    def test_main_registers_sta_sntp_and_wireguard_startup(self) -> None:
        main = (ROOT / "src/main.c").read_text(encoding="utf-8")
        self.assertIn("IP_EVENT_STA_GOT_IP, sntp_on_ip", main)
        self.assertIn("wireguard_vpn_init()", main)
        self.assertGreaterEqual(main.count("wireguard_vpn_wait_ready("), 2)

    def test_config_rpc_dispatches_wireguard_and_protects_status_domain(self) -> None:
        rpc = (ROOT / "src/config_rpc.c").read_text(encoding="utf-8")
        get_body = function_body(rpc, "config_rpc_get")
        set_body = function_body(rpc, "config_rpc_set")
        self.assertIn('strcmp(domain, "wireguard") == 0', get_body)
        self.assertIn('strcmp(domain, "wireguard_status") == 0', get_body)
        self.assertIn('strcmp(domain, "wireguard") == 0', set_body)
        self.assertNotIn('"wireguard_status"', set_body)

        wg_get = function_body(rpc, "cr_wireguard_get")
        self.assertNotIn('"private_key"', wg_get)
        self.assertIn('"private_key_set"', wg_get)
        self.assertIn('"preshared_key_set"', wg_get)


if __name__ == "__main__":
    unittest.main()
