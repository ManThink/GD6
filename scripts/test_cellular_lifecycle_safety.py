"""4G supervisor 单实例和事件处理器生命周期的源码合约测试。"""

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


class CellularLifecycleSafetyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.cellular = (ROOT / "src/cellular_4g.c").read_text(encoding="utf-8")
        cls.rpc = (ROOT / "src/config_rpc.c").read_text(encoding="utf-8")
        cls.route = (ROOT / "src/net_route_mgr.c").read_text(encoding="utf-8")

    def test_旧任务句柄非空时拒绝启动(self) -> None:
        body = function_body(self.cellular, "cellular_4g_init")
        lock = body.index("lifecycle_lock()")
        guard = body.index("if (s.sup_task != NULL)")
        create = body.index("xTaskCreatePinnedToCore(")
        self.assertLess(lock, guard)
        self.assertLess(guard, create)
        self.assertIn("return ESP_ERR_INVALID_STATE;", body[guard:create])

    def test_停止超时保留句柄并返回超时(self) -> None:
        body = function_body(self.cellular, "cellular_4g_deinit")
        lock = body.index("lifecycle_lock()")
        stopped = body.index("if (!s.running && s.sup_task == NULL)")
        stop_signal = body.index("xEventGroupSetBits(s.events, CELL_STOP_BIT)")
        unlock = body.index("lifecycle_unlock();", stop_signal)
        wait = body.index("xEventGroupWaitBits(")
        self.assertLess(lock, stopped)
        self.assertLess(stop_signal, unlock)
        self.assertLess(unlock, wait)
        timeout = body.index("if (!(bits & CELL_TASK_EXITED))")
        timeout_block = body[timeout:]
        self.assertIn("result = ESP_ERR_TIMEOUT;", timeout_block)
        self.assertIn("return result;", timeout_block)
        self.assertNotIn("s.sup_task = NULL;", timeout_block)

    def test_停止门闩保护退出完成位直到deinit结束等待(self) -> None:
        self.assertIn("bool                stop_in_progress", self.cellular)

        init = function_body(self.cellular, "cellular_4g_init")
        gate_guard = init.index("if (s.stop_in_progress)")
        clear_bits = init.index("xEventGroupClearBits(")
        self.assertLess(gate_guard, clear_bits)
        self.assertIn(
            "return ESP_ERR_INVALID_STATE;",
            init[gate_guard:clear_bits],
        )

        deinit = function_body(self.cellular, "cellular_4g_deinit")
        concurrent_guard = deinit.index("if (s.stop_in_progress)")
        set_gate = deinit.index("s.stop_in_progress = true;", concurrent_guard)
        first_unlock = deinit.index("lifecycle_unlock();", set_gate)
        wait = deinit.index("xEventGroupWaitBits(", first_unlock)
        relock = deinit.index("lifecycle_lock();", wait)
        reap = deinit.index("reap_exited_supervisor_locked()", relock)
        clear_gate = deinit.index("s.stop_in_progress = false;", relock)
        final_unlock = deinit.index("lifecycle_unlock();", clear_gate)
        result = deinit.index("return result;", final_unlock)
        self.assertLess(concurrent_guard, set_gate)
        self.assertLess(set_gate, first_unlock)
        self.assertLess(first_unlock, wait)
        self.assertLess(wait, relock)
        self.assertLess(relock, reap)
        self.assertLess(reap, clear_gate)
        self.assertLess(relock, clear_gate)
        self.assertLess(clear_gate, final_unlock)
        self.assertLess(final_unlock, result)

        supervisor = function_body(self.cellular, "supervisor_task")
        self.assertNotIn("s.stop_in_progress = false", supervisor)

    def test_supervisor退出发布完成并等待生命周期调用者回收(self) -> None:
        body = function_body(self.cellular, "supervisor_task")
        exit_path = body[body.index("out:"):]
        lock = exit_path.index("lifecycle_lock()")
        exited = exit_path.index("CELL_TASK_EXITED")
        unlock = exit_path.index("lifecycle_unlock();")
        suspend = exit_path.index("vTaskSuspend(NULL);")
        self.assertNotIn("unregister_ip_handler", exit_path)
        self.assertNotIn("s.sup_task = NULL;", exit_path)
        self.assertNotIn("vTaskDelete(NULL);", exit_path)
        self.assertLess(lock, exited)
        self.assertLess(exited, unlock)
        self.assertLess(unlock, suspend)

    def test_已退出supervisor在新生命周期开始前由锁内回收(self) -> None:
        helper = function_body(
            self.cellular,
            "reap_exited_supervisor_locked",
        )
        exited = helper.index("CELL_TASK_EXITED")
        parked = helper.index("eTaskGetState(s.sup_task) != eSuspended", exited)
        delete = helper.index("vTaskDelete(exited_task)", parked)
        clear = helper.index("s.sup_task = NULL;", delete)
        self.assertLess(exited, delete)
        self.assertLess(exited, parked)
        self.assertLess(parked, delete)
        self.assertLess(delete, clear)

        init = function_body(self.cellular, "cellular_4g_init")
        reap = init.index("reap_exited_supervisor_locked()")
        old_task_guard = init.index("if (s.sup_task != NULL)", reap)
        clear_bits = init.index("xEventGroupClearBits(", old_task_guard)
        create = init.index("xTaskCreatePinnedToCore(", clear_bits)
        self.assertLess(reap, old_task_guard)
        self.assertLess(old_task_guard, clear_bits)
        self.assertLess(clear_bits, create)

    def test_任务创建失败保留永久handler(self) -> None:
        body = function_body(self.cellular, "cellular_4g_init")
        failure = body.index("if (ok != pdPASS)")
        failure_block = body[failure:]
        self.assertNotIn("unregister_ip_handler", failure_block)
        self.assertIn("return ESP_FAIL;", failure_block)
        self.assertIn("lifecycle_unlock();", failure_block)

    def test_生命周期mutex使用静态控制块并在临界区内首次创建(self) -> None:
        self.assertIn("StaticSemaphore_t s_lifecycle_mutex_storage", self.cellular)
        body = function_body(self.cellular, "ensure_lifecycle_mutex")
        enter = body.index("portENTER_CRITICAL(")
        create = body.index("xSemaphoreCreateMutexStatic(")
        exit_ = body.index("portEXIT_CRITICAL(")
        self.assertLess(enter, create)
        self.assertLess(create, exit_)

    def test_加锁解锁调用不依赖configASSERT副作用(self) -> None:
        lock_body = function_body(self.cellular, "lifecycle_lock")
        unlock_body = function_body(self.cellular, "lifecycle_unlock")
        self.assertIn("BaseType_t taken = xSemaphoreTake(", lock_body)
        self.assertIn("configASSERT(taken == pdTRUE);", lock_body)
        self.assertIn("BaseType_t given = xSemaphoreGive(", unlock_body)
        self.assertIn("configASSERT(given == pdTRUE);", unlock_body)

    def test_init锁覆盖状态检查handler注册和任务创建(self) -> None:
        body = function_body(self.cellular, "cellular_4g_init")
        lock = body.index("lifecycle_lock()")
        running = body.index("if (s.running)")
        guard = body.index("if (s.sup_task != NULL)")
        register = body.index("register_ip_handlers()")
        create = body.index("xTaskCreatePinnedToCore(")
        final_unlock = body.rindex("lifecycle_unlock();")
        self.assertLess(lock, running)
        self.assertLess(running, guard)
        self.assertLess(guard, register)
        self.assertLess(register, create)
        self.assertLess(create, final_unlock)

    def test_每次请求按完整连接配置驱动运行态并允许相同配置重试(self) -> None:
        body = function_body(self.rpc, "cr_cellular_set")
        changed = body.index("bool connection_changed")
        for field in ("apn", "username", "password", "pin"):
            self.assertIn(f"strcmp(cur.{field}, next.{field})", body[changed:])

        disabled = body.index("if (!next.enabled)")
        changed_branch = body.index("else if (connection_changed)", disabled)
        retry_branch = body.index("else {", changed_branch)
        self.assertIn(
            "apply_err = cellular_4g_deinit();",
            body[disabled:changed_branch],
        )
        restart = body[changed_branch:retry_branch]
        self.assertIn("apply_err = cellular_4g_deinit();", restart)
        self.assertIn("if (apply_err == ESP_OK)", restart)
        self.assertIn("apply_err = cellular_4g_init();", restart)
        self.assertIn(
            "apply_err = cellular_4g_init();",
            body[retry_branch:],
        )

        failure = body.index("if (apply_err != ESP_OK)")
        success = body.index("JSON_Value *ok", failure)
        self.assertIn("配置已保存", body[failure:success])
        self.assertNotIn('"applied"', body[failure:success])

    def test_teardown先转移netif所有权再销毁(self) -> None:
        body = function_body(self.cellular, "teardown_modem")
        local = body.index("esp_netif_t *ppp_netif")
        lock = body.index("netif_lock()", local)
        transfer = body.index("ppp_netif = s.ppp_netif;", lock)
        clear = body.index("s.ppp_netif = NULL;", transfer)
        unpublish = body.index("net_route_mgr_set_ppp_netif(NULL);", clear)
        unlock = body.index("netif_unlock();", unpublish)
        destroy = body.index("esp_netif_destroy(ppp_netif)", unlock)
        self.assertLess(local, lock)
        self.assertLess(lock, transfer)
        self.assertLess(transfer, clear)
        self.assertLess(clear, unpublish)
        self.assertLess(unpublish, unlock)
        self.assertLess(unlock, destroy)

    def test_IP事件只处理当前活动netif并在锁内发布(self) -> None:
        body = function_body(self.cellular, "on_ip_event")
        event = body.index("ip_event_got_ip_t *ev")
        lock = body.index("netif_lock()", event)
        validate = body.index("ev->esp_netif != s.ppp_netif", lock)
        publish = body.index("net_route_mgr_set_ppp_netif(ev->esp_netif)", validate)
        unlock = body.rindex("netif_unlock();")
        self.assertLess(event, lock)
        self.assertLess(lock, validate)
        self.assertLess(validate, publish)
        self.assertLess(publish, unlock)

        rpc = function_body(self.rpc, "cr_cellular_set")
        self.assertNotIn("net_route_mgr_set_netifs(", rpc)

    def test_handler模块生命周期永久注册且生产路径不存在instance注销(self) -> None:
        self.assertIn(
            "esp_event_handler_instance_t got_ip_handler",
            self.cellular,
        )
        self.assertIn(
            "esp_event_handler_instance_t lost_ip_handler",
            self.cellular,
        )
        self.assertNotIn("ip_handlers_registered", self.cellular)
        self.assertNotIn("handler_cleanup_err", self.cellular)
        self.assertNotIn(
            "esp_event_handler_instance_unregister(",
            self.cellular,
        )
        self.assertNotIn("unregister_ip_handler", self.cellular)

        register = function_body(self.cellular, "register_ip_handlers")
        self.assertEqual(
            register.count("esp_event_handler_instance_register("),
            2,
        )

    def test_已有handler不重复注册且只补齐缺失项(self) -> None:
        body = function_body(self.cellular, "register_ip_handlers")
        got_guard = body.index("if (s.got_ip_handler == NULL)")
        got_register = body.index(
            "esp_event_handler_instance_register(",
            got_guard,
        )
        lost_guard = body.index(
            "if (s.lost_ip_handler == NULL)",
            got_register,
        )
        lost_register = body.index(
            "esp_event_handler_instance_register(",
            lost_guard,
        )
        self.assertLess(got_guard, got_register)
        self.assertLess(got_register, lost_guard)
        self.assertLess(lost_guard, lost_register)
        self.assertIn(
            "&s.got_ip_handler",
            body[got_register:lost_guard],
        )
        self.assertIn(
            "&s.lost_ip_handler",
            body[lost_register:],
        )

    def test_第二项注册失败保留第一项并允许后续补齐(self) -> None:
        body = function_body(self.cellular, "register_ip_handlers")
        got_register = body.index("esp_event_handler_instance_register(")
        got_failure = body.index("if (err != ESP_OK)", got_register)
        got_return = body.index("return err;", got_failure)
        lost_guard = body.index("if (s.lost_ip_handler == NULL)", got_return)
        lost_register = body.index(
            "esp_event_handler_instance_register(",
            lost_guard,
        )
        lost_failure = body.index("if (err != ESP_OK)", lost_register)
        lost_return = body.index("return err;", lost_failure)
        self.assertLess(got_register, got_failure)
        self.assertLess(got_failure, got_return)
        self.assertLess(got_return, lost_guard)
        self.assertLess(lost_register, lost_failure)
        self.assertLess(lost_failure, lost_return)
        self.assertNotIn(
            "s.got_ip_handler = NULL",
            body[lost_register:lost_return],
        )
        self.assertNotIn("rollback", body)

    def test_deinit只等待任务退出且不触碰永久handler(self) -> None:
        self.assertNotIn("deinit_in_progress", self.cellular)
        deinit = function_body(self.cellular, "cellular_4g_deinit")
        stopped = deinit.index("if (!s.running && s.sup_task == NULL)")
        stop_signal = deinit.index(
            "xEventGroupSetBits(s.events, CELL_STOP_BIT)",
            stopped,
        )
        wait = deinit.index("xEventGroupWaitBits(", stop_signal)
        timeout = deinit.index("result = ESP_ERR_TIMEOUT;", wait)
        success = deinit.index("return result;", timeout)
        self.assertLess(stopped, stop_signal)
        self.assertLess(stop_signal, wait)
        self.assertLess(wait, timeout)
        self.assertLess(timeout, success)
        self.assertNotIn("register_ip_handler", deinit)
        self.assertNotIn("got_ip_handler", deinit)
        self.assertNotIn("lost_ip_handler", deinit)

    def test_route_mgr在销毁前等待全部旧reader退出(self) -> None:
        self.assertIn(
            "StaticSemaphore_t s_route_mutex_storage",
            self.route,
        )
        ensure = function_body(self.route, "ensure_route_mutex")
        self.assertIn("xSemaphoreCreateMutexStatic(", ensure)
        self.assertIn("portENTER_CRITICAL(", ensure)
        self.assertIn("portEXIT_CRITICAL(", ensure)

        for name, assignment in (
            ("net_route_mgr_set_netifs", "s.ppp = ppp;"),
            ("net_route_mgr_set_eth_netif", "s.eth = eth;"),
            ("net_route_mgr_set_eth_link_up", "s.eth_link_up = up;"),
            ("net_route_mgr_set_ppp_netif", "s.ppp = ppp;"),
            ("net_route_mgr_set_sta_netif", "s.sta = sta;"),
            ("net_route_mgr_set_priority", "s.primary = primary;"),
        ):
            body = function_body(self.route, name)
            lock = body.index("route_lock();")
            write = body.index(assignment, lock)
            reevaluate = body.index("reevaluate_locked();", write)
            unlock = body.index("route_unlock();", reevaluate)
            self.assertLess(lock, write)
            self.assertLess(write, reevaluate)
            self.assertLess(reevaluate, unlock)
            self.assertNotIn("net_route_mgr_reevaluate();", body)

        for name in ("net_route_mgr_reevaluate", "net_route_mgr_has_uplink"):
            body = function_body(self.route, name)
            self.assertLess(body.index("route_lock();"), body.index("route_unlock();"))


if __name__ == "__main__":
    unittest.main()
