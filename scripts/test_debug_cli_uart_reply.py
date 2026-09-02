"""debug_cli 经 UART0 回复时不得被 USB-Serial-JTAG 的 wait_tx_done 堵住。"""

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
                return source[match.end() : index]
    raise AssertionError(f"函数 {name} 未闭合")


class DebugCliUartReplyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = (ROOT / "src/debug_cli.c").read_text(encoding="utf-8")

    def test_console_write先写UART且不等待USJ刷空(self) -> None:
        body = function_body(self.source, "console_write")
        uart = body.find("uart_write_bytes")
        usj = body.find("usb_serial_jtag_write_bytes")
        self.assertNotEqual(uart, -1)
        self.assertNotEqual(usj, -1)
        self.assertLess(uart, usj, "UART0 必须先于 USJ 写出，避免 USB 未连接时卡住回复")
        self.assertNotIn("usb_serial_jtag_wait_tx_done", body)

    def test_reply一次写出完整行(self) -> None:
        body = function_body(self.source, "reply")
        self.assertIn("\\r", body)
        self.assertIn("\\n", body)
        self.assertIn("console_write(line, n + 2)", body)


if __name__ == "__main__":
    unittest.main()
