"""4G 固定运行波特率与硬件流控的源码契约测试。"""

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

    def test_cellular_driver_boots_115200_then_climbs_kconfig_baud(self) -> None:
        source = self.read_source("src/cellular_4g.c")
        self.assertIn("#define CELL_UART_BOOT_BAUDRATE     115200", source)
        bringup = self.function_body("src/cellular_4g.c", "bringup_modem")
        self.assertRegex(
            bringup,
            r"dte_cfg\.uart_config\.baud_rate[ \t]*=[ \t]*"
            r"cell_uart_expected_baud\(\)[ \t]*;",
        )
        self.assertRegex(
            bringup,
            r"dte_cfg\.uart_config\.flow_control[ \t]*=[ \t]*"
            r"ESP_MODEM_FLOW_CONTROL_NONE[ \t]*;",
        )
        climb = self.function_body("src/cellular_4g.c", "climb_uart_hw_flow_and_baud")
        self.assertIn("esp_modem_set_flow_control(s.dce, CELL_IFC_HW, CELL_IFC_HW)", climb)
        self.assertIn("uart_write_bytes(CELL_UART_PORT, ipr_cmd", climb)
        self.assertNotIn("esp_modem_set_baud", climb)
        self.assertIn("do not AT&W", climb)
        self.assertNotIn("esp_modem_store_profile", climb)
        baud = climb.index("uart_write_bytes(CELL_UART_PORT, ipr_cmd")
        attach = climb.index("attach_uart_flow_pins()")
        ifc = climb.index("esp_modem_set_flow_control")
        hwfc = climb.index("enable_uart_hw_flow_control")
        self.assertLess(baud, attach, "AT+IPR 切速期间必须保持纯二线，切速后再挂 RTS/CTS")
        self.assertLess(attach, ifc, "挂接 RTS/CTS 必须在 AT+IFC 之前")
        self.assertLess(ifc, hwfc, "AT+IFC 必须在打开 UART CTS 门控之前")

    def test_hw_flow_control_uses_mcu_rts_cts_same_name(self) -> None:
        attach = self.function_body("src/cellular_4g.c", "attach_uart_flow_pins")
        self.assertIn("CONFIG_CELLULAR_UART_RTS_GPIO", attach)
        self.assertIn("CONFIG_CELLULAR_UART_CTS_GPIO", attach)
        self.assertNotIn("gpio_pullup_en", attach)
        self.assertNotIn("uart_set_hw_flow_ctrl", attach)
        self.assertIn("uart_set_rts(CELL_UART_PORT, 1)", attach)
        self.assertLess(
            attach.index("uart_set_rts(CELL_UART_PORT, 1)"),
            attach.index("uart_set_pin("),
            "挂接 RTS 引脚前必须先将 MCU RTS 置低（有效），防止 A7670C-LNXV 立即门控 AT+IFC 的 OK",
        )
        self.assertRegex(
            attach,
            r"uart_set_pin\s*\(\s*CELL_UART_PORT\s*,\s*UART_PIN_NO_CHANGE\s*,\s*UART_PIN_NO_CHANGE\s*,",
        )
        enable = self.function_body("src/cellular_4g.c", "enable_uart_hw_flow_control")
        self.assertIn("UART_HW_FLOWCTRL_CTS_RTS", enable)
        bringup = self.function_body("src/cellular_4g.c", "bringup_modem")
        climb_fail = bringup[
            bringup.index("climb_uart_hw_flow_and_baud") : bringup.index(
                "AT+CFUN=1"
            )
        ]
        self.assertIn("s.hw_reset_pending = true", climb_fail)

    def test_cmux_negotiates_port_speed_and_n1_with_fallback(self) -> None:
        mapper = self.function_body(
            "components/esp_modem/src/esp_modem_command_library.cpp",
            "baud_to_cmux_port_speed",
        )
        self.assertRegex(mapper, r"case\s+115200\s*:\s*return\s+5\s*;")
        self.assertRegex(mapper, r"case\s+921600\s*:\s*return\s+8\s*;")
        set_cmux = self.function_body(
            "components/esp_modem/src/esp_modem_command_library.cpp",
            "set_cmux",
        )
        self.assertIn('AT+IPR?\\r', set_cmux)
        self.assertIn("baud_to_cmux_port_speed", set_cmux)
        self.assertIn('"AT+CMUX=0,0,"', set_cmux)
        self.assertIn('",127\\r"', set_cmux)
        self.assertIn("command_result::FAIL", set_cmux)
        self.assertIn('"AT+CMUX=0\\r"', set_cmux)
        self.assertLess(
            set_cmux.index('"AT+CMUX=0,0,"'),
            set_cmux.index('"AT+CMUX=0\\r"'),
            "应优先按当前波特率发 AT+CMUX=0,0,<speed>,127，被拒时再回退 AT+CMUX=0",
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

    def test_kconfig_declares_operating_921600_baudrate(self) -> None:
        source = self.read_source("src/Kconfig.projbuild")
        match = re.search(
            r"config CELLULAR_UART_BAUDRATE\n(?P<body>(?:[ \t]+.*\n)+)",
            source,
        )
        self.assertIsNotNone(match, "应能定位 CELLULAR_UART_BAUDRATE 配置块")
        body = match.group("body")
        self.assertIn('int "Operating modem UART baud rate"', body)
        self.assertRegex(body, r"(?m)^\s*default 921600\s*$")
        self.assertIn("115200", body)
        self.assertNotIn("Overridable", body)

    def test_sdkconfig_defaults_pin_new_board_map(self) -> None:
        source = self.read_source("sdkconfig.defaults")
        self.assertIn("CONFIG_PERIPH_POWER_EN_GPIO=3", source)
        self.assertIn("CONFIG_CELLULAR_UART_RTS_GPIO=16", source)
        self.assertIn("CONFIG_CELLULAR_UART_CTS_GPIO=8", source)
        self.assertIn("CONFIG_CELLULAR_UART_BAUDRATE=921600", source)
        self.assertNotIn("CONFIG_PERIPH_POWER_EN_GPIO=16", source)
        self.assertNotIn("CONFIG_CELLULAR_UART_CTS_GPIO=-1", source)

    def test_periph_power_is_gpio3_active_high(self) -> None:
        source = self.read_source("src/periph_power.c")
        self.assertIn("#define CONFIG_PERIPH_POWER_EN_GPIO 3", source)
        off = source.index("peripheral power OFF")
        on = source.index("peripheral power ON")
        self.assertLess(off, on)
        self.assertIn("gpio_set_level(CONFIG_PERIPH_POWER_EN_GPIO, 0)", source[off:on])
        self.assertIn("gpio_set_level(CONFIG_PERIPH_POWER_EN_GPIO, 1)", source[on:])
        header = self.read_source("src/periph_power.h")
        self.assertIn("高电平有效", header)
        self.assertNotIn("低电平有效", header)

    def test_embedded_cellular_config_omits_baudrate(self) -> None:
        config = json.loads(self.read_source("data/cellular_config.json"))
        self.assertIn("cellular", config)
        self.assertNotIn("baudrate", config["cellular"])


if __name__ == "__main__":
    unittest.main()
