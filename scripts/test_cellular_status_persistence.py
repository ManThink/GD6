"""4G 模块探测状态在重试期间保持稳定的回归测试。"""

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


class CellularStatusPersistenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = (ROOT / "src/cellular_4g.c").read_text(encoding="utf-8")

    def test_缺少SIM触发重试时保留已确认的模块状态(self) -> None:
        bringup = function_body(self.source, "bringup_modem")
        teardown = function_body(self.source, "teardown_modem")
        supervisor = function_body(self.source, "supervisor_task")

        sync_failure_start = bringup.index("if (sync_err != ESP_OK)")
        modem_present_start = bringup.index("s.status.modem_present = true", sync_failure_start)
        sync_failure_branch = bringup[sync_failure_start:modem_present_start]
        self.assertIn("s.status.modem_present = false", sync_failure_branch)

        pin_failure_start = bringup.index("if (pin_err != ESP_OK)")
        pin_required_start = bringup.index("if (!pin_ok)", pin_failure_start)
        pin_failure_branch = bringup[pin_failure_start:pin_required_start]
        self.assertIn("s.status.sim_state = CELL_SIM_ABSENT", pin_failure_branch)
        self.assertLess(modem_present_start, pin_failure_start)

        self.assertRegex(
            self.source,
            r"static\s+void\s+teardown_modem\s*\(\s*bool\s+clear_detection_status\s*\)",
        )
        self.assertRegex(
            teardown,
            r"if\s*\(\s*clear_detection_status\s*\)\s*\{[^}]*"
            r"s\.status\.modem_present\s*=\s*false\s*;",
        )
        failure_start = supervisor.index("if (err != ESP_OK)")
        failure_end = supervisor.index("continue;", failure_start)
        failure_branch = supervisor[failure_start:failure_end]
        self.assertIn("teardown_modem(false);", failure_branch)

        teardown_arguments = re.findall(r"teardown_modem\s*\(\s*(true|false)\s*\)", supervisor)
        self.assertEqual(teardown_arguments, ["false", "false", "true"])
        self.assertRegex(supervisor, r"out:\s*teardown_modem\s*\(\s*true\s*\)\s*;")


if __name__ == "__main__":
    unittest.main()
