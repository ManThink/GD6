"""MQTT Remote Config 只读状态域的源码边界合约测试。"""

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
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"函数 {name} 的花括号不完整")


def json_fields(body: str) -> set[tuple[str, str, str]]:
    fields: set[tuple[str, str, str]] = set()
    pattern = re.compile(
        r"(?:json_object|status_json)_set_(value|boolean|string|number)\s*\(\s*"
        r"([A-Za-z_][A-Za-z0-9_]*)\s*,\s*\"([^\"]+)\""
    )
    for setter_type, object_name, field_name in pattern.findall(body):
        fields.add((object_name, field_name, setter_type))
    for object_name, field_name in re.findall(
        r"status_json_add_object\s*\(\s*"
        r"([A-Za-z_][A-Za-z0-9_]*)\s*,\s*\"([^\"]+)\"",
        body,
    ):
        fields.add((object_name, field_name, "value"))
    return fields


def typed_fields(
    object_name: str, setter_type: str, *field_names: str
) -> set[tuple[str, str, str]]:
    return {(object_name, field_name, setter_type) for field_name in field_names}


def braced_body(source: str, header_pattern: str) -> str:
    match = re.search(header_pattern, source, re.S)
    if not match:
        raise AssertionError(f"找不到条件块：{header_pattern}")
    start = source.find("{", match.start(), match.end())
    if start < 0:
        raise AssertionError(f"条件块缺少左花括号：{header_pattern}")
    depth = 0
    for index in range(start, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"条件块花括号不完整：{header_pattern}")


class MqttStatusDomainsTest(unittest.TestCase):
    DOMAINS = {
        "status": "cr_status_get",
        "cellular_status": "cr_cellular_status_get",
        "mqtt_bridge_status": "cr_mqtt_bridge_status_get",
    }

    STATUS_FIELDS = (
        typed_fields("o", "value", "system", "ethernet", "wifi_ap", "lora", "spiffs")
        | typed_fields(
            "sys", "number", "uptime_seconds", "free_heap", "total_heap",
            "internal_free_heap", "internal_min_free_heap", "internal_largest_free_block",
        )
        | typed_fields(
            "sys", "string", "chip_model", "sdk_version", "firmware", "build_date", "model",
        )
        | typed_fields("eth", "boolean", "connected", "link_up", "power_on", "is_dhcp")
        | typed_fields(
            "eth", "string", "mac", "ip", "netmask", "gateway", "dns_main",
            "dns_backup", "speed", "duplex",
        )
        | typed_fields("wifi_o", "boolean", "started", "sta_connected")
        | typed_fields("wifi_o", "string", "ip", "ssid", "sta_ssid", "sta_ip")
        | typed_fields("wifi_o", "number", "channel", "connected_stations", "sta_rssi")
        | typed_fields("lora", "boolean", "running", "connected")
        | typed_fields("lora", "string", "driver", "server_address", "gateway_id", "region")
        | typed_fields("lora", "number", "serv_port_up", "serv_port_down")
        | typed_fields("sp", "number", "total_bytes", "used_bytes")
    )

    CELLULAR_FIELDS = (
        typed_fields("robj", "boolean", "modem_present", "ppp_connected")
        | typed_fields(
            "robj", "string", "sim_state", "reg_state", "operator", "access_tech",
            "imei", "iccid", "apn_active", "ip", "netmask", "gateway",
        )
        | typed_fields("robj", "number", "rssi_dbm", "csq_raw", "signal_bars", "ber")
    )

    MQTT_BRIDGE_FIELDS = (
        typed_fields("o", "boolean", "enabled", "broker_connected")
        | typed_fields("o", "string", "broker_uri", "last_disconnect_reason")
        | typed_fields(
            "o", "number", "uptime_s", "rx_uplink_count", "tx_publish_count",
            "publish_error_count", "rx_subscribe_count", "tx_pullresp_count",
            "last_uplink_ms", "last_downlink_ms",
        )
    )

    @classmethod
    def setUpClass(cls) -> None:
        cls.rpc = (ROOT / "src/config_rpc.c").read_text(encoding="utf-8")
        cls.web = (ROOT / "src/web_server.c").read_text(encoding="utf-8")
        cls.remote = (ROOT / "src/remote_config.c").read_text(encoding="utf-8")

    def test_get分发三个只读状态domain(self) -> None:
        body = function_body(self.rpc, "config_rpc_get")
        for domain, function_name in self.DOMAINS.items():
            self.assertRegex(
                body,
                rf'if\s*\(\s*strcmp\(domain,\s*"{domain}"\)\s*==\s*0\s*\)'
                rf'\s*return\s+{function_name}\(resp,\s*status\)\s*;',
            )

    def test_set不接受状态domain(self) -> None:
        body = function_body(self.rpc, "config_rpc_set")
        for domain in self.DOMAINS:
            self.assertNotIn(f'"{domain}"', body)

    def test三个builder保留REST公开字段(self) -> None:
        expected = {
            "cr_status_get": self.STATUS_FIELDS,
            "cr_cellular_status_get": self.CELLULAR_FIELDS,
            "cr_mqtt_bridge_status_get": self.MQTT_BRIDGE_FIELDS,
        }
        for function_name, expected_fields in expected.items():
            body = function_body(self.rpc, function_name)
            self.assertEqual(json_fields(body), expected_fields)

    def test三个builder的JSON写入失败统一返回500(self) -> None:
        for function_name in self.DOMAINS.values():
            body = function_body(self.rpc, function_name)
            root_match = re.search(
                r"JSON_Value\s*\*\s*([A-Za-z_]\w*)\s*=\s*json_value_init_object\(\)\s*;",
                body,
            )
            self.assertIsNotNone(root_match, function_name)
            root_name = root_match.group(1)
            self.assertRegex(
                body,
                rf"if\s*\(\s*!{root_name}\s*\)\s*"
                r"return\s+respond_err\(resp,\s*status,\s*500,\s*\"out of memory\"\)\s*;",
            )
            scalar_calls = re.findall(
                r"\bstatus_json_set_(boolean|string|number)\s*\(", body
            )
            guarded_scalar_calls = re.findall(
                r"!\s*status_json_set_(boolean|string|number)\s*\(", body
            )
            self.assertTrue(scalar_calls, function_name)
            self.assertEqual(scalar_calls, guarded_scalar_calls, function_name)
            self.assertNotRegex(
                body, r"\bjson_object_set_(?:boolean|string|number)\s*\("
            )
            self.assertRegex(
                body,
                rf"json_failure\s*:\s*json_value_free\(\s*{root_name}\s*\)\s*;\s*"
                r"return\s+respond_err\(resp,\s*status,\s*500,\s*\"out of memory\"\)\s*;",
            )

    def test状态JSON_helper检查创建挂载和setter失败(self) -> None:
        add_body = function_body(self.rpc, "status_json_add_object")
        self.assertRegex(add_body, r"JSON_Value\s*\*\s*child\s*=\s*json_value_init_object\(\)")
        self.assertRegex(add_body, r"if\s*\(\s*!child\s*\)\s*return\s+false\s*;")
        self.assertRegex(
            add_body,
            r"if\s*\(\s*json_object_set_value\([^;]+\)\s*!=\s*JSONSuccess\s*\)\s*"
            r"\{[^}]*json_value_free\(\s*child\s*\)\s*;[^}]*return\s+false\s*;[^}]*\}",
        )
        for setter_type in ("boolean", "string", "number"):
            helper_body = function_body(self.rpc, f"status_json_set_{setter_type}")
            self.assertRegex(
                helper_body,
                rf"return\s+json_object_set_{setter_type}\([^;]+\)\s*==\s*JSONSuccess\s*;",
            )

        status_body = function_body(self.rpc, "cr_status_get")
        add_calls = re.findall(r"\bstatus_json_add_object\s*\(", status_body)
        guarded_add_calls = re.findall(r"!\s*status_json_add_object\s*\(", status_body)
        self.assertEqual(len(add_calls), 5)
        self.assertEqual(len(add_calls), len(guarded_add_calls))

    def test状态关键条件和default分支保持不变(self) -> None:
        body = function_body(self.rpc, "cr_status_get")

        ota_body = braced_body(
            body, r"if\s*\(\s*ota_get_info\(&fwinfo\)\s*==\s*ESP_OK\s*\)\s*\{"
        )
        self.assertIn(("sys", "firmware", "string"), json_fields(ota_body))
        self.assertIn(("sys", "build_date", "string"), json_fields(ota_body))

        ethernet_body = braced_body(body, r"if\s*\(\s*eth_connected\s*\)\s*\{")
        for field_name in ("ip", "netmask", "gateway", "dns_main", "dns_backup", "is_dhcp"):
            self.assertTrue(
                any(field == field_name for _, field, _ in json_fields(ethernet_body)),
                field_name,
            )

        ap_started_body = braced_body(body, r"if\s*\(\s*ap_started\s*\)\s*\{")
        self.assertIn(("wifi_o", "ssid", "string"), json_fields(ap_started_body))
        self.assertIn(("wifi_o", "channel", "number"), json_fields(ap_started_body))
        self.assertRegex(
            body,
            r"else\s*\{\s*"
            r"if\s*\(\s*!status_json_set_string\(wifi_o,\s*\"ssid\",\s*\"-\"\)\s*\)\s*"
            r"goto\s+json_failure\s*;\s*"
            r"if\s*\(\s*!status_json_set_number\(wifi_o,\s*\"channel\",\s*0\)\s*\)\s*"
            r"goto\s+json_failure\s*;",
        )

        station_body = braced_body(body, r"if\s*\(\s*is_station\s*\)\s*\{")
        self.assertIn(("lora", "server_address", "string"), json_fields(station_body))
        self.assertRegex(
            body,
            r"const\s+char\s*\*server_address\s*=\s*"
            r"json_object_get_string\(gw,\s*\"server_address\"\)\s*;\s*"
            r"if\s*\(\s*server_address\s*&&\s*"
            r"!status_json_set_string\(lora,\s*\"server_address\",\s*server_address\)",
        )
        self.assertRegex(
            body,
            r"const\s+char\s*\*gateway_id\s*=\s*"
            r"json_object_get_string\(gw,\s*\"gateway_ID\"\)\s*;\s*"
            r"if\s*\(\s*gateway_id\s*&&\s*"
            r"!status_json_set_string\(lora,\s*\"gateway_id\",\s*gateway_id\)",
        )

    def test蜂窝IP条件和枚举映射保持不变(self) -> None:
        body = function_body(self.rpc, "cr_cellular_status_get")
        ip_body = braced_body(body, r"if\s*\(\s*st\.ip_info\.ip\.addr\s*\)\s*\{")
        for target in ("ip", "nm", "gw"):
            self.assertRegex(ip_body, rf"snprintf\(\s*{target}\s*,")

        mappings = {
            "sim_state_str": {
                "CELL_SIM_ABSENT": "absent",
                "CELL_SIM_PIN_REQUIRED": "pin_required",
                "CELL_SIM_READY": "ready",
                "CELL_SIM_ERROR": "error",
            },
            "reg_state_str": {
                "CELL_REG_NOT_REGISTERED": "not_registered",
                "CELL_REG_SEARCHING": "searching",
                "CELL_REG_DENIED": "denied",
                "CELL_REG_HOME": "home",
                "CELL_REG_ROAMING": "roaming",
            },
            "act_str": {
                "CELL_ACT_GSM": "GSM",
                "CELL_ACT_UTRAN": "UMTS",
                "CELL_ACT_LTE": "LTE",
            },
        }
        for function_name, expected in mappings.items():
            enum_body = function_body(self.rpc, function_name)
            for enum_value, text in expected.items():
                self.assertRegex(
                    enum_body,
                    rf"case\s+{enum_value}\s*:\s*return\s+\"{text}\"\s*;",
                )
            self.assertRegex(enum_body, r"default\s*:\s*return\s+\"unknown\"\s*;")

    def test_remote_config的get成功结果解析后写入data(self) -> None:
        body = function_body(self.remote, "handle_request")
        get_body = braced_body(
            body,
            r"else\s+if\s*\(\s*op\s*&&\s*strcmp\(op,\s*\"get\"\)\s*==\s*0\s*\)\s*\{",
        )
        self.assertIn("config_rpc_get(domain, &rj, &st);", get_body)
        self.assertRegex(body, r"JSON_Value\s*\*rjv\s*=\s*rj\s*\?\s*json_parse_string\(rj\)")
        success_body = braced_body(body, r"if\s*\(\s*st\s*==\s*200\s*\)\s*\{")
        self.assertRegex(
            success_body,
            r"json_object_set_value\(\s*respo\s*,\s*\"data\"\s*,\s*"
            r"rjv\s*\?\s*rjv\s*:\s*json_value_init_null\(\)\s*\)",
        )

    def test三个REST处理器复用同一config_rpc结果(self) -> None:
        handlers = {
            "api_status_get": "status",
            "api_cellular_status_get": "cellular_status",
            "api_mqtt_bridge_status_get": "mqtt_bridge_status",
        }
        for handler, domain in handlers.items():
            body = function_body(self.web, handler)
            self.assertIn("WEB_AUTH_GUARD(req);", body)
            self.assertIn(f'config_rpc_get("{domain}", &resp, &status);', body)
            self.assertIn("send_json(req, resp, status);", body)
            self.assertNotRegex(body, r"json_object_set_(?:value|boolean|string|number)")

    def test_remote_config状态不接入config_rpc(self) -> None:
        get_body = function_body(self.rpc, "config_rpc_get")
        remote_body = function_body(self.web, "api_remote_config_status_get")
        self.assertNotIn('"remote_config_status"', get_body)
        self.assertNotIn("config_rpc_get", remote_body)


if __name__ == "__main__":
    unittest.main()
