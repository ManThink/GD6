"""内部内存压力收敛的源码合约测试。"""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def function_body(source: str, function_name: str) -> str:
    """提取简单 C 函数体，供调用顺序合约使用。"""
    match = re.search(
        rf"\b{re.escape(function_name)}\s*\([^;]*?\)\s*\{{",
        source,
        flags=re.DOTALL,
    )
    if not match:
        raise AssertionError(f"未找到函数：{function_name}")

    depth = 1
    for index in range(match.end(), len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[match.end():index]
    raise AssertionError(f"函数体未闭合：{function_name}")


class InternalMemoryPressureHardeningTest(unittest.TestCase):
    def test固件数组为只读(self) -> None:
        firmware_arrays = {
            "components/sx1302_hal/src/agc_fw_sx1250.var": "agc_firmware_sx1250",
            "components/sx1302_hal/src/agc_fw_sx1257.var": "agc_firmware_sx125x",
            "components/sx1302_hal/src/arb_fw.var": "arb_firmware",
            "components/sx1302_hal/src/cal_fw.var": "cal_firmware_sx125x",
        }

        for relative_path, symbol in firmware_arrays.items():
            with self.subTest(path=relative_path):
                source = (ROOT / relative_path).read_text(encoding="utf-8")
                self.assertRegex(
                    source,
                    rf"static\s+const\s+uint8_t\s+{re.escape(symbol)}\s*"
                    r"\[8192\]\s*=",
                )

    def test启动阶段记录内部堆和PSRAM指标(self) -> None:
        diag_header_path = ROOT / "src/memory_diag.h"
        diag_source_path = ROOT / "src/memory_diag.c"
        self.assertTrue(diag_header_path.exists(), "尚未创建 memory_diag.h")
        self.assertTrue(diag_source_path.exists(), "尚未创建 memory_diag.c")

        header = diag_header_path.read_text(encoding="utf-8")
        diag = diag_source_path.read_text(encoding="utf-8")
        main = (ROOT / "src/main.c").read_text(encoding="utf-8")

        self.assertRegex(
            header,
            r"void\s+memory_diag_log\s*\(\s*const\s+char\s*\*\s*stage\s*\)\s*;",
        )
        for expression in (
            "heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)",
            "heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)",
            "heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)",
            "heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)",
        ):
            self.assertIn(expression, diag)
        for field in (
            "stage=%s",
            "internal_free=%u",
            "internal_largest=%u",
            "internal_min=%u",
            "psram_free=%u",
        ):
            self.assertIn(field, diag)

        stages = (
            "phase0_core_ready",
            "phase3_network_ready",
            "remote_config_after_start",
            "mqtt_bridge_after_start",
            "pkt_fwd_before_start",
            "pkt_fwd_start_failed",
            "pkt_fwd_start_ok",
        )
        for stage in stages:
            self.assertIn(f'memory_diag_log("{stage}");', main)

        app_main = function_body(main, "app_main")
        before = app_main.index('memory_diag_log("pkt_fwd_before_start");')
        start = app_main.index("pkt_fwd_start()", before)
        failed = app_main.index('memory_diag_log("pkt_fwd_start_failed");', start)
        success_branch = app_main.index("} else {", failed)
        succeeded = app_main.index('memory_diag_log("pkt_fwd_start_ok");', success_branch)
        self.assertLess(before, start)
        self.assertLess(start, failed)
        self.assertLess(failed, success_branch)
        self.assertLess(success_branch, succeeded)

    def test桥接UDP缓冲区仅从PSRAM分配(self) -> None:
        bridge = (ROOT / "src/mqtt_bridge.c").read_text(encoding="utf-8")
        self.assertIn('#include "esp_heap_caps.h"', bridge)

        allocation = (
            "heap_caps_malloc(UDP_RX_BUFSIZE, "
            "MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)"
        )
        for task_name in ("udp_up_task", "udp_dn_task"):
            with self.subTest(task=task_name):
                body = function_body(bridge, task_name)
                self.assertEqual(1, body.count(allocation))
                self.assertEqual(1, body.count("heap_caps_free(buf);"))
                self.assertNotRegex(body, r"\bmalloc\s*\(\s*UDP_RX_BUFSIZE\s*\)")
                self.assertNotRegex(body, r"(?<!heap_caps_)\bfree\s*\(\s*buf\s*\)")

    def test两个MQTT客户端共享64KiB出站上限(self) -> None:
        limits_path = ROOT / "src/mqtt_memory_limits.h"
        self.assertTrue(limits_path.exists(), "尚未创建 MQTT 内存上限共享头文件")

        limits = limits_path.read_text(encoding="utf-8")
        self.assertRegex(
            limits,
            r"#define\s+GD6_MQTT_OUTBOX_LIMIT_BYTES\s+\(64\s*\*\s*1024\)",
        )

        for relative_path in ("src/mqtt_bridge.c", "src/remote_config.c"):
            with self.subTest(path=relative_path):
                source = (ROOT / relative_path).read_text(encoding="utf-8")
                self.assertIn('#include "mqtt_memory_limits.h"', source)
                start_mqtt = function_body(source, "start_mqtt")
                self.assertEqual(
                    1,
                    start_mqtt.count(
                        "cfg.outbox.limit = GD6_MQTT_OUTBOX_LIMIT_BYTES;"
                    ),
                )


if __name__ == "__main__":
    unittest.main()
