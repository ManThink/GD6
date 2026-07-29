import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
C_NON_CODE = re.compile(
    r'//[^\r\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
    re.DOTALL,
)


def code_without_literals_and_comments(source: str) -> str:
    return C_NON_CODE.sub(
        lambda match: "".join(char if char in "\r\n" else " " for char in match.group()),
        source,
    )


def normalized_code(source: str) -> str:
    return re.sub(r"\s+", " ", code_without_literals_and_comments(source)).strip()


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
    raise AssertionError(f"函数 {name} 花括号不完整")


class EthernetPowerPersistenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rpc = (ROOT / "src/config_rpc.c").read_text(encoding="utf-8")
        cls.web = (ROOT / "src/web_server.c").read_text(encoding="utf-8")
        cls.driver = (ROOT / "src/ethernet_w5500.c").read_text(encoding="utf-8")
        cls.main = (ROOT / "src/main.c").read_text(encoding="utf-8")

    def test_出厂配置默认启用网口供电(self):
        config = json.loads((ROOT / "data/eth_config.json").read_text(encoding="utf-8"))
        self.assertIs(config["ethernet"]["power_on"], True)
        factory = (ROOT / "src/factory_reset.c").read_text(encoding="utf-8")
        self.assertIn("eth_config_start", factory)
        self.assertIn('"/spiffs/eth_config.json"', factory)

    def test_GET返回持久化值且非法旧值回退为上电(self):
        body = function_body(self.rpc, "cr_eth_get")
        self.assertIn("parse_eth_config_with_backup()", body)
        self.assertIn('json_object_get_value(eth, "power_on")', body)
        self.assertIn("JSONBoolean", body)
        self.assertNotIn("ethernet_w5500_power_is_on()", body)

    def test_PUT严格校验并在硬件操作前原子替换文件(self):
        body = function_body(self.rpc, "cr_eth_set")
        writer = function_body(self.rpc, "json_serialize_to_file_checked")
        self.assertIn('json_object_get_value(j, "power_on")', body)
        self.assertIn("JSONBoolean", body)
        self.assertIn('respond_err(resp, status, 400, "power_on must be boolean")', body)
        self.assertIn('json_object_set_boolean(eth, "power_on", power_on)', body)
        self.assertNotIn('fopen(filename, "wb")', writer)
        self.assertIn('fopen(tmp_path, "wb")', writer)
        self.assertIn("if (!fp)", writer)
        self.assertIn("fwrite(serialized, 1, length, fp) != length", writer)
        self.assertIn("fflush(fp) != 0", writer)
        self.assertIn("fsync(fileno(fp)) != 0", writer)
        self.assertIn("fclose(fp) != 0", writer)
        safe_write = 'json_serialize_to_file_checked(out, "/spiffs/eth_config.json")'
        self.assertIn(safe_write, body)
        self.assertNotIn('json_serialize_to_file(out, "/spiffs/eth_config.json")', body)
        failure_guard = body.index("if (wst != JSONSuccess)")
        self.assertIn("ethernet_w5500_power_set", body)
        self.assertLess(body.index(safe_write), failure_guard)
        self.assertLess(failure_guard, body.index("ethernet_w5500_power_set"))

    def test_原子替换使用同目录tmp_bak并按顺序恢复旧文件(self):
        writer = function_body(self.rpc, "json_serialize_to_file_checked")
        self.assertIn('"%s.tmp"', writer)
        self.assertIn('"%s.bak"', writer)
        write = writer.index("fwrite(")
        flush = writer.index("fflush(")
        sync = writer.index("fsync(")
        close = writer.index("fclose(")
        backup = writer.index("rename(filename, backup_path)")
        replace = writer.index("rename(tmp_path, filename)")
        restore = writer.index("rename(backup_path, filename)", replace)
        self.assertLess(write, flush)
        self.assertLess(flush, sync)
        self.assertLess(sync, close)
        self.assertLess(close, backup)
        self.assertLess(backup, replace)
        self.assertLess(replace, restore)
        self.assertGreaterEqual(writer.count("unlink(tmp_path)"), 2)
        self.assertGreaterEqual(writer.count("unlink(backup_path)"), 1)
        self.assertIn("else if (errno != ENOENT)", writer)

    def test_写前仅在target存在时清理bak且缺失时优先恢复(self):
        writer = function_body(self.rpc, "json_serialize_to_file_checked")
        self.assertIn("bool target_exists", writer)
        self.assertIn("stat(filename, &st)", writer)
        self.assertIn("stat(backup_path, &st)", writer)
        self.assertIn("rename(backup_path, filename)", writer)
        self.assertIn('fopen(tmp_path, "wb")', writer)

        target_probe = writer.index("stat(filename, &st)")
        restore = writer.index("rename(backup_path, filename)")
        open_tmp = writer.index('fopen(tmp_path, "wb")')
        self.assertNotIn("unlink(backup_path)", writer[:target_probe])
        self.assertLess(target_probe, restore)
        self.assertLess(restore, open_tmp)

        preflight = normalized_code(writer[:open_tmp])
        self.assertRegex(
            preflight,
            r"if \(target_exists\) \{ if \(unlink\(backup_path\) != 0 && errno != ENOENT\) \{.*?"
            r"return JSONFailure; \} \} else \{ if \(stat\(backup_path, &st\) == 0\) \{ "
            r"if \(rename\(backup_path, filename\) != 0\) \{.*?return JSONFailure; \} \}",
        )

    def test_写前bak恢复失败会保留bak并在打开tmp前返回(self):
        writer = function_body(self.rpc, "json_serialize_to_file_checked")
        self.assertIn("if (rename(backup_path, filename) != 0)", writer)
        restore_failure = writer[
            writer.index("if (rename(backup_path, filename) != 0)"):
            writer.index('fopen(tmp_path, "wb")')
        ]
        self.assertIn("return JSONFailure", restore_failure)
        self.assertNotIn("unlink(backup_path)", restore_failure)

    def test_正式配置读取失败时启动_GET_SET均回退bak(self):
        self.assertIn("parse_eth_config_with_backup", self.rpc)
        self.assertIn("parse_eth_config_with_backup", self.driver)
        rpc_reader = function_body(self.rpc, "parse_eth_config_with_backup")
        driver_reader = function_body(self.driver, "parse_eth_config_with_backup")
        for reader in (rpc_reader, driver_reader):
            self.assertIn('json_parse_file("/spiffs/eth_config.json")', reader)
            self.assertIn('json_parse_file("/spiffs/eth_config.json.bak")', reader)
            self.assertLess(
                reader.index('json_parse_file("/spiffs/eth_config.json")'),
                reader.index('json_parse_file("/spiffs/eth_config.json.bak")'),
            )
        for source, name in (
            (self.driver, "ethernet_w5500_start_from_config"),
            (self.rpc, "cr_eth_get"),
            (self.rpc, "cr_eth_set"),
        ):
            self.assertIn("parse_eth_config_with_backup()", function_body(source, name))

    def test_静态IPv4字符串在释放JSON前完成解析(self):
        body = function_body(self.driver, "ethernet_w5500_init")
        static_block = body[body.index("if (!s_use_dhcp)"):]
        release = static_block.index("json_value_free(ec)")
        for expression in (
            "ipaddr_addr(sip)",
            "ipaddr_addr(sn)",
            "ipaddr_addr(sgw)",
            "ipaddr_addr(sdns1)",
            "ipaddr_addr(sdns2)",
        ):
            self.assertLess(
                static_block.index(expression),
                release,
                f"{expression} 使用了已经随 JSON 释放的字符串",
            )

    def test_启动配置严格解析并通过幂等供电入口收敛(self):
        body = function_body(self.driver, "ethernet_w5500_start_from_config")
        self.assertIn("esp_err_t lock_err = ethernet_w5500_operation_begin();", body)
        self.assertIn("if (lock_err != ESP_OK) return lock_err;", body)
        self.assertIn("parse_eth_config_with_backup()", body)
        self.assertLess(body.index("ethernet_w5500_operation_begin()"), body.index("parse_eth_config_with_backup"))
        code = normalized_code(body)
        self.assertIn("bool configured_on = true;", code)
        self.assertRegex(
            code,
            r"if \(v && json_value_get_type\(v\) == JSONBoolean\) \{ "
            r"configured_on = json_object_get_boolean\(eth,\s*\) != 0; \}",
        )
        self.assertIn("esp_err_t err = ethernet_w5500_power_set(configured_on);", body)
        self.assertIn("ethernet_w5500_operation_end();", body)
        self.assertLess(body.index("json_value_free(root)"), body.index("ethernet_w5500_power_set"))
        self.assertLess(body.index("ethernet_w5500_power_set"), body.index("ethernet_w5500_operation_end"))
        self.assertNotIn("ethernet_w5500_init()", body)
        self.assertNotIn("eth_power_drive(false)", body)
        self.assertNotIn("s_power_on = false", body)

    def test_供电入口先建立并持有mutex(self):
        ensure = function_body(self.driver, "ensure_power_mutex")
        power = normalized_code(function_body(self.driver, "ethernet_w5500_power_set"))
        self.assertIn("s_power_mutex = xSemaphoreCreateMutex()", ensure)
        self.assertIn("return ESP_ERR_NO_MEM", ensure)
        self.assertRegex(
            power,
            r"esp_err_t ensure_err = ensure_power_mutex\(\); "
            r"if \(ensure_err != ESP_OK\) return ensure_err; "
            r"SemaphoreHandle_t lock = s_power_mutex; "
            r"xSemaphoreTake\(lock, portMAX_DELAY\);",
        )
        self.assertIn("xSemaphoreGive(lock);", power)

    def test_高层operation_mutex独立且获取失败可见(self):
        self.assertIn("ensure_operation_mutex", self.driver)
        self.assertIn("ethernet_w5500_operation_begin", self.driver)
        self.assertIn("ethernet_w5500_operation_end", self.driver)
        ensure = function_body(self.driver, "ensure_operation_mutex")
        begin = function_body(self.driver, "ethernet_w5500_operation_begin")
        end = function_body(self.driver, "ethernet_w5500_operation_end")
        self.assertIn("s_operation_mutex = xSemaphoreCreateMutex()", ensure)
        self.assertIn("return ESP_ERR_NO_MEM", ensure)
        self.assertIn("ensure_operation_mutex()", begin)
        self.assertIn("xSemaphoreTake(lock, portMAX_DELAY) != pdTRUE", begin)
        self.assertIn("return ESP_FAIL", begin)
        self.assertIn("xSemaphoreGive(s_operation_mutex)", end)
        self.assertIn("s_operation_mutex", self.driver)
        self.assertIn("s_power_mutex", self.driver)

    def test_Ethernet_GET_SET在统一operation锁内执行(self):
        get_body = function_body(self.rpc, "config_rpc_get")
        set_body = function_body(self.rpc, "config_rpc_set")
        for body, callee in ((get_body, "cr_eth_get"), (set_body, "cr_eth_set")):
            self.assertIn("ethernet_w5500_operation_begin()", body)
            self.assertIn("ethernet_w5500_operation_end()", body)
            begin = body.index("ethernet_w5500_operation_begin()")
            call = body.index(callee)
            end = body.index("ethernet_w5500_operation_end()")
            self.assertLess(begin, call)
            self.assertLess(call, end)
            self.assertIn("lock_err != ESP_OK", body)
            self.assertIn('respond_err(resp, status, 500, "ethernet operation lock failed")', body)

    def test_锁顺序为operation到power且底层不递归获取operation锁(self):
        header = (ROOT / "src/ethernet_w5500.h").read_text(encoding="utf-8")
        self.assertIn("operation -> power", header)
        power = function_body(self.driver, "ethernet_w5500_power_set")
        cycle = function_body(self.driver, "ethernet_w5500_power_cycle")
        self.assertNotIn("ethernet_w5500_operation_begin", power)
        self.assertNotIn("ethernet_w5500_operation_begin", cycle)

    def test_供电true和false重复调用均安全收敛(self):
        power = normalized_code(function_body(self.driver, "ethernet_w5500_power_set"))
        self.assertRegex(
            power,
            r"if \(on\) \{ if \(s_power_on && s_eth_handle != NULL\) \{ \} "
            r"else \{ err = ethernet_w5500_init\(\); \} \} else \{ "
            r"if \(s_power_on \|\| s_eth_handle != NULL\) \{ "
            r"ethernet_w5500_deinit\(\); \} eth_power_drive\(false\); "
            r"s_power_on = false; \}",
        )

    def test_main仅在启动成功且实际上电时等待IP(self):
        main = normalized_code(function_body(self.main, "app_main"))
        self.assertRegex(
            main,
            r"esp_err_t eth_start = ethernet_w5500_start_from_config\(\); "
            r"if \(eth_start != ESP_OK\) \{.*?\} "
            r"else if \(ethernet_w5500_power_is_on\(\)\) \{ "
            r"ethernet_w5500_wait_for_ip\(10000\); \} else \{.*?\}",
        )

    def test_on_off持久化而cycle不持久化(self):
        body = function_body(self.web, "api_ethernet_power_post")
        self.assertIn('config_rpc_set("ethernet", "{\\"power_on\\":true}"', body)
        self.assertIn('config_rpc_set("ethernet", "{\\"power_on\\":false}"', body)
        cycle = body[body.index('strcmp(action, "cycle")'):]
        self.assertIn("ethernet_w5500_power_cycle()", cycle)
        self.assertNotIn("config_rpc_set", cycle.split("} else", 1)[0])

    def test_cycle的operation锁覆盖route清除完整cycle和route恢复(self):
        body = function_body(self.web, "api_ethernet_power_post")
        cycle = body[body.index('strcmp(action, "cycle")'):]
        self.assertIn("ethernet_w5500_operation_begin()", cycle)
        self.assertIn("ethernet_w5500_operation_end()", cycle)
        begin = cycle.index("ethernet_w5500_operation_begin()")
        clear_route = cycle.index("net_route_mgr_set_eth_netif(NULL)")
        power_cycle = cycle.index("ethernet_w5500_power_cycle()")
        state_read = cycle.index("ethernet_w5500_power_is_on()")
        restore_route = cycle.index("net_route_mgr_set_eth_netif(", clear_route + 1)
        end = cycle.index("ethernet_w5500_operation_end()")
        self.assertLess(begin, clear_route)
        self.assertLess(clear_route, power_cycle)
        self.assertLess(power_cycle, state_read)
        self.assertLess(state_read, restore_route)
        self.assertLess(restore_route, end)
        self.assertIn("lock_err != ESP_OK", cycle)
        self.assertIn("httpd_resp_send_500(req)", cycle)
        on_off = body[:body.index('strcmp(action, "cycle")')]
        self.assertNotIn("ethernet_w5500_operation_begin", on_off)


if __name__ == "__main__":
    unittest.main()
