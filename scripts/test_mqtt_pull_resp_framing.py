"""MQTT 下行 PULL_RESP 协议封装的源码边界回归测试。"""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE_PATH = ROOT / "src/mqtt_bridge.c"
C_NON_CODE = re.compile(
    r'//[^\r\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
    re.DOTALL,
)


def function_body(source: str, name: str) -> str:
    code = C_NON_CODE.sub(
        lambda match: "".join(
            char if char in "\r\n" else " " for char in match.group()
        ),
        source,
    )
    match = re.search(rf"\b{re.escape(name)}\s*\([^;]*?\)\s*\{{", code, re.S)
    if not match:
        raise AssertionError(f"找不到函数 {name}")
    start = match.end() - 1
    depth = 0
    for index in range(start, len(code)):
        if code[index] == "{":
            depth += 1
        elif code[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"函数 {name} 的花括号不完整")


class MqttPullRespFramingTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = SOURCE_PATH.read_text(encoding="utf-8")

    def test_数据报头与下行响应头使用各自长度(self) -> None:
        self.assertRegex(self.source, r"#define\s+SEMTECH_DATA_HEADER_SIZE\s+12")
        self.assertRegex(self.source, r"#define\s+SEMTECH_PULL_RESP_HEADER_SIZE\s+4")
        self.assertNotIn("UDP_HEADER_SIZE", self.source)

        uplink = function_body(self.source, "udp_up_task")
        self.assertIn("buf + SEMTECH_DATA_HEADER_SIZE", uplink)
        self.assertIn("n - SEMTECH_DATA_HEADER_SIZE", uplink)

    def test_PULL_RESP从偏移4开始包装txpk对象(self) -> None:
        builder = function_body(self.source, "build_pull_resp")
        self.assertIn('PULL_RESP_JSON_PREFIX[] = "{\\"txpk\\":"', self.source)
        self.assertIn("pkt[3] = PKT_PULL_RESP;", builder)
        self.assertIn("pkt + SEMTECH_PULL_RESP_HEADER_SIZE", builder)
        self.assertIn("json_parse_string", builder)
        self.assertIn('json_object_get_object(root_obj, "txpk")', builder)
        self.assertNotIn("gateway_mac", builder)

    def test_MQTT事件处理器复用封装函数(self) -> None:
        handler = function_body(self.source, "mqtt_event_handler")
        self.assertRegex(
            handler,
            r"build_pull_resp\(\s*ev->data,\s*\(size_t\)ev->data_len,\s*token,\s*"
            r"&pkt,\s*&pkt_len\)",
        )
        self.assertNotRegex(handler, r"pkt\[4\s*\+\s*i\]")


if __name__ == "__main__":
    unittest.main()
