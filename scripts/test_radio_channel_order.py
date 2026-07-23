"""发布配置中 LoRa REST radio 映射的契约测试。"""

import json
from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[1]
CONFIG_PATHS = (
    Path("data/global_conf.json"),
    Path("data/regions/AS923.json"),
    Path("data/regions/AU915.json"),
    Path("data/regions/CN470.json"),
    Path("data/regions/EU868.json"),
    Path("data/regions/IN865.json"),
    Path("data/regions/KR920.json"),
    Path("data/regions/US915.json"),
)
C_NON_CODE = re.compile(
    r'//[^\r\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
    re.DOTALL,
)


class RadioChannelOrderTest(unittest.TestCase):
    def code_without_literals_and_comments(self, source: str) -> str:
        """屏蔽 C 字符串、字符字面量和注释，同时保留字符位置。"""
        return C_NON_CODE.sub(
            lambda match: "".join(char if char in "\r\n" else " " for char in match.group()),
            source,
        )

    def braced_body(self, source: str, opening: int, description: str) -> str:
        code = self.code_without_literals_and_comments(source)
        depth = 0
        for index in range(opening, len(code)):
            if code[index] == "{":
                depth += 1
            elif code[index] == "}":
                depth -= 1
                if depth == 0:
                    return source[opening + 1:index]
        self.fail(f"{description} 缺少结束花括号")

    def function_body(self, relative_path: str, function_name: str) -> str:
        source = (ROOT / relative_path).read_text(encoding="utf-8")
        code = self.code_without_literals_and_comments(source)
        signature = re.search(rf"\b{re.escape(function_name)}\s*\([^;]*?\)\s*\{{", code, re.DOTALL)
        self.assertIsNotNone(signature, f"应能定位 {function_name} 函数定义")
        return self.braced_body(source, signature.end() - 1, f"{function_name} 函数")

    def loop_body(self, source: str, loop_pattern: str, description: str) -> str:
        code = self.code_without_literals_and_comments(source)
        loop = re.search(loop_pattern, code, re.DOTALL)
        self.assertIsNotNone(loop, description)
        return self.braced_body(source, loop.end() - 1, description)

    def code_matches(self, source: str, pattern: str) -> list[re.Match[str]]:
        code = self.code_without_literals_and_comments(source)
        return [
            match for match in re.finditer(pattern, source, re.DOTALL)
            if not code[match.start():match.start() + 1].isspace()
        ]

    def assert_unconditional_call_once(self, source: str, call_pattern: str, description: str) -> None:
        calls = self.code_matches(source, call_pattern)
        self.assertEqual(len(calls), 1, f"{description} 应恰好出现一次")
        call = calls[0]
        code = self.code_without_literals_and_comments(source)
        depth = 0
        boundary = 0
        for index in range(call.start()):
            if code[index] == "{":
                depth += 1
            elif code[index] == "}":
                depth -= 1
                if depth == 0:
                    boundary = index + 1
            elif code[index] == ";" and depth == 0:
                boundary = index + 1
        self.assertEqual(depth, 0, f"{description} 不应位于条件或嵌套代码块中")
        self.assertFalse(code[boundary:call.start()].strip(), f"{description} 前不应有无花括号的条件控制")

    def load_sx(self, relative_path: Path) -> dict:
        document = json.loads((ROOT / relative_path).read_text(encoding="utf-8"))
        return document["SX130x_conf"]

    def channels(self, sx: dict) -> list[dict]:
        return [sx[f"chan_multiSF_{index}"] for index in range(8)]

    def absolute_frequencies(self, sx: dict) -> list[int]:
        frequencies = []
        for channel in self.channels(sx):
            center = sx[f"radio_{channel['radio']}"]["freq"]
            frequencies.append(center + channel["if"])
        return frequencies

    def test_全部发布配置从射频零负四百千赫开始(self) -> None:
        for path in CONFIG_PATHS:
            with self.subTest(path=path.as_posix()):
                sx = self.load_sx(path)
                channels = self.channels(sx)
                frequencies = self.absolute_frequencies(sx)
                self.assertEqual(channels[0]["radio"], 0)
                self.assertEqual(channels[0]["if"], -400_000)
                self.assertTrue(all(channel.get("enable") is True for channel in channels))
                radios = [channel["radio"] for channel in channels]
                self.assertEqual(radios, sorted(radios))
                self.assertTrue(all(-400_000 <= channel["if"] <= 400_000 for channel in channels))
                for radio in (0, 1):
                    group = [
                        frequency
                        for channel, frequency in zip(channels, frequencies)
                        if channel["radio"] == radio
                    ]
                    self.assertTrue(group, f"radio_{radio} 应至少包含一个多 SF 信道")
                    self.assertTrue(
                        all(left < right for left, right in zip(group, group[1:])),
                        f"radio_{radio} 的绝对频率应严格升序",
                    )
                    self.assertLessEqual(
                        group[-1] - group[0],
                        800_000,
                        f"radio_{radio} 的绝对频率跨度不应超过 800 kHz",
                    )

    def test_亚太九百二十三区域使用连续二百千赫网格(self) -> None:
        expected = list(range(923_200_000, 924_600_001, 200_000))
        for path in (Path("data/global_conf.json"), Path("data/regions/AS923.json")):
            with self.subTest(path=path.as_posix()):
                sx = self.load_sx(path)
                self.assertEqual(sx["radio_1"]["freq"], 924_200_000)
                self.assertEqual(self.absolute_frequencies(sx), expected)

    def test_中国四百七十区域保留完整合法信道网格(self) -> None:
        sx = self.load_sx(Path("data/regions/CN470.json"))
        self.assertEqual(sx["radio_0"]["freq"], 471_500_000)
        self.assertEqual(
            self.absolute_frequencies(sx),
            [
                471_100_000, 471_300_000, 471_500_000, 471_700_000,
                474_700_000, 474_900_000, 475_100_000, 475_300_000,
            ],
        )

    def test_欧洲八百六十八区域先排五个射频零再排三个射频一信道(self) -> None:
        sx = self.load_sx(Path("data/regions/EU868.json"))
        self.assertEqual([channel["radio"] for channel in self.channels(sx)], [0, 0, 0, 0, 0, 1, 1, 1])
        self.assertEqual(
            self.absolute_frequencies(sx),
            [867_100_000, 867_300_000, 867_500_000, 867_700_000,
             867_900_000, 868_100_000, 868_300_000, 868_500_000],
        )

    def test_基础站回退配置精确匹配当前射频顺序(self) -> None:
        source = (ROOT / "components/basicstation/platform-esp/radio_conf_default.h").read_text(encoding="utf-8")
        match = re.search(
            r'static const char BS_RADIO_CONF_JSON\[\] =\s*(?P<body>.*?)"\}\]";',
            source,
            re.DOTALL,
        )
        self.assertIsNotNone(match)
        radio_config = match.group("body")
        self.assertRegex(radio_config, r'\\"radio_1\\": \{[^}\n]*\\"freq\\": 924200000,')
        expected = (
            (0, 0, -400_000), (1, 0, -200_000), (2, 0, 0), (3, 0, 200_000),
            (4, 1, -200_000), (5, 1, 0), (6, 1, 200_000), (7, 1, 400_000),
        )
        for index, radio, offset in expected:
            pattern = rf'chan_multiSF_{index}.*radio\\": {radio}.*if\\": {offset}'
            self.assertRegex(radio_config, pattern)

    def test_函数体提取忽略字符串和注释中的花括号(self) -> None:
        source = '{ const char *text = "}"; /* { } */ if (ready) { return 1; } // }\n}'
        body = self.braced_body(source, 0, "测试代码块")
        self.assertIn("return 1;", body)
        self.assertTrue(body.rstrip().endswith("// }"))

    def test_LoRa_GET按固定八项返回只读射频映射(self) -> None:
        get_body = self.function_body("src/config_rpc.c", "cr_lora_get")
        set_body = self.function_body("src/config_rpc.c", "cr_lora_set")
        channel_loop = self.loop_body(
            get_body,
            r"\bfor\s*\(\s*int\s+i\s*=\s*0\s*;\s*i\s*<\s*8\s*;\s*i\s*\+\+\s*\)\s*\{",
            "GET 应使用 i < 8 的固定八项信道循环",
        )
        self.assertRegex(channel_loop, r"\bint\s+radio\s*=\s*\(\s*int\s*\)\s*radio_number\s*;")
        self.assertNotRegex(channel_loop, r"\?\s*1\s*:\s*0")
        self.assert_unconditional_call_once(
            channel_loop,
            r"json_array_append_number\s*\(\s*freqs\s*,\s*f\s*\)\s*;",
            "频率数组追加",
        )
        self.assert_unconditional_call_once(
            channel_loop,
            r"json_array_append_number\s*\(\s*radios\s*,\s*radio\s*\)\s*;",
            "射频映射数组追加",
        )
        self.assertEqual(
            len(self.code_matches(
                get_body,
                r"json_object_set_value\s*\(\s*o\s*,\s*\"chan_freqs\"\s*,\s*freqs_v\s*\)",
            )),
            1,
            "频率数组应恰好移交一次给 GET 响应对象",
        )
        self.assertEqual(
            len(self.code_matches(
                get_body,
                r"json_object_set_value\s*\(\s*o\s*,\s*\"chan_radios\"\s*,\s*radios_v\s*\)",
            )),
            1,
            "射频映射数组应恰好移交一次给 GET 响应对象",
        )
        self.assertNotIn('"chan_radios"', set_body)

    def test_LoRa_GET拒绝非法射频映射并完整清理临时对象(self) -> None:
        get_body = self.function_body("src/config_rpc.c", "cr_lora_get")
        channel_loop = self.loop_body(
            get_body,
            r"\bfor\s*\(\s*int\s+i\s*=\s*0\s*;\s*i\s*<\s*8\s*;\s*i\s*\+\+\s*\)\s*\{",
            "GET 应使用 i < 8 的固定八项信道循环",
        )
        self.assertRegex(
            channel_loop,
            r"JSON_Value\s*\*\s*radio_v\s*=\s*ch\s*\?\s*"
            r"json_object_get_value\s*\(\s*ch\s*,\s*\"radio\"\s*\)\s*:\s*NULL\s*;",
        )
        self.assertRegex(
            channel_loop,
            r"if\s*\(\s*!\s*radio_v\s*\|\|\s*"
            r"json_value_get_type\s*\(\s*radio_v\s*\)\s*!=\s*JSONNumber\s*\)\s*"
            r"\{\s*goto\s+lora_invalid_radio\s*;\s*\}",
        )
        self.assertRegex(
            channel_loop,
            r"double\s+radio_number\s*=\s*json_value_get_number\s*\(\s*radio_v\s*\)\s*;",
        )
        self.assertRegex(
            channel_loop,
            r"if\s*\(\s*radio_number\s*!=\s*0\s*&&\s*radio_number\s*!=\s*1\s*\)\s*"
            r"\{\s*goto\s+lora_invalid_radio\s*;\s*\}",
        )
        cleanup = re.search(r"\blora_invalid_radio\s*:\s*(?P<body>.*)\Z", get_body, re.DOTALL)
        self.assertIsNotNone(cleanup, "非法 radio 应汇聚到单一清理路径")
        cleanup_body = cleanup.group("body")
        for value in ("radios_v", "freqs_v", "res", "gc"):
            self.assertEqual(
                len(self.code_matches(cleanup_body, rf"json_value_free\s*\(\s*{value}\s*\)\s*;")),
                1,
                f"错误路径应恰好释放一次 {value}",
            )
        self.assertRegex(
            cleanup_body,
            r"return\s+respond_err\s*\(\s*resp\s*,\s*status\s*,\s*500\s*,\s*"
            r"\"invalid chan_multiSF radio\"\s*\)\s*;",
        )


if __name__ == "__main__":
    unittest.main()
