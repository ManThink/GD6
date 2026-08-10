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
        settings = function_body(self.wifi, "load_ap_settings_from_file")
        self.assertNotIn('json_object_get_string(ap, "ssid")', settings)

    def test_保存与重新应用均不接受可变SSID(self) -> None:
        declaration = re.search(
            r"wifi_ap_config_save\s*\((.*?)\);", self.header, re.DOTALL
        )
        self.assertIsNotNone(declaration)
        self.assertNotIn("ssid", declaration.group(1))
        save = function_body(self.wifi, "wifi_ap_config_save")
        reapply = function_body(self.wifi, "ap_reapply_task")
        self.assertIn('json_object_remove(ap, "ssid")', save)
        self.assertNotIn('json_object_set_string(ap, "ssid"', save)
        self.assertIn("generate_ap_ssid", reapply)

    def test_RPC忽略旧客户端顶层SSID(self) -> None:
        setter = function_body(self.rpc, "cr_wifi_set")
        self.assertNotIn('json_object_get_string(j, "ssid")', setter)
        self.assertIn(
            "wifi_ap_config_save(password, channel, max_conn)",
            setter,
        )

    def test_出厂配置不再包含AP的SSID字段(self) -> None:
        self.assertNotIn("ssid", self.default_config["wifi_ap"])
        self.assertIn("ssid", self.default_config["wifi_sta"])


if __name__ == "__main__":
    unittest.main()
