"""控制台保存 WiFi STA 必须立刻拉起连接，不能等到重启。

根因：PUT /api/wifi 总会调用 wifi_ap_config_save()，后者无条件
esp_wifi_stop()/start()，且 ap_reapply_task 不恢复 STA；与 sta_reapply
竞态后连接丢失，只有 wifi_ap_init 在开机时才会按文件重连。
"""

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


class WifiStaImmediateApplyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.wifi = (ROOT / "src/wifi_ap.c").read_text(encoding="utf-8")
        cls.rpc = (ROOT / "src/config_rpc.c").read_text(encoding="utf-8")

    def test_RPC保存STA后仍会异步应用(self) -> None:
        setter = function_body(self.rpc, "cr_wifi_set")
        self.assertIn("wifi_sta_config_save", setter)
        self.assertLess(
            setter.index("wifi_ap_config_save"),
            setter.index("wifi_sta_config_save"),
        )

    def test_AP参数未变时不重启射频(self) -> None:
        save = function_body(self.wifi, "wifi_ap_config_save")
        self.assertIn("load_ap_settings_from_file", save)
        self.assertLess(
            save.index("load_ap_settings_from_file"),
            save.index("xTaskCreatePinnedToCore"),
        )
        self.assertIn("AP config unchanged, skip radio reapply", save)
        spawn = save.index("xTaskCreatePinnedToCore")
        self.assertIn("return ESP_OK", save[save.index("load_ap_settings_from_file") : spawn])

    def test_AP重配必须在start前装入STA并在start后连接(self) -> None:
        reapply = function_body(self.wifi, "ap_reapply_task")
        self.assertIn("sta_prepare_from_storage", reapply)
        self.assertIn("sta_connect_if_enabled", reapply)
        self.assertLess(
            reapply.index("sta_prepare_from_storage"),
            reapply.index("esp_wifi_start"),
        )
        self.assertGreater(
            reapply.index("sta_connect_if_enabled"),
            reapply.index("esp_wifi_start"),
        )

    def test_STA_START在已启用时发起连接(self) -> None:
        callback = function_body(self.wifi, "wifi_event_cb")
        start_case = callback.index("WIFI_EVENT_STA_START")
        next_case = callback.index("WIFI_EVENT_STA_CONNECTED")
        block = callback[start_case:next_case]
        self.assertIn("esp_wifi_connect", block)
        self.assertIn("s_sta_enabled", block)
        self.assertIn("s_wifi_enabled", block)

    def test_STA重配在射频应开启时先start再connect(self) -> None:
        body = function_body(self.wifi, "sta_reapply_task")
        self.assertIn("s_wifi_enabled", body)
        self.assertIn("esp_wifi_start", body)
        self.assertIn("esp_wifi_connect", body)
        self.assertLess(body.index("esp_wifi_start"), body.index("esp_wifi_connect"))

    def test_AP与STA重配串行互斥(self) -> None:
        ap = function_body(self.wifi, "ap_reapply_task")
        sta = function_body(self.wifi, "sta_reapply_task")
        self.assertIn("apply_lock()", ap)
        self.assertIn("apply_unlock()", ap)
        self.assertIn("apply_lock()", sta)
        self.assertIn("apply_unlock()", sta)
        self.assertLess(ap.index("apply_lock()"), ap.index("esp_wifi_stop"))
        self.assertLess(sta.index("apply_lock()"), sta.index("esp_wifi_disconnect"))

    def test_初始化在start前装入STA凭据(self) -> None:
        init = function_body(self.wifi, "wifi_ap_init")
        self.assertIn("sta_prepare_from_storage", init)
        self.assertLess(
            init.index("sta_prepare_from_storage"),
            init.index("esp_wifi_start"),
        )

    def test_只启用STA时重配必须回读已存SSID和密码(self) -> None:
        """控制台只开 STA、不改 ssid/密码时，请求里密码为空甚至 ssid 也可能为空。
        重配必须以落盘后的 wifi_ap.json 为准，否则会当成未启用或用空密码去连。"""
        save = function_body(self.wifi, "wifi_sta_config_save")
        serialize = save.index("json_serialize_to_file")
        spawn = save.index("xTaskCreatePinnedToCore")
        after_write = save[serialize:spawn]
        self.assertIn("wifi_sta_config_load", after_write)
        self.assertLess(save.index("wifi_sta_config_load", serialize), spawn)
        self.assertIn("args->ssid", after_write)
        self.assertIn("args->password", after_write)

        reapply = function_body(self.wifi, "sta_reapply_task")
        self.assertIn("wifi_sta_config_load", reapply)
        self.assertLess(
            reapply.index("wifi_sta_config_load"),
            reapply.index("esp_wifi_set_config"),
        )

    def test_省略STA启用时必须回读已存开关(self) -> None:
        """ADR-0001：sta 在但 enabled 省略时不得默认 false，须先 load 再 save。
        显式 enabled 仍须读请求值，不能无条件回读覆盖。"""
        setter = function_body(self.rpc, "cr_wifi_set")
        sta_obj = setter.index('json_object_get_object(j, "sta")')
        save = setter.index("wifi_sta_config_save", sta_obj)
        sta_block = setter[sta_obj:save]
        self.assertIn('json_has(sta_in, "enabled")', sta_block)
        self.assertIn("wifi_sta_config_load", sta_block)
        self.assertIn('json_object_get_boolean(sta_in, "enabled")', sta_block)

    def test_STA断开前必须关掉自动重连(self) -> None:
        body = function_body(self.wifi, "sta_reapply_task")
        disconnect = body.index("esp_wifi_disconnect")
        self.assertRegex(body[:disconnect], r"s_sta_enabled\s*=\s*false")
        self.assertGreater(body.index("esp_wifi_set_config"), disconnect)
        self.assertIn("s_sta_enabled", body[body.index("esp_wifi_set_config"):])


if __name__ == "__main__":
    unittest.main()
