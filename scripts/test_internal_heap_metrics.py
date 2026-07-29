"""Web 状态接口内部堆指标的源码合约测试。"""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


class InternalHeapMetricsTest(unittest.TestCase):
    EXPECTED_METRICS = {
        "free_heap": "esp_get_free_heap_size()",
        "total_heap": "heap_caps_get_total_size(MALLOC_CAP_DEFAULT)",
        "internal_free_heap": (
            "heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)"
        ),
        "internal_min_free_heap": (
            "heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)"
        ),
        "internal_largest_free_block": (
            "heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)"
        ),
    }

    @staticmethod
    def _api_status_body(source: str) -> str:
        match = re.search(r"static esp_err_t api_status_get\s*\([^)]*\)\s*\{", source)
        if not match:
            raise AssertionError("未找到 api_status_get 函数")

        depth = 1
        for index in range(match.end(), len(source)):
            if source[index] == "{":
                depth += 1
            elif source[index] == "}":
                depth -= 1
                if depth == 0:
                    return source[match.end():index]
        raise AssertionError("api_status_get 函数体未闭合")

    @staticmethod
    def _without_comments(source: str) -> str:
        return re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.DOTALL)

    def _assert_heap_metric_bindings(self, body: str) -> None:
        code = self._without_comments(body)
        for field, expression in self.EXPECTED_METRICS.items():
            pattern = re.compile(
                rf"json_object_set_number\s*\(\s*sys\s*,\s*"
                rf"\"{re.escape(field)}\"\s*,\s*"
                rf"\(double\)\s*{re.escape(expression)}\s*\)\s*;"
            )
            self.assertRegex(code, pattern)

    def test_api_status为system对象绑定聚合和内部堆指标(self) -> None:
        source = (ROOT / "src/web_server.c").read_text(encoding="utf-8")
        self._assert_heap_metric_bindings(self._api_status_body(source))

    def test_字段与API脱钩时合约失败(self) -> None:
        source = (ROOT / "src/web_server.c").read_text(encoding="utf-8")
        body = self._api_status_body(source)
        detached = body.replace(
            "heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)",
            "/* heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) */\n"
            "heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)",
            1,
        )
        with self.assertRaises(AssertionError):
            self._assert_heap_metric_bindings(detached)


if __name__ == "__main__":
    unittest.main()
