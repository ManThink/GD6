"""config_rpc 后台 LoRa 重启单实例调度的源码合约测试。"""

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


class ConfigRpcRestartSingletonTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = (ROOT / "src/config_rpc.c").read_text(encoding="utf-8")
        cls.header = (ROOT / "src/config_rpc.h").read_text(encoding="utf-8")

    def test_调度接口返回esp_err_t(self) -> None:
        self.assertRegex(
            self.header,
            r"esp_err_t\s+config_rpc_schedule_pkt_fwd_restart\s*\(\s*void\s*\)",
        )

    def test_首次创建后只通过notification调度(self) -> None:
        body = function_body(self.source, "config_rpc_schedule_pkt_fwd_restart")
        existing = body.index("s_pkt_fwd_restart_task != NULL")
        create = body.index("xTaskCreatePinnedToCore(")
        notify = body.index("xTaskNotifyGive(")
        self.assertLess(existing, create)
        self.assertGreater(notify, create)
        self.assertEqual(
            self.source.count("xTaskCreatePinnedToCore(pkt_fwd_restart_task"),
            1,
        )

    def test_worker常驻并把累计请求合并为一次(self) -> None:
        schedule = function_body(self.source, "config_rpc_schedule_pkt_fwd_restart")
        task = function_body(self.source, "pkt_fwd_restart_task")
        self.assertIn("s_pkt_fwd_restart_creating = false;", schedule)
        self.assertIn("for (;;)", task)
        self.assertIn("ulTaskNotifyTake(pdTRUE, portMAX_DELAY);", task)
        self.assertNotIn("vTaskDelete(NULL);", task)

    def test_两个配置调用方检查调度失败(self) -> None:
        self.assertGreaterEqual(
            self.source.count(
                "config_rpc_schedule_pkt_fwd_restart() != ESP_OK"
            ),
            2,
        )

    def test_两个配置入口按期望驱动调度而不依赖瞬时运行态(self) -> None:
        lora = function_body(self.source, "cr_lora_set")
        lora_apply = lora[lora.index("JSON_Status st"):]
        self.assertIn("expected_driver == UPLINK_PKTFWD", lora_apply)
        self.assertNotIn("pkt_fwd_is_running()", lora_apply)

        mqtt = function_body(self.source, "cr_mqtt_bridge_set")
        mqtt_apply = mqtt[mqtt.index("need_pkt_fwd_restart"):]
        self.assertIn("expected_driver == UPLINK_PKTFWD", mqtt_apply)
        self.assertNotIn("pkt_fwd_is_running()", mqtt_apply)
        self.assertIn("json_value_free(r);", mqtt_apply)

    def test_同步和异步重启共用静态mutex串行化helper(self) -> None:
        self.assertIn(
            "StaticSemaphore_t s_pkt_fwd_restart_mutex_storage",
            self.source,
        )
        ensure = function_body(self.source, "ensure_pkt_fwd_restart_mutex")
        self.assertIn("xSemaphoreCreateMutexStatic(", ensure)
        self.assertIn("portENTER_CRITICAL(", ensure)
        self.assertIn("portEXIT_CRITICAL(", ensure)

        once = function_body(self.source, "pkt_fwd_restart_once")
        self.assertIn("xSemaphoreTake(", once)
        self.assertIn("xSemaphoreGive(", once)
        self.assertNotIn("portENTER_CRITICAL(", once)
        self.assertIn("if (!pkt_fwd_restart_allowed())", once)
        self.assertLess(
            once.index("if (!pkt_fwd_restart_allowed())"),
            once.index("pkt_fwd_start()"),
        )

        worker = function_body(self.source, "pkt_fwd_restart_task")
        restart = function_body(self.source, "config_rpc_restart")
        self.assertIn("pkt_fwd_restart_once();", worker)
        self.assertIn("pkt_fwd_restart_once();", restart)
        for body in (worker, restart):
            self.assertNotIn("sx1302_selftest()", body)
            self.assertNotIn("pkt_fwd_start()", body)

    def test_同步RPC传播本次LoRa重启真实结果(self) -> None:
        restart = function_body(self.source, "config_rpc_restart")
        call = restart.index("pkt_fwd_restart_once();")
        failure = restart.index("restart_err != ESP_OK", call)
        success = restart.index('"restarted"', failure)
        self.assertLess(call, failure)
        self.assertLess(failure, success)

    def test_驱动冷切换窗口和当前BasicStation都禁止启动pktfwd(self) -> None:
        self.assertIn('#include "basicstation.h"', self.source)
        self.assertIn(
            "static bool s_uplink_driver_reboot_pending;",
            self.source,
        )
        self.assertIn(
            "static unsigned s_uplink_driver_change_in_progress;",
            self.source,
        )

        allowed = function_body(self.source, "pkt_fwd_restart_allowed")
        self.assertIn("s_uplink_driver_reboot_pending", allowed)
        self.assertIn("s_uplink_driver_change_in_progress", allowed)
        self.assertIn("basicstation_is_running()", allowed)
        self.assertIn("uplink_driver_get() == UPLINK_PKTFWD", allowed)

        begin = function_body(self.source, "begin_uplink_driver_change")
        finish = function_body(self.source, "finish_uplink_driver_change")
        self.assertIn("s_uplink_driver_change_in_progress++", begin)
        self.assertIn("s_uplink_driver_change_in_progress--", finish)
        self.assertIn("if (persisted)", finish)
        self.assertIn("s_uplink_driver_reboot_pending = true;", finish)

        once = function_body(self.source, "pkt_fwd_restart_once")
        schedule = function_body(
            self.source,
            "config_rpc_schedule_pkt_fwd_restart",
        )
        self.assertIn("if (!pkt_fwd_restart_allowed())", once)
        self.assertIn("if (!pkt_fwd_restart_allowed())", schedule)
        self.assertLess(
            once.index("if (!pkt_fwd_restart_allowed())"),
            once.index("sx1302_selftest()"),
        )

        lora = function_body(self.source, "cr_lora_set")
        serialize = lora.index("json_serialize_to_file(")
        mark = lora.index("begin_uplink_driver_change()")
        finish_change = lora.index(
            "finish_uplink_driver_change(st == JSONSuccess)",
            serialize,
        )
        failure = lora.index("if (st != JSONSuccess)", serialize)
        self.assertLess(mark, serialize)
        self.assertLess(serialize, finish_change)
        self.assertLess(finish_change, failure)


if __name__ == "__main__":
    unittest.main()
