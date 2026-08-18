"""WiFi AP 必须根据 GatewayID 生成只读 SSID 的源码合约测试。"""

import json
import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def function_body(source: str, name: str) -> str:
    match = re.search(
        rf"(?:static\s+)?[^\n;]*\b{re.escape(name)}\s*\([^;]*?\)\s*\{{",
        source,
        flags=re.DOTALL,
    )
    if not match:
        raise AssertionError(f"未找到函数 {name}")
    depth = 1
    for index in range(match.end(), len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[match.end():index]
    raise AssertionError(f"函数 {name} 未闭合")


class WifiApGatewaySsidTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.wifi = (ROOT / "src/wifi_ap.c").read_text(encoding="utf-8")
        cls.header = (ROOT / "src/wifi_ap.h").read_text(encoding="utf-8")
        cls.rpc = (ROOT / "src/config_rpc.c").read_text(encoding="utf-8")
        cls.default_config = json.loads(
            (ROOT / "data/wifi_ap.json").read_text(encoding="utf-8")
        )

    def test_从global_conf读取并生成大写唯一SSID(self) -> None:
        loader = function_body(self.wifi, "load_ap_ssid_from_gateway_id")
        formatter = function_body(self.wifi, "format_ap_ssid")
        self.assertIn('json_parse_file_with_comments("/spiffs/global_conf.json")', loader)
        self.assertIn('json_object_get_string(gateway, "gateway_ID")', loader)
        self.assertIn("WIFI_AP_GATEWAY_ID_LEN", formatter)
        self.assertIn("WIFI_AP_SSID_PREFIX", formatter)
        self.assertIn("ch - ('a' - 'A')", formatter)

    def test_非法GatewayID回退但不恢复配置SSID(self) -> None:
        generator = function_body(self.wifi, "generate_ap_ssid")
        self.assertIn("load_ap_ssid_from_gateway_id", generator)
        self.assertIn("WIFI_AP_DEFAULT_SSID", generator)
        desired = (ROOT / "src/wifi_desired.c").read_text(encoding="utf-8")
        loader = function_body(desired, "load_state")
        self.assertNotIn('json_object_get_string(ap, "ssid")', loader)

    def test_保存与重新应用均不接受可变SSID(self) -> None:
        desired = (ROOT / "src/wifi_desired.c").read_text(encoding="utf-8")
        persist = function_body(desired, "persist_state")
        self.assertNotIn('json_object_set_string(ap, "ssid"', persist)
        apply = function_body(self.wifi, "apply_from_state")
        self.assertIn("generate_ap_ssid", apply)

    def test_RPC忽略旧客户端顶层SSID(self) -> None:
        setter = function_body(self.rpc, "cr_wifi_set")
        self.assertNotIn('json_object_get_string(j, "ssid")', setter)
        self.assertIn("wifi_desired_set", setter)

    def test_出厂配置不再包含AP的SSID字段(self) -> None:
        self.assertNotIn("ssid", self.default_config["wifi_ap"])
        self.assertIn("ssid", self.default_config["wifi_sta"])

    def test_hostname使用AP的SSID(self) -> None:
        declaration = re.search(
            r"wifi_ap_apply_hostname\s*\((.*?)\);", self.header, re.DOTALL
        )
        self.assertIsNotNone(declaration)
        self.assertIn("esp_netif_t", declaration.group(1))
        apply = function_body(self.wifi, "wifi_ap_apply_hostname")
        self.assertIn("generate_ap_ssid", apply)
        self.assertIn("esp_netif_set_hostname", apply)
        init = function_body(self.wifi, "wifi_ap_init")
        radio = function_body(self.wifi, "apply_from_state")
        self.assertIn("esp_wifi_start", radio)
        self.assertIn("wifi_ap_apply_hostname(s_ap_netif)", init)
        self.assertIn("wifi_ap_apply_hostname(s_sta_netif)", init)
        self.assertLess(
            init.index("wifi_ap_apply_hostname(s_ap_netif)"),
            init.index("s_initialized = true"),
        )
        self.assertLess(
            init.index("wifi_ap_apply_hostname(s_sta_netif)"),
            init.index("s_initialized = true"),
        )

    def test_以太网与4G在DHCP前套用AP_SSID作hostname(self) -> None:
        eth = (ROOT / "src/ethernet_w5500.c").read_text(encoding="utf-8")
        cell = (ROOT / "src/cellular_4g.c").read_text(encoding="utf-8")
        eth_init = function_body(eth, "ethernet_w5500_init")
        bringup = function_body(cell, "bringup_modem")
        self.assertIn('#include "wifi_ap.h"', eth)
        self.assertIn('#include "wifi_ap.h"', cell)
        self.assertLess(
            eth_init.index("wifi_ap_apply_hostname(s_eth_netif)"),
            eth_init.index("esp_eth_start("),
        )
        self.assertIn("wifi_ap_apply_hostname(ppp_netif)", bringup)

    def test_编译默认hostname不再是espressif(self) -> None:
        defaults = (ROOT / "sdkconfig.defaults").read_text(encoding="utf-8")
        board = (ROOT / "sdkconfig.esp32-s3-devkitc-1").read_text(encoding="utf-8")
        self.assertIn('CONFIG_LWIP_LOCAL_HOSTNAME="GD6"', defaults)
        self.assertIn('CONFIG_LWIP_LOCAL_HOSTNAME="GD6"', board)
        self.assertNotIn('CONFIG_LWIP_LOCAL_HOSTNAME="espressif"', board)


if __name__ == "__main__":
    unittest.main()
