"""远程配置 worker 生命周期与应用错误传播的源码合约测试。"""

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


class RemoteConfigWorkerLifecycleTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.remote = (ROOT / "src/remote_config.c").read_text(encoding="utf-8")
        cls.web = (ROOT / "src/web_server.c").read_text(encoding="utf-8")

    def test_worker发布完成后稳定挂起而不是自删除(self) -> None:
        body = function_body(self.remote, "worker_task")
        done = body.index("xSemaphoreGive(s.worker_done)")
        suspend = body.index("vTaskSuspend(NULL)", done)
        self.assertLess(done, suspend)
        self.assertNotIn("s.worker_task = NULL", body)
        self.assertNotIn("vTaskDelete(NULL)", body)

    def test_stop确认挂起后同步删除旧worker(self) -> None:
        body = function_body(self.remote, "remote_config_stop")
        wait = body.index("xSemaphoreTake(s.worker_done")
        state = body.index("eTaskGetState(worker_task)", wait)
        delete = body.index("vTaskDelete(worker_task)", state)
        clear = body.index("s.worker_task = NULL", delete)
        self.assertLess(wait, state)
        self.assertLess(state, delete)
        self.assertLess(delete, clear)
        self.assertIn("return result;", body)
        self.assertIn("ESP_ERR_TIMEOUT", body)

    def test_stop失败时apply不得创建下一代worker(self) -> None:
        body = function_body(self.remote, "remote_config_apply_config")
        stop = body.index("remote_config_stop()")
        guard = body.index("if (stop_err != ESP_OK)", stop)
        start = body.index("remote_config_start()", guard)
        self.assertLess(stop, guard)
        self.assertLess(guard, start)
        self.assertIn("return stop_err;", body[guard:start])

    def test_worker创建失败按内存不足返回并记录内部堆(self) -> None:
        body = function_body(self.remote, "remote_config_start")
        failure = body.index("if (worker_ok != pdPASS)")
        failure_body = body[failure:]
        self.assertIn("heap_caps_get_free_size(", failure_body)
        self.assertIn("heap_caps_get_largest_free_block(", failure_body)
        self.assertIn("return ESP_ERR_NO_MEM;", failure_body)

    def test_web入口传播远程配置应用失败(self) -> None:
        for name, success_marker in (
            ("api_remote_config_put", '"{\\"applied\\":true}"'),
            ("api_remote_config_cert_post", '"{\\"uploaded\\":true}"'),
            ("api_remote_config_cert_delete", '"{\\"deleted\\":true}"'),
        ):
            body = function_body(self.web, name)
            apply = body.index("remote_config_apply_config()")
            failure = body.index("if (apply_err != ESP_OK)", apply)
            success = body.index(success_marker, failure)
            self.assertLess(apply, failure)
            self.assertLess(failure, success)
            self.assertIn("httpd_resp_send_500(req)", body[failure:success])
            self.assertIn("return ESP_FAIL;", body[failure:success])


if __name__ == "__main__":
    unittest.main()
