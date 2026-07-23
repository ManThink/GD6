"""4G 固定波特率的源码契约测试。"""

import json
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]


class CellularFixedBaudrateContractTest(unittest.TestCase):
    def read_source(self, relative_path: str) -> str:
        return (ROOT / relative_path).read_text(encoding="utf-8")

    def function_body(self, relative_path: str, function_name: str) -> str:
        source = self.read_source(relative_path)
        signature = re.search(
            rf"\b{re.escape(function_name)}\s*\([^;]*?\)\s*\{{",
            source,
            re.DOTALL,
        )
        self.assertIsNotNone(signature, f"应能定位 {function_name} 函数定义")
        opening_brace = signature.end() - 1
        depth = 0
        for index in range(opening_brace, len(source)):
            if source[index] == "{":
                depth += 1
            elif source[index] == "}":
                depth -= 1
                if depth == 0:
                    return source[opening_brace + 1:index]
        self.fail(f"{function_name} 函数定义缺少结束花括号")

    def test_cell_config_does_not_expose_baudrate(self) -> None:
        header = self.read_source("src/cellular_4g.h")
        match = re.search(
            r"typedef\s+struct\s*\{(?P<body>.*?)\}\s*cell_config_t\s*;",
            header,
            re.DOTALL,
        )
        self.assertIsNotNone(match, "应能定位 cell_config_t 定义")
        self.assertNotIn("baudrate", match.group("body"))

    def test_cellular_driver_uses_only_kconfig_baudrate(self) -> None:
        source = self.function_body("src/cellular_4g.c", "bringup_modem")
        self.assertRegex(
            source,
            r"dte_cfg\.uart_config\.baud_rate[ \t]*=[ \t]*"
            r"CONFIG_CELLULAR_UART_BAUDRATE[ \t]*;",
        )

    def test_legacy_json_baudrate_is_neither_loaded_nor_saved(self) -> None:
        load = self.function_body("src/cellular_4g.c", "cellular_config_load")
        save = self.function_body("src/cellular_4g.c", "cellular_config_save")
        self.assertNotRegex(
            load,
            r"json_object_get_(?:boolean|number|string|value)\s*\([^;]*[\"']baudrate[\"']",
        )
        self.assertNotRegex(
            save,
            r"json_object_set_(?:boolean|number|string|value)\s*\([^;]*[\"']baudrate[\"']",
        )
        for field in ("enabled", "apn", "username", "password", "pin", "priority"):
            self.assertIn(f'"{field}"', load)
            self.assertIn(f'"{field}"', save)

    def test_cellular_rest_contract_omits_baudrate(self) -> None:
        get = self.function_body("src/config_rpc.c", "cr_cellular_get")
        put = self.function_body("src/config_rpc.c", "cr_cellular_set")
        self.assertNotRegex(
            get,
            r"json_object_set_(?:boolean|number|string|value)\s*\([^;]*[\"']baudrate[\"']",
        )
        self.assertNotRegex(
            put,
            r"(?:json_has|json_object_get_(?:boolean|number|string|value))\s*\([^;]*[\"']baudrate[\"']",
        )
        for field in ("enabled", "apn", "username", "password", "pin", "priority"):
            if field in ("password", "pin"):
                self.assertIn(f'"{field}_set"', get)
            else:
                self.assertIn(f'"{field}"', get)
            self.assertIn(f'"{field}"', put)

    def test_kconfig_declares_board_fixed_115200_baudrate(self) -> None:
        source = self.read_source("src/Kconfig.projbuild")
        match = re.search(
            r"config CELLULAR_UART_BAUDRATE\n(?P<body>(?:[ \t]+.*\n)+)",
            source,
        )
        self.assertIsNotNone(match, "应能定位 CELLULAR_UART_BAUDRATE 配置块")
        body = match.group("body")
        self.assertIn('int "Fixed modem UART baud rate"', body)
        self.assertRegex(body, r"(?m)^\s*default 115200\s*$")
        self.assertIn("Fixed modem UART baud rate for this board.", body)
        self.assertNotIn("Overridable", body)

    def test_embedded_cellular_config_omits_baudrate(self) -> None:
        config = json.loads(self.read_source("data/cellular_config.json"))
        self.assertIn("cellular", config)
        self.assertNotIn("baudrate", config["cellular"])


if __name__ == "__main__":
    unittest.main()
