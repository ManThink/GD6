"""4G 拨号前等待 EPS 附着、失败不打断搜网的源码契约测试。"""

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
                return source[start : index + 1]
    raise AssertionError(f"函数 {name} 的花括号不完整")


class CellularEpsRegistrationTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = (ROOT / "src/cellular_4g.c").read_text(encoding="utf-8")

    def test_拨号前等待CEREG且超时不小于90秒(self) -> None:
        self.assertRegex(self.source, r"#define\s+CELL_EPS_WAIT_MS\s+90000")
        bringup = function_body(self.source, "bringup_modem")
        wait = bringup.index("wait_for_eps_registration()")
        cmux = bringup.index("ESP_MODEM_MODE_CMUX")
        self.assertLess(wait, cmux)
        self.assertIn("if (wait_err != ESP_OK)", bringup)
        self.assertLess(
            bringup.index("return wait_err;"),
            cmux,
        )

    def test_等待循环查询CEREG优先于CREG(self) -> None:
        query = function_body(self.source, "query_eps_reg")
        cereg = query.index('cell_at_log("AT+CEREG?"')
        creg = query.index('cell_at_log("AT+CREG?"')
        self.assertLess(cereg, creg)
        wait = function_body(self.source, "wait_for_eps_registration")
        self.assertIn("poll_network_status()", wait)
        self.assertIn("CELL_STOP_BIT", wait)
        self.assertIn("reg_state_log(reg)", wait)
        self.assertNotIn("reg=%d", wait)

    def test_同步成功后打开射频(self) -> None:
        bringup = function_body(self.source, "bringup_modem")
        sync_ok = bringup.index("s.status.modem_present = true")
        radio = bringup.index("esp_modem_set_radio_state(s.dce, 1)")
        wait = bringup.index("wait_for_eps_registration()")
        self.assertLess(sync_ok, radio)
        self.assertLess(radio, wait)

    def test_搜网超时跳过硬件复位(self) -> None:
        bringup = function_body(self.source, "bringup_modem")
        self.assertIn("if (s.hw_reset_pending)", bringup)
        self.assertIn("reset_modem()", bringup)
        self.assertIn("skip HW RESET", bringup)

        wait = function_body(self.source, "wait_for_eps_registration")
        timeout = wait.index("ESP_ERR_TIMEOUT")
        self.assertIn("s.hw_reset_pending = false", wait[timeout - 200 : timeout])

        sync_fail = bringup[
            bringup.index("if (sync_err != ESP_OK)") : bringup.index(
                "s.status.modem_present = true"
            )
        ]
        self.assertIn("s.hw_reset_pending = true", sync_fail)

        supervisor = function_body(self.source, "supervisor_task")
        lost = supervisor.index("CELL_LOST_IP_BIT")
        self.assertIn("s.hw_reset_pending = true", supervisor[lost : lost + 400])

        init = function_body(self.source, "cellular_4g_init")
        pending = init.index("s.hw_reset_pending = true")
        create = init.index("xTaskCreatePinnedToCore(")
        self.assertLess(pending, create)

    def test_搜网阶段不查询运营商避免COPS长超时(self) -> None:
        bringup = function_body(self.source, "bringup_modem")
        first = bringup.index("collect_modem_info(false)")
        wait = bringup.index("wait_for_eps_registration()")
        second = bringup.index("collect_modem_info(true)")
        self.assertLess(first, wait)
        self.assertLess(wait, second)

        collect = function_body(self.source, "collect_modem_info")
        self.assertIn("if (query_operator)", collect)
        self.assertIn("esp_modem_get_operator_name", collect)


if __name__ == "__main__":
    unittest.main()
