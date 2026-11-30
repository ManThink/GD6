"""无鉴权 GET /api/device/info 设备的源码边界与安全合约测试。"""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def function_body(source: str, name: str) -> str:
    match = re.search(rf"\b{re.escape(name)}\s*\([^;]*?\)\s*\{{", source, re.S)
    if not match:
        raise AssertionError(f"找不到函数 {name}")
    start = match.end() - 1
    depth = 0
    index = start
    length = len(source)
    while index < length:
        ch = source[index]
        if ch == "/" and index + 1 < length and source[index + 1] == "/":
            newline = source.find("\n", index + 2)
            index = length if newline < 0 else newline + 1
            continue
        if ch == "/" and index + 1 < length and source[index + 1] == "*":
            end_comment = source.find("*/", index + 2)
            index = length if end_comment < 0 else end_comment + 2
            continue
        if ch in ('"', "'"):
            quote = ch
            index += 1
            while index < length:
                if source[index] == "\\":
                    index += 2
                    continue
                if source[index] == quote:
                    index += 1
                    break
                index += 1
            continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
        index += 1
    raise AssertionError(f"函数 {name} 的花括号不完整")


class DeviceInfoApiContractTest(unittest.TestCase):
    EXPECTED_STRING_FIELDS = {
        "model",
        "gateway_id",
        "mac",
        "firmware",
        "build_date",
        "chip_model",
        "region",
        "driver",
        "sdk_version",
    }
    EXPECTED_NUMBER_FIELDS = {
        "uptime_seconds",
    }
    FORBIDDEN_SENSITIVE_FIELDS = {
        "password",
        "password_set",
        "token",
        "private_key",
        "preshared_key",
        "server_address",
        "ip",
        "netmask",
        "gateway",
        "sta_ssid",
        "sta_ip",
        "imei",
        "iccid",
    }
    PUBLIC_API_ROUTES = {
        ("HTTP_POST", "/api/login"),
        ("HTTP_POST", "/api/logout"),
        ("HTTP_GET", "/api/device/info"),
    }

    @classmethod
    def setUpClass(cls) -> None:
        cls.web = (ROOT / "src/web_server.c").read_text(encoding="utf-8")

    def test_路由注册在静态通配之前且未超处理器上限(self) -> None:
        start_body = function_body(self.web, "web_server_start")
        regs = re.findall(
            r'register_handler\(s_server,\s*"([^"]+)",\s*(\w+),\s*(\w+)\)',
            start_body,
        )
        max_match = re.search(r"\bcfg\.max_uri_handlers\s*=\s*(\d+)\s*;", start_body)
        self.assertIsNotNone(max_match)
        self.assertLessEqual(len(regs), int(max_match.group(1)))

        target = ("/api/device/info", "HTTP_GET", "api_device_info_get")
        self.assertIn(target, regs)
        static_target = ("/*", "HTTP_GET", "static_handler")
        self.assertIn(static_target, regs)
        self.assertLess(regs.index(target), regs.index(static_target))

    def test_device_info无鉴权且仅返回约定的非敏感字段(self) -> None:
        body = function_body(self.web, "api_device_info_get")
        self.assertNotIn("WEB_AUTH_GUARD", body)
        self.assertNotIn("web_check_auth", body)

        string_fields = set(
            re.findall(r'json_object_set_string\s*\(\s*o\s*,\s*"([^"]+)"', body)
        )
        number_fields = set(
            re.findall(r'json_object_set_number\s*\(\s*o\s*,\s*"([^"]+)"', body)
        )
        bool_fields = set(
            re.findall(r'json_object_set_boolean\s*\(\s*o\s*,\s*"([^"]+)"', body)
        )

        self.assertEqual(string_fields, self.EXPECTED_STRING_FIELDS)
        self.assertEqual(number_fields, self.EXPECTED_NUMBER_FIELDS)
        self.assertEqual(bool_fields, set())

        all_fields = string_fields | number_fields | bool_fields
        self.assertTrue(all_fields.isdisjoint(self.FORBIDDEN_SENSITIVE_FIELDS))

    def test_device_info具备默认值回退与失败释放逻辑(self) -> None:
        body = function_body(self.web, "api_device_info_get")
        self.assertIn('model      = "GD6"', body)
        self.assertIn('region     = "CN470"', body)
        self.assertIn("UPLINK_PKTFWD", body)
        self.assertIn("uplink_driver_parse(", body)
        self.assertIn("uplink_driver_str(", body)
        self.assertIn("esp_read_mac(mac, ESP_MAC_ETH)", body)
        self.assertIn("ota_get_info(&fwinfo)", body)
        self.assertIn("esp_timer_get_time()", body)
        self.assertIn("esp_get_idf_version()", body)
        self.assertIn("json_value_free(gc)", body)
        self.assertIn("json_value_free(res)", body)
        self.assertIn("httpd_resp_send_500(req)", body)

    def test_其他全部业务API依然保持首行WEB_AUTH_GUARD鉴权(self) -> None:
        start_body = function_body(self.web, "web_server_start")
        regs = re.findall(
            r'register_handler\(s_server,\s*"([^"]+)",\s*(\w+),\s*(\w+)\)',
            start_body,
        )
        for uri, method, handler in regs:
            if not uri.startswith("/api/"):
                continue
            body = function_body(self.web, handler)
            lines = [line.strip() for line in body.splitlines()[1:] if line.strip()]
            first_stmt = lines[0] if lines else ""
            if (method, uri) in self.PUBLIC_API_ROUTES:
                self.assertNotEqual(
                    first_stmt,
                    "WEB_AUTH_GUARD(req);",
                    f"公开接口 {method} {uri} 不应要求 Bearer Token",
                )
            else:
                self.assertEqual(
                    first_stmt,
                    "WEB_AUTH_GUARD(req);",
                    f"受保护接口 {method} {uri} ({handler}) 缺少首行 WEB_AUTH_GUARD(req)",
                )


if __name__ == "__main__":
    unittest.main()
