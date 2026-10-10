"""Packet forwarder pthread 资源与失败清理的源码契约测试。"""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE_PATH = ROOT / "components/packet_forwarder/src/lora_pkt_fwd.c"
WRAPPER_PATH = ROOT / "components/packet_forwarder/src/pkt_fwd.c"
C_NON_CODE = re.compile(
    r'//[^\r\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
    re.DOTALL,
)
EXIT_MACRO = re.compile(
    r"#define\s+exit\s*\(\s*code\s*\)\s*do\s*\{.*?\}\s*while\s*\(\s*0\s*\)",
    re.S,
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
        cls.wrapper = WRAPPER_PATH.read_text(encoding="utf-8")
        cls.main = function_body(cls.source, "lora_pkt_fwd_main")
        cls.exit_macro = cls._exit_macro(cls.source)

    @staticmethod
    def _exit_macro(source: str) -> str:
        match = EXIT_MACRO.search(code_without_literals_and_comments(source))
        if not match:
            raise AssertionError("找不到 exit() 重定向宏")
        return match.group(0)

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

    def test_pkt_fwd主函数跑在xTaskCreate的wrapper上而不是pthread(self) -> None:
        start = function_body(self.wrapper, "pkt_fwd_start")
        self.assertIn("xTaskCreatePinnedToCore(pkt_fwd_task", start)
        self.assertNotIn("pthread_create(", start)
        task = function_body(self.wrapper, "pkt_fwd_task")
        self.assertIn("lora_pkt_fwd_main()", task)
        self.assertIn("vTaskDelete(NULL)", task)
        self.assertIn("xSemaphoreGive(s_exit_sem)", task)
        self.assertLess(
            task.index("s_task = xTaskGetCurrentTaskHandle()"),
            task.index("lora_pkt_fwd_main()"),
        )

    def test_exit宏不得对非pthread的wrapper直接pthread_exit(self) -> None:
        """lora_pkt_fwd_main 的 getaddrinfo/JSON/socket 失败都走 exit()。
        ESP-IDF pthread_exit() 在 xTaskCreate 任务上会 assert：
        Failed to find pthread for current task!
        """
        self.assertIn("pkt_fwd_exit_current_task()", self.exit_macro)
        self.assertNotIn("pthread_exit(", self.exit_macro)
        self.assertIn("exit_sig = true", self.exit_macro)
        self.assertIn("pkt_fwd_force_unlock_all()", self.exit_macro)

    def test_wrapper中止必须通知等待者并删除自身而不是pthread_exit(self) -> None:
        self.assertIn('#include "pkt_fwd_exit.h"', self.wrapper)
        body = function_body(self.wrapper, "pkt_fwd_exit_current_task")
        compare = body.index("pkt_fwd_task_is_wrapper(")
        handle = body.index("xTaskGetCurrentTaskHandle()")
        wrapper_cmp = body.index("s_task")
        pthread_exit = body.index("pthread_exit(")
        vdelete = body.index("vTaskDelete(NULL)")
        give = body.index("xSemaphoreGive(s_exit_sem)")
        clear = body.index("s_task = NULL")
        cleanup = body.index("pkt_fwd_wrapper_abort_cleanup()")
        self.assertIn("s_task == NULL", body)
        self.assertLess(compare, vdelete)
        self.assertLess(handle, vdelete)
        self.assertLess(wrapper_cmp, vdelete)
        self.assertLess(cleanup, vdelete)
        self.assertLess(clear, vdelete)
        self.assertLess(give, vdelete)
        self.assertLess(vdelete, pthread_exit)
        self.assertNotIn("pthread_exit(", body[:vdelete])

        hw = function_body(self.source, "pkt_fwd_wrapper_abort_cleanup")
        self.assertIn("lgw_gps_disable", hw)
        self.assertIn("lgw_stop()", hw)
        self.assertIn("sock_up", hw)
        self.assertIn("sock_down", hw)

    def test_getaddrinfo失败应在exit_sig前重试而不是立刻abort(self) -> None:
        body = function_body(self.source, "resolve_server")
        self.assertIn("getaddrinfo(", body)
        self.assertIn("wait_ms(", body)
        self.assertIn("exit_sig", body)
        self.assertIn("quit_sig", body)
        fail_log = body.index("getaddrinfo on address")
        stop_return = body.index("return -1", fail_log)
        retry_wait = body.index("wait_ms(", fail_log)
        self.assertLess(fail_log, stop_return)
        self.assertLess(stop_return, retry_wait)
        self.assertIn(
            'resolve_server(serv_addr, serv_port_up, &hints, &result, "up")',
            self.main,
        )
        self.assertIn(
            'resolve_server(serv_addr, serv_port_down, &hints, &result, "down")',
            self.main,
        )


if __name__ == "__main__":
    unittest.main()
