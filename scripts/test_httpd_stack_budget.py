"""HTTP 服务任务栈预算的源码契约测试。"""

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


class HttpdStackBudgetTest(unittest.TestCase):
    def test_httpd为同步应用MQTT配置预留足够栈空间(self) -> None:
        source = (ROOT / "src/web_server.c").read_text(encoding="utf-8")
        body = function_body(source, "web_server_start")

        assignment = re.search(r"\bcfg\.stack_size\s*=\s*(\d+)\s*;", body)
        self.assertIsNotNone(
            assignment,
            "HTTP 服务必须显式配置栈大小，不能依赖 ESP-IDF 的 4096 字节默认值",
        )
        self.assertGreaterEqual(
            int(assignment.group(1)),
            8192,
            "MQTT bridge 的同步 stop/start 调用链需要至少 8192 字节 HTTP 任务栈",
        )
        self.assertLess(assignment.start(), body.index("httpd_start("))


if __name__ == "__main__":
    unittest.main()
