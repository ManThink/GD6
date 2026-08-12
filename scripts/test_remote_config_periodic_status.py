"""Remote Config 周期综合状态上报的源码合约测试。"""

import json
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


def case_body(source: str, label: str) -> str:
    start_match = re.search(rf"case\s+{re.escape(label)}\s*:", source)
    if not start_match:
        raise AssertionError(f"找不到 case {label}")
    next_match = re.search(r"\n\s*(?:case\s+\w+\s*:|default\s*:)", source[start_match.end():])
    end = start_match.end() + next_match.start() if next_match else len(source)
    return source[start_match.start():end]


def mqtt_api_calls_while_status_locked(source: str) -> list[str]:
    """返回被 status_mtx 临界区包围的 MQTT API 调用。"""
    status_by_indent = {}
    violations = []
    token_pattern = re.compile(
        r"(?P<lock>\bstatus_lock\s*\(\s*\)\s*;)"
        r"|(?P<unlock>\bstatus_unlock\s*\(\s*\)\s*;)"
        r"|(?P<mqtt>\besp_mqtt_client_\w+\s*\()"
    )
    for line_number, line in enumerate(source.splitlines(), 1):
        indent = len(line) - len(line.lstrip())
        for match in token_pattern.finditer(line):
            if match.lastgroup == "lock":
                status_by_indent[indent] = "locked"
            elif match.lastgroup == "unlock":
                status_by_indent[indent] = "unlocked"
            else:
                enclosing_indents = [level for level in status_by_indent if level <= indent]
                enclosing_status = (
                    status_by_indent[max(enclosing_indents)] if enclosing_indents else None
                )
                if enclosing_status == "locked":
                    violations.append(
                        f"第 {line_number} 行：{match.group('mqtt')[:-1].strip()}"
                    )
    return violations


class RemoteConfigPeriodicStatusTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.remote = (ROOT / "src/remote_config.c").read_text(encoding="utf-8")
        cls.component_cmake = (ROOT / "src/CMakeLists.txt").read_text(encoding="utf-8")
        cls.platformio = (ROOT / "platformio.ini").read_text(encoding="utf-8")
        cls.sdkconfig_defaults = (ROOT / "sdkconfig.defaults").read_text(
            encoding="utf-8"
        )
        cls.sdkconfig = (ROOT / "sdkconfig.esp32-s3-devkitc-1").read_text(
            encoding="utf-8"
        )
        cls.protocol = (ROOT / "docs/mqtt-remote-config-protocol.md").read_text(
            encoding="utf-8"
        )

    def periodic_status_section(self, protocol: str) -> str:
        section_title = "### 4.4 设备主动周期状态上报"
        self.assertIn(section_title, protocol)
        section = protocol.split(section_title, 1)[1]
        return section.split("## 5.", 1)[0]

    def mutate_periodic_status_section(
        self, protocol: str, original: str, replacement: str
    ) -> str:
        section_title = "### 4.4 设备主动周期状态上报"
        prefix, section_and_suffix = protocol.split(section_title, 1)
        section, suffix = section_and_suffix.split("## 5.", 1)
        mutated_section = section.replace(original, replacement, 1)
        self.assertNotEqual(mutated_section, section)
        return prefix + section_title + mutated_section + "## 5." + suffix

    def assert_periodic_status_protocol(self, protocol: str) -> None:
        section = self.periodic_status_section(protocol)
        for text in (
            "`topic_resp`",
            "连接成功后立即",
            "每 60 秒",
            "断线期间不缓存、不补发",
            "重连后立即",
            "不追赶历史周期",
            "配置项 `qos`",
            "`retain=0`",
            "`tx_response_count`",
        ):
            self.assertIn(text, section)

        envelope_match = re.search(r"```json\s*(\{.*?\})\s*```", section, re.S)
        self.assertIsNotNone(envelope_match)
        envelope = json.loads(envelope_match.group(1))
        self.assertIn("request_id", envelope)
        self.assertIn("domain", envelope)
        self.assertIn("code", envelope)
        self.assertIn("data", envelope)
        self.assertIn("error", envelope)
        self.assertEqual(envelope["request_id"], "periodic-status")
        self.assertEqual(envelope["domain"], "periodic_status")
        self.assertEqual(envelope["code"], 200)
        self.assertIsInstance(envelope["data"], dict)
        self.assertEqual(
            set(envelope["data"]),
            {"system", "ethernet", "wifi_ap", "lora", "spiffs"},
        )
        self.assertIsNone(envelope["error"])
        self.assertRegex(
            section,
            r"状态生成失败时发布\s+`code: 500`、`data: null`\s+和具体\s+`error`",
        )

    def test协议明确周期状态的完整信封和调度语义(self) -> None:
        self.assert_periodic_status_protocol(self.protocol)

    def test协议契约拒绝周期状态关键字段和语义变异(self) -> None:
        mutations = (
            ("qos", "配置项 `qos`", "配置项"),
            (
                "domain",
                '"domain": "periodic_status"',
                '"domain": "status"',
            ),
            ("成功code", '  "code": 200,\n', ""),
            (
                "成功data",
                '"data": {\n    "system": {},\n    "ethernet": {},\n'
                '    "wifi_ap": {},\n    "lora": {},\n    "spiffs": {}\n  },',
                "",
            ),
            ("成功error", '"error": null', '"missing_error": null'),
            ("失败code", "`code: 500`", "code"),
            ("失败data", "`data: null`", "data"),
            ("失败error", "具体 `error`", "具体错误说明"),
            (
                "排除状态域",
                '"spiffs": {}',
                '"spiffs": {},\n    "cellular_status": {}',
            ),
            ("不追赶历史周期", "不追赶历史周期", "追赶历史周期"),
        )
        for name, original, replacement in mutations:
            with self.subTest(name=name):
                mutated = self.mutate_periodic_status_section(
                    self.protocol, original, replacement
                )
                with self.assertRaises(AssertionError):
                    self.assert_periodic_status_protocol(mutated)

    def test协议明确周期状态的topic信封和连接语义(self) -> None:
        section_title = "### 4.4 设备主动周期状态上报"
        self.assertIn(section_title, self.protocol)
        section = self.protocol.split(section_title, 1)[1]
        section = section.split("## 5.", 1)[0]
        for text in (
            "`topic_resp`",
            '`request_id: "periodic-status"`',
            '`domain: "periodic_status"`',
            "连接成功后立即",
            "每 60 秒",
            "断线期间不缓存、不补发",
            "重连后立即",
            "`retain=0`",
            "`tx_response_count`",
        ):
            self.assertIn(text, section)

    def test周期常量和队列消息类型明确(self) -> None:
        self.assertRegex(self.remote, r"#define\s+RC_STATUS_PERIOD_MS\s+60000\b")
        self.assertRegex(
            self.remote,
            r"typedef\s+enum\s*\{[^}]*RC_MSG_REQUEST[^}]*"
            r"RC_MSG_CONNECTION_CHANGED[^}]*\}\s*rc_msg_type_t\s*;",
        )
        self.assertRegex(
            self.remote,
            r"typedef\s+struct\s*\{[^}]*rc_msg_type_t\s+type\s*;"
            r"[^}]*char\s*\*\s*payload\s*;[^}]*\}\s*rc_msg_t\s*;",
        )

    def test连接事件只更新代数并唤醒工作线程(self) -> None:
        connected = case_body(function_body(self.remote, "mqtt_event_handler"), "MQTT_EVENT_CONNECTED")
        self.assertIn("s.connection_generation++;", connected)
        self.assertIn(".type = RC_MSG_CONNECTION_CHANGED", connected)
        self.assertIn("xQueueSendToFront(s.queue, &wake, 0)", connected)
        self.assertNotIn("config_rpc_get", connected)
        self.assertNotIn("build_periodic_status_message", connected)

    def test周期消息复用综合状态和固定信封(self) -> None:
        body = function_body(self.remote, "build_periodic_status_message")
        self.assertIn('config_rpc_get("status", &status_json, &status);', body)
        self.assertNotIn('"cellular_status"', body)
        self.assertNotIn('"mqtt_bridge_status"', body)
        self.assertIn('periodic_status_set_string(o, "request_id", "periodic-status")', body)
        self.assertIn(
            'periodic_status_set_string(o, "domain", "periodic_status")', body
        )
        self.assertNotIn(
            'periodic_status_set_string(o, "domain", "status")', body
        )
        self.assertIn('periodic_status_set_number(o, "code", 200)', body)
        self.assertIn('periodic_status_set_number(o, "code", 500)', body)
        self.assertIn('periodic_status_set_value(o, "data", &status_value)', body)
        self.assertIn('periodic_status_set_null(o, "data")', body)
        self.assertIn('periodic_status_set_null(o, "error")', body)
        self.assertIn('periodic_status_set_string(o, "error", error_text)', body)

    def test信封构造失败完整清理且不伪造成功(self) -> None:
        body = function_body(self.remote, "build_periodic_status_message")
        self.assertIn("rpc_err == ESP_OK && status == 200", body)
        self.assertIn("json_value_get_type(status_value) == JSONObject", body)
        self.assertIn("json_serialize_to_string(root)", body)
        self.assertIn("free(status_json);", body)
        self.assertIn("json_value_free(status_value);", body)
        self.assertIn("json_value_free(root);", body)
        self.assertIn("return out;", body)

    def test周期信封设置函数在失败时释放未挂载值(self) -> None:
        helper = function_body(self.remote, "periodic_status_set_value")
        self.assertRegex(
            self.remote,
            r"periodic_status_set_value\s*\([^;]*JSON_Value\s*\*\*\s*value\s*\)",
        )
        self.assertIn("json_object_set_value(object, name, *value) == JSONSuccess", helper)
        self.assertIn("json_value_free(*value);", helper)
        self.assertGreaterEqual(helper.count("*value = NULL;"), 2)

        body = function_body(self.remote, "build_periodic_status_message")
        self.assertIn("periodic_status_set_string", body)
        self.assertIn("periodic_status_set_number", body)
        self.assertIn("periodic_status_set_null", body)
        self.assertIn("periodic_status_set_value(o, \"data\", &status_value)", body)

    def test所有MQTT_API都不跨越状态锁临界区(self) -> None:
        self.assertEqual([], mqtt_api_calls_while_status_locked(self.remote))

    def test生命周期锁保护发布到停止销毁的完整区间(self) -> None:
        self.assertRegex(
            self.remote,
            r"SemaphoreHandle_t\s+mqtt_mtx\s*;",
        )
        response = function_body(self.remote, "publish_response")
        self.assertIn("mqtt_lock();", response)
        publish = response.index("esp_mqtt_client_publish(")
        self.assertLess(response.index("mqtt_lock();"), publish)
        self.assertGreater(response.index("mqtt_unlock();", publish), publish)

        stop = function_body(self.remote, "stop_mqtt")
        connected = stop.index("s.broker_connected = false;")
        lifecycle_lock = stop.index("mqtt_lock();", connected)
        stop_client = stop.index("esp_mqtt_client_stop(", lifecycle_lock)
        destroy = stop.index("esp_mqtt_client_destroy(s.mqtt);")
        lifecycle_unlock = stop.index("mqtt_unlock();", destroy)
        self.assertLess(connected, lifecycle_lock)
        self.assertLess(lifecycle_lock, stop_client)
        self.assertLess(stop_client, destroy)
        self.assertLess(destroy, lifecycle_unlock)

        event = case_body(function_body(self.remote, "mqtt_event_handler"), "MQTT_EVENT_CONNECTED")
        self.assertIn("if (!s.mqtt_started)", event)
        self.assertNotIn("esp_mqtt_client_", event)

    def test在连接事件可能到达前标记消息客户端已启动(self) -> None:
        start = function_body(self.remote, "start_mqtt")
        started = start.index("s.mqtt_started = true;")
        client_start = start.index("esp_mqtt_client_start(s.mqtt)")
        self.assertLess(started, client_start)

        failure = start[client_start:]
        self.assertIn("s.mqtt_started = false;", failure)
        self.assertIn("status_lock();", failure)
        self.assertIn("status_unlock();", failure)

    def test工作线程按连接代数立即触发并安全地每分钟触发(self) -> None:
        tick = function_body(self.remote, "tick_reached")
        self.assertIn("(int32_t)(now - deadline) >= 0", tick)

        body = function_body(self.remote, "worker_task")
        self.assertIn("xQueueReceive(s.queue, &m, pdMS_TO_TICKS(500))", body)
        self.assertIn("broker_connection_snapshot(&connected, &generation);", body)
        self.assertIn("generation != seen_connection_generation", body)
        self.assertIn("tick_reached(now, next_status_tick)", body)
        self.assertEqual(body.count("publish_periodic_status(generation);"), 1)
        self.assertIn("pdMS_TO_TICKS(RC_STATUS_PERIOD_MS)", body)
        self.assertIn("periodic_active = false;", body)

    def test周期发布在生成前和原子发布路径中都校验预期连接代数(self) -> None:
        self.assertRegex(
            self.remote,
            r"publish_periodic_status\s*\(\s*uint32_t\s+expected_generation\s*\)",
        )
        periodic = function_body(self.remote, "publish_periodic_status")
        prebuild_guard = periodic.index(
            "broker_connection_matches(expected_generation)"
        )
        build = periodic.index("build_periodic_status_message()", prebuild_guard)
        publish = periodic.index(
            "publish_periodic_response_atomic(out, expected_generation)", build
        )
        self.assertLess(prebuild_guard, build)
        self.assertLess(build, publish)

        response = function_body(self.remote, "publish_periodic_response_atomic")
        mqtt_api_lock = response.index("MQTT_API_LOCK(mqtt)")
        status_lock = response.index("status_lock();", mqtt_api_lock)
        final_guard = response.index(
            "s.connection_generation == expected_generation", status_lock
        )
        connected_guard = response.index(
            "mqtt->state == MQTT_STATE_CONNECTED", status_lock
        )
        status_unlock = response.index("status_unlock();", final_guard)
        mqtt_publish = response.index("esp_mqtt_client_publish(", final_guard)
        mqtt_api_unlock = response.find("MQTT_API_UNLOCK(mqtt)", mqtt_publish)
        self.assertNotEqual(-1, mqtt_api_unlock)
        self.assertLess(mqtt_api_lock, status_lock)
        self.assertLess(status_lock, final_guard)
        self.assertLess(status_lock, connected_guard)
        self.assertLess(final_guard, status_unlock)
        self.assertLess(connected_guard, status_unlock)
        self.assertLess(status_unlock, mqtt_publish)
        self.assertLess(final_guard, mqtt_publish)
        self.assertLess(connected_guard, mqtt_publish)
        self.assertLess(mqtt_publish, mqtt_api_unlock)
        self.assertIn("s.topic_resp", response)
        self.assertRegex(
            response,
            r"esp_mqtt_client_publish\([^;]+s\.cfg\.qos\s*,\s*0\s*\)",
        )
        self.assertIn('#include "mqtt_client_priv.h"', self.remote)
        self.assertIn("esp-mqtt/lib/include", self.component_cmake)
        self.assertNotIn("cnt_rx_request", periodic)
        self.assertNotIn("cnt_auth_fail", periodic)
        self.assertNotIn("last_request_ms", periodic)
        self.assertNotIn("last_op", periodic)

    def test最终检查后发生重连时回调必须延后到旧连接发布完成(self) -> None:
        def simulate(hold_api_lock: bool) -> list[tuple[int, int]]:
            connection = {"connected": True, "generation": 1}
            published = []
            callback_pending = False
            expected_generation = 1

            matches = (
                connection["connected"]
                and connection["generation"] == expected_generation
            )
            self.assertTrue(matches)

            # 精确注入复审指出的窗口：最终检查刚结束，MQTT task 随即断线并重连。
            if hold_api_lock:
                callback_pending = True
            else:
                connection["connected"] = False
                connection["generation"] = 2
                connection["connected"] = True

            if matches:
                published.append((expected_generation, connection["generation"]))

            if callback_pending:
                connection["connected"] = False
                connection["generation"] = 2
                connection["connected"] = True

            return published

        # 旧实现允许旧代数消息落到新连接；内部 API 锁必须把回调延后到 publish 后。
        self.assertEqual([(1, 2)], simulate(hold_api_lock=False))
        self.assertEqual([(1, 1)], simulate(hold_api_lock=True))

        response = function_body(self.remote, "publish_periodic_response_atomic")
        mqtt_api_lock = response.index("MQTT_API_LOCK(mqtt)")
        status_lock = response.index("status_lock();", mqtt_api_lock)
        final_guard = response.index(
            "s.connection_generation == expected_generation", status_lock
        )
        status_unlock = response.index("status_unlock();", final_guard)
        mqtt_publish = response.index("esp_mqtt_client_publish(", final_guard)
        mqtt_api_unlock = response.find("MQTT_API_UNLOCK(mqtt)", mqtt_publish)
        self.assertNotEqual(-1, mqtt_api_unlock)
        self.assertLess(mqtt_api_lock, status_lock)
        self.assertLess(status_lock, final_guard)
        self.assertLess(final_guard, status_unlock)
        self.assertLess(status_unlock, mqtt_publish)
        self.assertLess(final_guard, mqtt_publish)
        self.assertLess(mqtt_publish, mqtt_api_unlock)

    def test周期QoS出站项断线后不补发且保留普通RPC(self) -> None:
        rpc = {"id": 7, "kind": "rpc"}
        periodic_success = {"id": 11, "kind": "periodic"}
        periodic_write_failed = {"id": 12, "kind": "periodic"}

        def drop_tracked_periodic(outbox: list[dict], tracked: set[int]) -> list[dict]:
            return [
                item
                for item in outbox
                if not (item["kind"] == "periodic" and item["id"] in tracked)
            ]

        # (a) QoS1 已发送但 PUBACK 尚未到达：断线必须只删除已跟踪周期项。
        after_unacked_disconnect = drop_tracked_periodic(
            [rpc, periodic_success], {periodic_success["id"]}
        )
        self.assertEqual([rpc], after_unacked_disconnect)

        # (b) 同步写失败先触发 DISCONNECTED，当前项尚未加入 tracker；publish
        # 返回后必须按本次 pending id 补删，不能留到下一代连接。
        after_nested_disconnect = drop_tracked_periodic(
            [rpc, periodic_write_failed], set()
        )
        self.assertEqual([rpc, periodic_write_failed], after_nested_disconnect)
        after_failed_publish_cleanup = [
            item
            for item in after_nested_disconnect
            if item["id"] != periodic_write_failed["id"]
        ]

        # (c) 重连时 outbox 仅允许保留并发送普通 RPC。
        self.assertEqual([rpc], after_failed_publish_cleanup)
        self.assertEqual(["rpc"], [item["kind"] for item in after_failed_publish_cleanup])

        drop_all = function_body(self.remote, "periodic_outbox_drop_all")
        self.assertRegex(
            drop_all,
            r"outbox_delete\s*\(\s*mqtt->outbox\s*,\s*entry->msg_id\s*,\s*"
            r"MQTT_MSG_TYPE_PUBLISH\s*\)",
        )
        self.assertNotIn("outbox_delete_all_items", drop_all)

        periodic = function_body(self.remote, "publish_periodic_response_atomic")
        qos_guard = periodic.index("if (s.cfg.qos > 0)")
        allocate = periodic.index("malloc(sizeof(*pending))", qos_guard)
        allocation_guard = periodic.index("if (!pending)", allocate)
        publish = periodic.index("esp_mqtt_client_publish(", allocation_guard)
        self.assertLess(qos_guard, allocate)
        self.assertLess(allocate, allocation_guard)
        self.assertLess(allocation_guard, publish)
        self.assertIn("return;", periodic[allocation_guard:publish])
        self.assertIn("s.periodic_publish_in_progress = pending;", periodic)
        self.assertIn("s.periodic_publish_disconnected", periodic)
        self.assertIn("pending->msg_id = msg_id;", periodic)
        self.assertIn("s.periodic_outbox = pending;", periodic)
        self.assertIn(
            "failed_msg_id = mqtt->mqtt_state.pending_msg_id", periodic
        )
        self.assertRegex(
            periodic,
            r"outbox_delete\s*\(\s*mqtt->outbox\s*,\s*failed_msg_id\s*,\s*"
            r"MQTT_MSG_TYPE_PUBLISH\s*\)",
        )

        event = function_body(self.remote, "mqtt_event_handler")
        connected = case_body(event, "MQTT_EVENT_CONNECTED")
        disconnected = case_body(event, "MQTT_EVENT_DISCONNECTED")
        published = case_body(event, "MQTT_EVENT_PUBLISHED")
        self.assertIn("periodic_outbox_drop_all(ev->client);", connected)
        self.assertIn("periodic_outbox_drop_all(ev->client);", disconnected)
        self.assertIn("s.periodic_publish_disconnected = true;", disconnected)
        self.assertIn("periodic_outbox_forget(ev->msg_id);", published)

        ordinary = function_body(self.remote, "publish_response")
        self.assertNotIn("periodic_outbox", ordinary)
        self.assertNotIn("outbox_delete", ordinary)

        stop = function_body(self.remote, "stop_mqtt")
        destroy = stop.index("esp_mqtt_client_destroy(s.mqtt);")
        reset = stop.index("periodic_outbox_reset();", destroy)
        self.assertLess(destroy, reset)

        start = function_body(self.remote, "start_mqtt")
        reset = start.index("periodic_outbox_reset();")
        init = start.index("esp_mqtt_client_init(&cfg)", reset)
        self.assertLess(reset, init)

    def test周期tracker跟随SDK过期删除事件释放(self) -> None:
        self.assertIn(
            "CONFIG_MQTT_REPORT_DELETED_MESSAGES=y", self.sdkconfig_defaults
        )
        self.assertIn("CONFIG_MQTT_REPORT_DELETED_MESSAGES=y", self.sdkconfig)
        event = function_body(self.remote, "mqtt_event_handler")
        deleted = case_body(event, "MQTT_EVENT_DELETED")
        self.assertIn("periodic_outbox_forget(ev->msg_id);", deleted)

    def test递增消息ID防止周期tracker误删普通RPC(self) -> None:
        def delete_first_publish(outbox: list[dict], msg_id: int) -> list[dict]:
            remaining = list(outbox)
            for index, item in enumerate(remaining):
                if item["id"] == msg_id and item["type"] == "PUBLISH":
                    del remaining[index]
                    break
            return remaining

        # 随机 ID 不查 outbox：普通 RPC 与周期状态碰撞时，按 id + PUBLISH
        # 会先误删 RPC，真正的周期项反而留到重连补发。
        colliding = [
            {"id": 42, "type": "PUBLISH", "kind": "rpc"},
            {"id": 42, "type": "PUBLISH", "kind": "periodic"},
        ]
        after_collision_cleanup = delete_first_publish(colliding, 42)
        self.assertEqual(["periodic"], [item["kind"] for item in after_collision_cleanup])

        # 递增 ID 在活动窗口内不重复，定向清理只删除周期项并保留普通 RPC。
        incremental = [
            {"id": 42, "type": "PUBLISH", "kind": "rpc"},
            {"id": 43, "type": "PUBLISH", "kind": "periodic"},
        ]
        after_incremental_cleanup = delete_first_publish(incremental, 43)
        self.assertEqual(["rpc"], [item["kind"] for item in after_incremental_cleanup])

        self.assertIn("CONFIG_MQTT_MSG_ID_INCREMENTAL=y", self.sdkconfig_defaults)
        self.assertIn("CONFIG_MQTT_MSG_ID_INCREMENTAL=y", self.sdkconfig)
        self.assertRegex(
            self.remote,
            r"#ifndef\s+CONFIG_MQTT_MSG_ID_INCREMENTAL\s+"
            r"#error\s+\"[^\"]*MQTT[^\"]*递增[^\"]*\"\s+#endif",
        )

    def test私有MQTT锁依赖精确钉死ESP_IDF版本(self) -> None:
        self.assertRegex(
            self.platformio,
            r"platform_packages\s*=\s*\n\s*"
            r"platformio/framework-espidf\s*@\s*3\.50503\.0\b",
        )
        self.assertIn('#include "esp_idf_version.h"', self.remote)
        self.assertRegex(
            self.remote,
            r"#if\s+ESP_IDF_VERSION\s*!=\s*ESP_IDF_VERSION_VAL\(5\s*,\s*5\s*,\s*3\)"
            r"\s+#error\s+\"[^\"]*ESP-IDF 5\.5\.3[^\"]*\"\s+#endif",
        )

    def test禁用MQTT内部API锁时拒绝编译(self) -> None:
        self.assertRegex(
            self.remote,
            r"#ifdef\s+CONFIG_MQTT_DISABLE_API_LOCKS\s+"
            r"#error\s+\"[^\"]*MQTT API 锁[^\"]*\"\s+"
            r"#endif",
        )

    def test连接代数变化丢弃旧消息且新代数只立即发布一次(self) -> None:
        worker = function_body(self.remote, "worker_task")
        self.assertIn("publish_periodic_status(generation);", worker)

        # 每项为 worker 快照代数和最终发布门槛看到的代数；None 表示断线。
        attempts = ((1, 2), (2, 2), (2, 2))
        periodic_active = False
        seen_generation = 0
        published_generations = []
        for snapshot_generation, final_generation in attempts:
            if snapshot_generation is None:
                periodic_active = False
                continue
            if not periodic_active or snapshot_generation != seen_generation:
                if final_generation == snapshot_generation:
                    published_generations.append(snapshot_generation)
                periodic_active = True
                seen_generation = snapshot_generation

        self.assertEqual([2], published_generations)

    def test协议默认Topic前缀与运行时宏一致且源码映射稳定(self) -> None:
        self.assertNotIn("/gd6/", self.protocol)
        self.assertIn("/gd6/{username_or_default}/cfg/req/{gateway_id}", self.protocol)
        self.assertIn("/gd6/default/cfg/req/", self.protocol)
        source_map = self.protocol.split("## 10. 源码对应关系", 1)[1]
        self.assertNotRegex(source_map, r"src/remote_config\.c:\d")
        for function_name in (
            "publish_response()",
            "handle_request()",
            "mqtt_event_handler()",
            "start_mqtt()",
            "remote_config_start()",
        ):
            self.assertIn(function_name, source_map)

    def test请求和控制消息分别处理并安全清理(self) -> None:
        event_body = function_body(self.remote, "mqtt_event_handler")
        data = case_body(event_body, "MQTT_EVENT_DATA")
        self.assertIn(".type = RC_MSG_REQUEST", data)

        worker = function_body(self.remote, "worker_task")
        self.assertIn("if (m.type == RC_MSG_REQUEST)", worker)
        self.assertIn("handle_request(m.payload);", worker)
        self.assertIn("free(m.payload);", worker)

        stop = function_body(self.remote, "remote_config_stop")
        self.assertIn("if (m.type == RC_MSG_REQUEST) free(m.payload);", stop)

    def test不新增第二个任务或ESP定时器(self) -> None:
        self.assertEqual(self.remote.count("xTaskCreatePinnedToCore("), 1)
        self.assertNotIn("esp_timer_create(", self.remote)
        self.assertNotIn("esp_timer_start_periodic(", self.remote)


if __name__ == "__main__":
    unittest.main()
