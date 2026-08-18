"""Parson JSON 使用 PSRAM 优先分配策略的源码契约测试。"""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
ALLOCATOR_SOURCE = ROOT / "src" / "json_memory.c"
MAIN_SOURCE = ROOT / "src" / "main.c"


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


class JsonPsramAllocatorTest(unittest.TestCase):
    def allocator_source(self) -> str:
        self.assertTrue(ALLOCATOR_SOURCE.is_file(), "缺少 src/json_memory.c")
        return ALLOCATOR_SOURCE.read_text(encoding="utf-8")

    def test_Parson分配优先使用PSRAM并回退默认堆(self) -> None:
        source = self.allocator_source()
        body = function_body(source, "json_psram_malloc")
        psram = "heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)"
        fallback = "heap_caps_malloc(size, MALLOC_CAP_DEFAULT)"
        self.assertIn(psram, body)
        self.assertIn(fallback, body)
        self.assertIn("if (ptr == NULL)", body)
        self.assertLess(body.index(psram), body.index(fallback))

    def test_Parson释放兼容内部堆与PSRAM(self) -> None:
        source = self.allocator_source()
        free_body = function_body(source, "json_psram_free")
        init_body = function_body(source, "json_memory_init")
        self.assertIn("heap_caps_free(ptr);", free_body)
        self.assertIn(
            "json_set_allocation_functions(json_psram_malloc, json_psram_free);",
            init_body,
        )

    def test_app_main在其他业务初始化前安装分配器(self) -> None:
        source = MAIN_SOURCE.read_text(encoding="utf-8")
        body = function_body(source, "app_main")
        init_index = body.index("json_memory_init();")
        for marker in (
            "nvs_flash_init()",
            "auth_init()",
            "sys_log_init()",
            "mount_spiffs()",
            "wifi_desired_boot()",
            "ethernet_w5500_start_from_config()",
        ):
            self.assertLess(init_index, body.index(marker), marker)
        self.assertEqual(body.count("json_memory_init();"), 1)

    def test_不替换普通malloc或注册全局失败回调(self) -> None:
        source = self.allocator_source()
        self.assertNotIn("#define malloc", source)
        self.assertNotIn("heap_caps_register_failed_alloc_callback", source)


if __name__ == "__main__":
    unittest.main()
