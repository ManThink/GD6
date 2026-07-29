"""CUPS 凭据长度、写入和 DER 解析边界的源码契约测试。"""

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


class CupsMemorySafetyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.header = (ROOT / "components/basicstation/src/sys.h").read_text(encoding="utf-8")
        cls.cups = (ROOT / "components/basicstation/src/cups.c").read_text(encoding="utf-8")
        cls.platform = (
            ROOT / "components/basicstation/platform-esp/sys_esp.c"
        ).read_text(encoding="utf-8")

    def test_凭据上限在分配前执行(self) -> None:
        self.assertIn("SYS_CRED_MAX_BUNDLE_SIZE = 64 * 1024", self.header)
        limit = self.cups.index("segm_len > SYS_CRED_MAX_BUNDLE_SIZE")
        start = self.cups.index("sys_credStart(", limit)
        self.assertLess(limit, start)

    def test_三个凭据接口都返回状态且调用方检查(self) -> None:
        for name in ("sys_credStart", "sys_credWrite", "sys_credComplete"):
            self.assertRegex(self.header, rf"\bint\s+{name}\s*\(")
            self.assertRegex(self.cups, rf"if\s*\(\s*!{name}\s*\(")

    def test_分块写入在memcpy前验证类别和容量(self) -> None:
        body = function_body(self.platform, "sys_credWrite")
        copy_at = body.index("memcpy(")
        for guard in (
            "s_pendData == NULL",
            "cred_cat != s_pendCredCat",
            "off < 0",
            "len < 0",
            "(size_t)off > s_pendCapacity",
            "(size_t)len > s_pendCapacity - (size_t)off",
        ):
            self.assertIn(guard, body[:copy_at])

    def test_DER解析器接收剩余长度并拒绝危险编码(self) -> None:
        self.assertRegex(
            self.platform,
            r"asn1_seqlen\s*\(\s*const\s+u1_t\s*\*\s*ptr\s*,\s*"
            r"size_t\s+remaining\s*,\s*size_t\s*\*\s*seq_len\s*\)",
        )
        body = function_body(self.platform, "asn1_seqlen")
        self.assertIn("remaining < 2", body)
        self.assertIn("len_bytes == 0", body)
        self.assertIn("len_bytes > 2", body)
        self.assertIn("payload_len > remaining - header_len", body)

    def test_更新位只在临时文件全部成功后设置(self) -> None:
        write = function_body(self.platform, "sys_credWrite")
        complete = function_body(self.platform, "sys_credComplete")
        self.assertNotIn("s_updateState", write)
        last_write = complete.rindex("cred_writeFile(")
        state_update = complete.index("s_updateState |=")
        self.assertGreater(state_update, last_write)
        self.assertIn("cred_remove_temp_files(cred_cat);", complete)

    def test_所有异常终止集中清理且正常完成不清理(self) -> None:
        reset = function_body(self.platform, "sys_resetConfigUpdate")
        self.assertIn("cred_clear_pending();", reset)

        terminal = function_body(self.cups, "cups_set_terminal_state")
        guard = terminal.index("cstate != CUPS_DONE")
        cleanup = terminal.index("sys_resetConfigUpdate();")
        self.assertLess(guard, cleanup)

        done = function_body(self.cups, "cups_done")
        self.assertIn("cups_set_terminal_state(cups, cstate);", done)
        self.assertNotIn("sys_resetConfigUpdate();", done)

    def test_超时中途断连和协议错误都走集中终止(self) -> None:
        timeout = function_body(self.cups, "cups_timeout")
        self.assertIn("cups_done(cups, CUPS_ERR_TIMEOUT);", timeout)

        update = function_body(self.cups, "cups_update_info")
        self.assertIn("cups_done(cups, CUPS_ERR_FAILED);", update)
        rejected = update.index("if( status != 200 )")
        accepted = update.index("if( cups_credset == SYS_CRED_REG )", rejected)
        self.assertIn(
            "cups_done(cups, CUPS_ERR_REJECTED);",
            update[rejected:accepted],
        )
        closed = update.index("if( ev == HTTPEV_CLOSED )")
        self.assertIn("cups_done(cups, cups->cstate);", update[closed:])

    def test_无URI连接失败和free取消入口都走集中终止(self) -> None:
        start = function_body(self.cups, "cups_start")
        self.assertIn("cups_done(cups, CUPS_ERR_NOURI);", start)
        self.assertIn("cups_done(cups, CUPS_ERR_FAILED);", start)

        free = function_body(self.cups, "cups_free")
        self.assertIn("cups_set_terminal_state(cups, CUPS_ERR_DEAD);", free)
        self.assertIn("cups->cstate >= CUPS_INI", free)
        self.assertIn("cups->cstate < CUPS_DONE", free)

    def test_URI长度字段在读取前完成边界检查(self) -> None:
        size_check = self.cups.index("if( body.bufsize < 2 )")
        first_read = self.cups.index("u1_t cupsuri_len = body.buf[0]")
        second_guard = self.cups.index("1 + cupsuri_len >= body.bufsize")
        second_read = self.cups.index("u1_t tcuri_len = body.buf[1+cupsuri_len]")
        self.assertLess(size_check, first_read)
        self.assertLess(second_guard, second_read)

    def test_缺失凭据段只识别完整四零占位(self) -> None:
        marker = function_body(self.platform, "zero_marker")
        self.assertIn("remaining >= 4", marker)
        for index in range(4):
            self.assertIn(f"ptr[{index}] == 0", marker)

        complete = function_body(self.platform, "sys_credComplete")
        self.assertGreaterEqual(complete.count("zero_marker("), 2)

    def test_缺少证书时token消耗全部剩余字节(self) -> None:
        complete = function_body(self.platform, "sys_credComplete")
        self.assertIn("bool cert_missing = false;", complete)
        self.assertIn("cert_missing = true;", complete)
        token = complete.index("if (cert_missing)")
        der = complete.index("asn1_seqlen(", token)
        self.assertLess(token, der)
        token_branch = complete[token:der]
        self.assertIn("key_len = s_pendCapacity - key_off;", token_branch)
        self.assertIn("consumed = s_pendCapacity;", token_branch)

    def test_DER私钥拒绝尾随数据(self) -> None:
        complete = function_body(self.platform, "sys_credComplete")
        parse_key = complete.rindex("asn1_seqlen(")
        tail_check = complete.index("if (consumed != s_pendCapacity)")
        self.assertLess(parse_key, tail_check)
        self.assertIn("goto parsing_failed;", complete[tail_check:])


if __name__ == "__main__":
    unittest.main()
