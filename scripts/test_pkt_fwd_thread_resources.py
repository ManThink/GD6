"""Packet forwarder pthread 资源与失败清理的源码契约测试。"""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE_PATH = ROOT / "components/packet_forwarder/src/lora_pkt_fwd.c"
C_NON_CODE = re.compile(
    r'//[^\r\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
    re.DOTALL,
)


def code_without_literals_and_comments(source: str) -> str:
    return C_NON_CODE.sub(
        lambda match: "".join(
            char if char in "\r\n" else " " for char in match.group()
        ),
        source,
    )


def function_body(source: str, name: str) -> str:
    code = code_without_literals_and_comments(source)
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


class PktFwdThreadResourcesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = SOURCE_PATH.read_text(encoding="utf-8")
        cls.main = function_body(cls.source, "lora_pkt_fwd_main")

    def test_worker按实际负载分别配置内部栈(self) -> None:
        configurations = (
            "pcfg.stack_size = 6 * 1024;",
            "pcfg.stack_size = 8 * 1024;",
            "pcfg.stack_size = 4 * 1024;",
        )
        for configuration in configurations:
            self.assertIn(configuration, self.main)

        up_cfg = self.main.index(configurations[0])
        up_create = self.main.index("pthread_create(&thrid_up")
        down_cfg = self.main.index(configurations[1])
        down_create = self.main.index("pthread_create(&thrid_down")
        jit_cfg = self.main.index(configurations[2])
        jit_create = self.main.index("pthread_create(&thrid_jit")

        self.assertLess(up_cfg, up_create)
        self.assertLess(up_create, down_cfg)
        self.assertLess(down_cfg, down_create)
        self.assertLess(down_create, jit_cfg)
        self.assertLess(jit_cfg, jit_create)

    def test_pthread创建失败必须清理返回而不是调用pthread_exit(self) -> None:
        for message in (
            "impossible to create upstream thread",
            "impossible to create downstream thread",
            "impossible to create JIT thread",
            "impossible to create Spectral Scan thread",
            "impossible to create GPS thread",
            "impossible to create validation thread",
        ):
            position = self.main.index(message)
            block_end = self.main.index("}", position)
            failure_block = self.main[position:block_end]
            self.assertNotIn("exit(", failure_block, message)
            self.assertIn("goto cleanup_threads;", failure_block, message)
            self.assertIn("LOG_PTHREAD_HEAP(", failure_block, message)

        self.assertIn("cleanup_threads:", self.main)
        for flag in (
            "thread_up_started",
            "thread_down_started",
            "thread_jit_started",
            "thread_ss_started",
            "thread_gps_started",
            "thread_valid_started",
        ):
            self.assertIn(f"if ({flag})", self.main)

        cleanup = self.main.split("cleanup_threads:", 1)[1]
        self.assertRegex(
            cleanup,
            r"if\s*\(\s*gps_enabled\s*==\s*true\s*\)\s*\{\s*"
            r"i\s*=\s*lgw_gps_disable",
            "GPS 设备可能在线程创建前已经打开，失败清理不能只依赖线程标志",
        )


if __name__ == "__main__":
    unittest.main()
