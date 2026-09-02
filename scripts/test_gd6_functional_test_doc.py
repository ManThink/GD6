"""GD6 整机功能验收测试文档的结构合约测试。"""

import importlib
import re
import tempfile
import unittest
from collections import Counter
from pathlib import Path


PORTRAIT_SECTION_GEOMETRY = {
    "page_width": 12240,
    "page_height": 15840,
    "margin": 1440,
    "header": 708,
    "footer": 708,
}
LANDSCAPE_SECTION_GEOMETRY = {
    "page_width": 15840,
    "page_height": 12240,
    "margin": 864,
    "header": 504,
    "footer": 504,
}
PORTRAIT_WIDTH_DXA = 9360
LANDSCAPE_WIDTH_DXA = 14112
CASE_STEP_WIDTHS_DXA = [576, 5256, 5256, 3024]
EXPECTED_STYLE_TOKENS = {
    "Normal": (11, None, 0, 6, 1.25),
    "Heading 1": (16, "2E74B5", 18, 10, 1.0),
    "Heading 2": (13, "2E74B5", 14, 7, 1.0),
    "Heading 3": (12, "1F4D78", 10, 5, 1.0),
}


EXPECTED_MODULE_COUNTS = {
    "BOOT": 6,
    "IND": 3,
    "AUTH": 6,
    "ETH": 7,
    "WIFI": 6,
    "CELL": 7,
    "ROUTE": 7,
    "TIME": 2,
    "LORA": 9,
    "PKTFWD": 5,
    "STATION": 4,
    "BRIDGE": 6,
    "REMOTE": 6,
    "WEB": 5,
    "LOG": 4,
    "FS": 4,
    "OTA": 5,
    "RESET": 4,
    "FAULT": 4,
}

EXPECTED_CASE_INVENTORY = (
    ("GD6-FUN-BOOT-01", "P0", "8 MiB 完整镜像擦除与初始烧录"),
    ("GD6-FUN-BOOT-02", "P0", "分区表与双 OTA 槽识别"),
    ("GD6-FUN-BOOT-03", "P0", "固件版本、构建日期与芯片信息"),
    ("GD6-FUN-BOOT-04", "P0", "SPIFFS 挂载与 Web 静态资源加载"),
    ("GD6-FUN-BOOT-05", "P0", "SX1302 复位与硬件自检"),
    ("GD6-FUN-BOOT-06", "P0", "上行链路故障时 Soft-AP 恢复入口"),
    ("GD6-FUN-IND-01", "P1", "GPIO9 心跳灯 1 秒亮/1 秒灭"),
    ("GD6-FUN-IND-02", "P1", "GPIO39 外部看门狗喂狗脉冲"),
    ("GD6-FUN-IND-03", "P0", "反复断电后的自动启动与状态恢复"),
    ("GD6-FUN-AUTH-01", "P0", "出厂密码 `wifi!0804` 登录"),
    ("GD6-FUN-AUTH-02", "P0", "错误密码拒绝"),
    ("GD6-FUN-AUTH-03", "P0", "Bearer token 保护配置接口"),
    ("GD6-FUN-AUTH-04", "P1", "登出后 token 立即失效"),
    ("GD6-FUN-AUTH-05", "P0", "密码长度校验与密码修改"),
    ("GD6-FUN-AUTH-06", "P0", "修改后的密码跨重启持久化"),
    ("GD6-FUN-ETH-01", "P0", "默认上电与链路建立"),
    ("GD6-FUN-ETH-02", "P0", "DHCP 地址、网关与 DNS 获取"),
    ("GD6-FUN-ETH-03", "P0", "静态 IP 配置与访问"),
    ("GD6-FUN-ETH-04", "P1", "非法静态网络参数拒绝"),
    ("GD6-FUN-ETH-05", "P0", "网线拔插与 IP 状态恢复"),
    ("GD6-FUN-ETH-06", "P0", "网口关闭/开启及上电状态持久化"),
    ("GD6-FUN-ETH-07", "P1", "网口 cycle 操作不改变持久化开关"),
    ("GD6-FUN-WIFI-01", "P0", "GatewayID 派生 Soft-AP 与异常回退"),
    ("GD6-FUN-WIFI-02", "P0", "通过 Soft-AP 登录 Web 控制台"),
    ("GD6-FUN-WIFI-03", "P1", "Soft-AP 只读 SSID 与可配置参数修改"),
    ("GD6-FUN-WIFI-04", "P1", "周边 Wi-Fi 扫描"),
    ("GD6-FUN-WIFI-05", "P0", "Wi-Fi STA 连接并获取 IP"),
    ("GD6-FUN-WIFI-06", "P0", "错误 STA 凭据下 Soft-AP 保持可用"),
    ("GD6-FUN-CELL-01", "P0", "4G 模组复位、硬件流控与 921600 运行波特率"),
    ("GD6-FUN-CELL-02", "P0", "SIM Ready 状态识别"),
    ("GD6-FUN-CELL-03", "P1", "SIM 缺失或 PIN 未解锁状态"),
    ("GD6-FUN-CELL-04", "P0", "APN 配置与 PPP 拨号获取 IP"),
    ("GD6-FUN-CELL-05", "P1", "信号、运营商和注册状态查询"),
    ("GD6-FUN-CELL-06", "P0", "4G 配置保存、重试与重启持久化"),
    ("GD6-FUN-CELL-07", "P1", "禁用并重新启用 4G"),
    ("GD6-FUN-ROUTE-01", "P0", "默认 Ethernet 主链路"),
    ("GD6-FUN-ROUTE-02", "P0", "Ethernet 故障切换到 4G"),
    ("GD6-FUN-ROUTE-03", "P0", "Ethernet 恢复后自动切回"),
    ("GD6-FUN-ROUTE-04", "P0", "4G `primary` 配置优先于 Ethernet"),
    ("GD6-FUN-ROUTE-05", "P0", "4G 不可用时 Wi-Fi STA 备份"),
    ("GD6-FUN-ROUTE-06", "P0", "全部上行断开时 Soft-AP 管理保持可用"),
    ("GD6-FUN-ROUTE-07", "P1", "活动默认路由与状态页面一致"),
    ("GD6-FUN-TIME-01", "P1", "Ethernet 获取 IP 后 SNTP 同步"),
    ("GD6-FUN-TIME-02", "P1", "备份链路生效后的 SNTP 同步"),
    ("GD6-FUN-LORA-01", "P0", "目标区域模板加载"),
    ("GD6-FUN-LORA-02", "P0", "GatewayID 格式、显示与保存"),
    ("GD6-FUN-LORA-03", "P1", "串口 CLI 鉴权后读取 GatewayID"),
    ("GD6-FUN-LORA-04", "P1", "串口 CLI 设置 GatewayID 并重启"),
    ("GD6-FUN-LORA-05", "P0", "双 radio 中心频率与八个 multi-SF 信道"),
    ("GD6-FUN-LORA-06", "P1", "非法射频映射拒绝且不覆盖原配置"),
    ("GD6-FUN-LORA-07", "P1", "发射频率范围与功率表配置"),
    ("GD6-FUN-LORA-08", "P0", "SX1302 自检失败状态可见且 Web 仍可访问"),
    ("GD6-FUN-LORA-09", "P0", "LoRa 配置重启后持久化"),
    ("GD6-FUN-PKTFWD-01", "P0", "Packet Forwarder 启动与 UDP 服务器连接"),
    ("GD6-FUN-PKTFWD-02", "P0", "有效 LoRa 上行转发"),
    ("GD6-FUN-PKTFWD-03", "P1", "CRC 错误与 CRC 禁用包过滤"),
    ("GD6-FUN-PKTFWD-04", "P0", "下行与 JiT 调度发送"),
    ("GD6-FUN-PKTFWD-05", "P0", "服务器配置修改后单实例重启"),
    ("GD6-FUN-STATION-01", "P0", "切换 BasicStation 且与 Packet Forwarder 互斥"),
    ("GD6-FUN-STATION-02", "P0", "WSS/TLS 连接 LNS"),
    ("GD6-FUN-STATION-03", "P0", "BasicStation 上行与下行"),
    ("GD6-FUN-STATION-04", "P0", "切回 Packet Forwarder 并恢复转发"),
    ("GD6-FUN-BRIDGE-01", "P1", "默认禁用且不建立 MQTT 连接"),
    ("GD6-FUN-BRIDGE-02", "P0", "MQTT Broker 连接与状态"),
    ("GD6-FUN-BRIDGE-03", "P0", "本地 UDP 上行桥接到 MQTT"),
    ("GD6-FUN-BRIDGE-04", "P0", "MQTT 下行桥接到本地 UDP"),
    ("GD6-FUN-BRIDGE-05", "P0", "TLS CA bundle 连接"),
    ("GD6-FUN-BRIDGE-06", "P1", "客户端证书上传、使用与删除"),
    ("GD6-FUN-REMOTE-01", "P1", "默认禁用且与 MQTT 桥隔离"),
    ("GD6-FUN-REMOTE-02", "P0", "独立 Broker 与请求/响应 topic 连接"),
    ("GD6-FUN-REMOTE-03", "P0", "鉴权读取配置"),
    ("GD6-FUN-REMOTE-04", "P0", "鉴权修改配置并持久化"),
    ("GD6-FUN-REMOTE-05", "P0", "错误密码与畸形 RPC 拒绝"),
    ("GD6-FUN-REMOTE-06", "P0", "远程重启 LoRa 服务和整机"),
    ("GD6-FUN-WEB-01", "P0", "12 个 Web 页面路由与导航"),
    ("GD6-FUN-WEB-02", "P0", "概览状态、GatewayID 和健康指标"),
    ("GD6-FUN-WEB-03", "P0", "未登录访问与受保护 API 拒绝"),
    ("GD6-FUN-WEB-04", "P1", "中英日等界面语言切换"),
    ("GD6-FUN-WEB-05", "P1", "表单校验、保存反馈和服务错误提示"),
    ("GD6-FUN-LOG-01", "P0", "日志增量读取与实时刷新"),
    ("GD6-FUN-LOG-02", "P1", "日志等级显示和页面过滤"),
    ("GD6-FUN-LOG-03", "P1", "日志文件下载"),
    ("GD6-FUN-LOG-04", "P1", "日志清空后重新记录"),
    ("GD6-FUN-FS-01", "P0", "SPIFFS 文件列表与容量统计"),
    ("GD6-FUN-FS-02", "P0", "安全相对路径文件上传"),
    ("GD6-FUN-FS-03", "P0", "目录穿越与非法编码拒绝"),
    ("GD6-FUN-FS-04", "P1", "超限、空间不足和并发上传拒绝"),
    ("GD6-FUN-OTA-01", "P0", "当前固件与 OTA 分区信息"),
    ("GD6-FUN-OTA-02", "P0", "有效固件上传到备用槽并激活"),
    ("GD6-FUN-OTA-03", "P0", "升级重启后版本与业务恢复"),
    ("GD6-FUN-OTA-04", "P0", "无效或截断镜像拒绝"),
    ("GD6-FUN-OTA-05", "P0", "超大或中断上传不切换原启动槽"),
    ("GD6-FUN-RESET-01", "P0", "按键保持 2 秒打开 Wi-Fi AP"),
    ("GD6-FUN-RESET-02", "P0", "按键保持 5 秒执行恢复出厂"),
    ("GD6-FUN-RESET-03", "P0", "六个默认 JSON 恢复且 GatewayID 保留"),
    ("GD6-FUN-RESET-04", "P0", "密码恢复、Web 资源保留与标准配置恢复"),
    ("GD6-FUN-FAULT-01", "P0", "LNS/MQTT 服务中断后的自动重连"),
    ("GD6-FUN-FAULT-02", "P0", "频繁网络切换和控制台操作无崩溃"),
    ("GD6-FUN-FAULT-03", "P1", "24 小时 LoRa、网络与 MQTT 连续运行"),
    ("GD6-FUN-FAULT-04", "P1", "SPIFFS 接近满容量时管理与恢复"),
)


def _build_generated_document():
    from docx import Document

    generator = importlib.import_module(
        "scripts.generate_gd6_functional_test_doc"
    )
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp) / "gd6.docx"
        generator.build_document(output)
        return Document(output)


def _document_text(document) -> str:
    paragraphs = "\n".join(
        paragraph.text
        for paragraph in document.paragraphs
    )
    tables = "\n".join(
        cell.text
        for table in document.tables
        for row in table.rows
        for cell in row.cells
    )
    return paragraphs + "\n" + tables


def _grid_widths(table) -> list[int]:
    from docx.oxml.ns import qn

    return [
        int(grid_col.get(qn("w:w")))
        for grid_col in table._tbl.tblGrid
    ]


def _font_mapping(r_fonts) -> tuple[
    str | None,
    str | None,
    str | None,
    str | None,
]:
    from docx.oxml.ns import qn

    if r_fonts is None:
        return None, None, None, None
    return (
        r_fonts.get(qn("w:ascii")),
        r_fonts.get(qn("w:hAnsi")),
        r_fonts.get(qn("w:cs")),
        r_fonts.get(qn("w:eastAsia")),
    )


def _style_font_mapping(style) -> tuple[
    str | None,
    str | None,
    str | None,
    str | None,
]:
    return _font_mapping(style._element.get_or_add_rPr().rFonts)


def _iter_document_paragraphs(document):
    """遍历正文、正文表格及三个分节的页眉页脚段落。"""

    yield from document.paragraphs
    for table in document.tables:
        for row in table.rows:
            for cell in row.cells:
                yield from cell.paragraphs
    for section in document.sections:
        yield from section.header.paragraphs
        yield from section.footer.paragraphs


def _step_tables(document):
    return [
        table
        for table in document.tables
        if [cell.text for cell in table.rows[0].cells]
        == ["序号", "操作步骤", "预期结果", "实际结果"]
    ]


def _record_tables(document):
    return [
        table
        for table in document.tables
        if len(table.rows) == 2
        and len(table.columns) == 1
        and "结论：□ 通过" in table.rows[0].cells[0].text
    ]


def _case_title_tables(document):
    """按用例编号索引标题表。"""

    return {
        table.rows[0].cells[0].text: table
        for table in document.tables
        if len(table.rows) == 1
        and len(table.columns) == 3
        and table.rows[0].cells[0].text.startswith("GD6-FUN-")
    }


def _assert_section_start_contract(test_case, document) -> None:
    from docx.enum.section import WD_SECTION

    test_case.assertEqual(document.sections[1].start_type, WD_SECTION.NEW_PAGE)
    test_case.assertEqual(document.sections[2].start_type, WD_SECTION.NEW_PAGE)


def _assert_header_footer_contract(test_case, document) -> None:
    expected_headers = (
        "GD6 | 整机功能验收\t测试规程",
        "GD6 | 功能验收用例\t测试规程",
        "GD6 | 整机功能验收\t测试规程",
    )
    for section_index, (section, expected_header) in enumerate(
        zip(document.sections, expected_headers)
    ):
        header_text = "\n".join(
            paragraph.text
            for paragraph in section.header.paragraphs
            if paragraph.text
        )
        test_case.assertEqual(
            header_text,
            expected_header,
            f"第 {section_index + 1} 节页眉不符合合同",
        )

        footer_text = "\n".join(
            paragraph.text
            for paragraph in section.footer.paragraphs
            if paragraph.text
        )
        test_case.assertTrue(
            footer_text.startswith("第 "),
            f"第 {section_index + 1} 节页脚缺少“第”",
        )
        test_case.assertTrue(
            footer_text.endswith(" 页"),
            f"第 {section_index + 1} 节页脚缺少“页”",
        )
        page_fields = [
            instruction.text.strip()
            for instruction in section.footer._element.xpath(
                ".//w:instrText"
            )
            if instruction.text
        ]
        test_case.assertEqual(
            page_fields,
            ["PAGE"],
            f"第 {section_index + 1} 节 PAGE 字段不符合合同",
        )


def _assert_font_contract(test_case, document) -> None:
    expected_mapping = (
        "Calibri",
        "Calibri",
        "Calibri",
        "Microsoft YaHei",
    )
    for style_name in EXPECTED_STYLE_TOKENS:
        with test_case.subTest(style=style_name):
            test_case.assertEqual(
                _style_font_mapping(document.styles[style_name]),
                expected_mapping,
            )

    direct_run_count = 0
    for paragraph in _iter_document_paragraphs(document):
        for run in paragraph.runs:
            r_pr = run._element.rPr
            if r_pr is None:
                continue
            direct_run_count += 1
            test_case.assertIsNotNone(r_pr.rFonts)
            test_case.assertEqual(
                _font_mapping(r_pr.rFonts),
                expected_mapping,
            )
    test_case.assertGreater(direct_run_count, 0)


def _assert_case_form_contract(test_case, document, cases) -> None:
    step_tables = _step_tables(document)
    test_case.assertEqual(len(step_tables), 100)
    actual_result_count = 0
    for table_index, table in enumerate(step_tables):
        for row_index, row in enumerate(table.rows[1:], 1):
            test_case.assertEqual(
                row.cells[3].text,
                "记录：________________________________",
                f"第 {table_index + 1} 个步骤表第 {row_index} 行缺少实际结果",
            )
            actual_result_count += 1
    test_case.assertEqual(
        actual_result_count,
        sum(len(case.steps) for case in cases),
    )

    record_tables = _record_tables(document)
    test_case.assertEqual(len(record_tables), 100)
    for record_index, table in enumerate(record_tables):
        first_row = table.rows[0].cells[0].text
        second_row = table.rows[1].cells[0].text
        message = f"第 {record_index + 1} 个记录区字段不完整"
        test_case.assertIn(
            "□ 通过    □ 失败    □ 阻塞    □ 未测",
            first_row,
            message,
        )
        test_case.assertIn("测试人：________________", first_row, message)
        test_case.assertIn("日期：________________", first_row, message)
        test_case.assertIn("缺陷编号：________________", second_row, message)
        test_case.assertIn("备注：________________", second_row, message)


class Gd6FunctionalTestDocumentTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.cases_module = importlib.import_module(
            "scripts.gd6_functional_test_cases"
        )

    def test_用例总数编号和模块分布固定(self) -> None:
        cases = list(self.cases_module.iter_cases())
        self.assertEqual(len(cases), 100)
        ids = [case.case_id for case in cases]
        self.assertEqual(len(ids), len(set(ids)))
        self.assertTrue(
            all(re.fullmatch(r"GD6-FUN-[A-Z]+-\d{2}", case_id) for case_id in ids)
        )
        counts = Counter(case.module_code for case in cases)
        self.assertEqual(dict(counts), EXPECTED_MODULE_COUNTS)

    def test_附录A清单及顺序固定(self) -> None:
        actual = tuple(
            (case.case_id, case.priority, case.title)
            for case in self.cases_module.iter_cases()
        )
        self.assertEqual(actual, EXPECTED_CASE_INVENTORY)

    def test_WiFiAP用例符合GatewayID派生SSID(self) -> None:
        cases = {
            case.case_id: case
            for case in self.cases_module.iter_cases()
        }

        def case_text(case_id: str) -> str:
            case = cases[case_id]
            return " ".join(
                (
                    case.objective,
                    *case.preconditions,
                    *case.test_data,
                    *(step.action for step in case.steps),
                    *(step.expected for step in case.steps),
                )
            )

        derived_ssid = "GD6-{大写 GatewayID}"
        for case_id in ("GD6-FUN-BOOT-06",):
            text = case_text(case_id)
            with self.subTest(case_id=case_id):
                self.assertIn(derived_ssid, text)
                self.assertNotIn("LGW-" + "Config", text)

        wifi_identity = case_text("GD6-FUN-WIFI-01")
        for keyword in (
            derived_ssid,
            "GatewayID 缺失",
            "15 位",
            "17 位",
            "非十六进制",
            "LGW-Config",
            "错误日志",
            "恢复",
        ):
            with self.subTest(case_id="GD6-FUN-WIFI-01", keyword=keyword):
                self.assertIn(keyword, wifi_identity)

        wifi_update = case_text("GD6-FUN-WIFI-03")
        for keyword in (
            "只读", "忽略", "密码", "信道", "最大连接数", "HTTP 200", derived_ssid,
        ):
            with self.subTest(case_id="GD6-FUN-WIFI-03", keyword=keyword):
                self.assertIn(keyword, wifi_update)

        for case_id in ("GD6-FUN-RESET-02", "GD6-FUN-RESET-03"):
            text = case_text(case_id)
            with self.subTest(case_id=case_id):
                self.assertIn("GatewayID", text)
                self.assertIn("保留", text)
                self.assertIn(derived_ssid, text)

    def test_每条用例字段完整且步骤可判定(self) -> None:
        for case in self.cases_module.iter_cases():
            with self.subTest(case_id=case.case_id):
                self.assertIn(case.priority, {"P0", "P1"})
                self.assertTrue(case.title.strip())
                self.assertTrue(case.objective.strip())
                self.assertTrue(case.preconditions)
                self.assertTrue(case.test_data)
                self.assertGreaterEqual(len(case.steps), 2)
                self.assertTrue(case.evidence.strip())
                for step in case.steps:
                    self.assertTrue(step.action.strip())
                    self.assertTrue(step.expected.strip())

    def test_关键业务均有P0用例(self) -> None:
        required = {
            "BOOT", "AUTH", "ETH", "WIFI", "CELL", "ROUTE", "LORA",
            "PKTFWD", "STATION", "BRIDGE", "REMOTE", "WEB", "OTA", "RESET",
        }
        p0_modules = {
            case.module_code
            for case in self.cases_module.iter_cases()
            if case.priority == "P0"
        }
        self.assertTrue(required <= p0_modules)

    def test_区域模板和GatewayID入口符合固件实现(self) -> None:
        cases = {
            case.case_id: case
            for case in self.cases_module.iter_cases()
        }
        region = cases["GD6-FUN-LORA-01"]
        region_text = " ".join(
            (
                region.objective,
                *region.preconditions,
                *region.test_data,
                *(step.action for step in region.steps),
                *(step.expected for step in region.steps),
            )
        )
        self.assertIn("当前部署", region_text)
        self.assertFalse(
            any(
                "选择" in step.action and "区域" in step.action
                for step in region.steps
            )
        )

        gateway_id = cases["GD6-FUN-LORA-02"]
        gateway_actions = " ".join(step.action for step in gateway_id.steps)
        self.assertIn("串口 CLI", gateway_actions)
        self.assertFalse(
            any(
                "REST" in step.action
                and any(word in step.action for word in ("提交", "设置", "写入", "保存"))
                for step in gateway_id.steps
            )
        )

    def test_默认路由以日志和服务器出口交叉验证(self) -> None:
        route = next(
            case
            for case in self.cases_module.iter_cases()
            if case.case_id == "GD6-FUN-ROUTE-07"
        )
        route_text = " ".join(
            (
                route.objective,
                *route.preconditions,
                *route.test_data,
                *(step.action for step in route.steps),
                *(step.expected for step in route.steps),
                route.evidence,
            )
        )
        self.assertIn("default route ->", route_text)
        self.assertIn("服务器", route_text)
        self.assertNotIn("状态页", route_text)
        self.assertNotIn("REST", route_text)

    def test_蜂窝重试退避为固定序列(self) -> None:
        cellular = next(
            case
            for case in self.cases_module.iter_cases()
            if case.case_id == "GD6-FUN-CELL-06"
        )
        cellular_text = " ".join(
            (
                cellular.objective,
                *cellular.preconditions,
                *cellular.test_data,
                *(step.action for step in cellular.steps),
                *(step.expected for step in cellular.steps),
            )
        )
        self.assertIn("5、10、20、40、60 秒", cellular_text)
        self.assertIn("上限 60 秒", cellular_text)
        self.assertNotIn("配置间隔", cellular_text)
        self.assertNotIn("重试参数", cellular_text)

    def test_异常恢复和耐久阈值可判定(self) -> None:
        cases = {
            case.case_id: case
            for case in self.cases_module.iter_cases()
        }
        reconnect_text = " ".join(
            step.expected for step in cases["GD6-FUN-FAULT-01"].steps
        )
        self.assertIn("120 秒内", reconnect_text)

        endurance_text = " ".join(
            step.expected for step in cases["GD6-FUN-FAULT-03"].steps
        )
        self.assertIn("≥99%", endurance_text)
        self.assertIn("0 次异常重启", endurance_text)
        self.assertIn("连续 3 个采样窗口", endurance_text)

    def test_文档生成接口存在(self) -> None:
        generator = importlib.import_module(
            "scripts.generate_gd6_functional_test_doc"
        )
        self.assertTrue(callable(generator.build_document))

    def test_生成文档包含全部用例和纵横向章节(self) -> None:
        from docx.enum.section import WD_ORIENT

        document = _build_generated_document()
        all_text = _document_text(document)

        self.assertIn("GD6 整机功能验收测试用例", all_text)
        self.assertIn("P0 用例通过率必须为 100%", all_text)
        for case in self.cases_module.iter_cases():
            self.assertEqual(all_text.count(case.case_id), 1)
        orientations = [
            section.orientation
            for section in document.sections
        ]
        self.assertEqual(
            orientations,
            [
                WD_ORIENT.PORTRAIT,
                WD_ORIENT.LANDSCAPE,
                WD_ORIENT.PORTRAIT,
            ],
        )

    def test_用例表格使用固定几何且没有固定行高(self) -> None:
        from docx.oxml.ns import qn

        document = _build_generated_document()
        for table_index, table in enumerate(document.tables):
            with self.subTest(table_index=table_index):
                tbl_pr = table._tbl.tblPr
                tbl_w = tbl_pr.find(qn("w:tblW"))
                tbl_ind = tbl_pr.find(qn("w:tblInd"))
                tbl_layout = tbl_pr.find(qn("w:tblLayout"))
                self.assertIsNotNone(tbl_w)
                self.assertEqual(tbl_w.get(qn("w:type")), "dxa")
                self.assertIsNotNone(tbl_ind)
                self.assertEqual(tbl_ind.get(qn("w:type")), "dxa")
                self.assertEqual(tbl_ind.get(qn("w:w")), "0")
                self.assertIsNotNone(tbl_layout)
                self.assertEqual(tbl_layout.get(qn("w:type")), "fixed")
                self.assertFalse(table.autofit)

                grid_widths = _grid_widths(table)
                self.assertTrue(grid_widths)
                total_width = sum(grid_widths)
                self.assertIn(
                    total_width,
                    {PORTRAIT_WIDTH_DXA, LANDSCAPE_WIDTH_DXA},
                )
                self.assertEqual(int(tbl_w.get(qn("w:w"))), total_width)
                self.assertLessEqual(
                    int(tbl_ind.get(qn("w:w"))) + total_width,
                    (
                        PORTRAIT_WIDTH_DXA
                        if total_width == PORTRAIT_WIDTH_DXA
                        else LANDSCAPE_WIDTH_DXA
                    ),
                )
                for row in table.rows:
                    tr_pr = row._tr.trPr
                    if tr_pr is not None:
                        self.assertIsNone(tr_pr.find(qn("w:trHeight")))
                    cell_widths = []
                    for cell in row.cells:
                        tc_w = cell._tc.get_or_add_tcPr().find(qn("w:tcW"))
                        self.assertIsNotNone(tc_w)
                        self.assertEqual(tc_w.get(qn("w:type")), "dxa")
                        cell_widths.append(int(tc_w.get(qn("w:w"))))
                    self.assertEqual(cell_widths, grid_widths)

    def test_三节页面几何页眉页脚和页码字段固定(self) -> None:
        document = _build_generated_document()
        self.assertEqual(len(document.sections), 3)
        _assert_section_start_contract(self, document)
        expected = (
            PORTRAIT_SECTION_GEOMETRY,
            LANDSCAPE_SECTION_GEOMETRY,
            PORTRAIT_SECTION_GEOMETRY,
        )
        for section_index, (section, geometry) in enumerate(
            zip(document.sections, expected)
        ):
            with self.subTest(section_index=section_index):
                self.assertEqual(
                    section.page_width.twips,
                    geometry["page_width"],
                )
                self.assertEqual(
                    section.page_height.twips,
                    geometry["page_height"],
                )
                for margin in (
                    section.top_margin,
                    section.right_margin,
                    section.bottom_margin,
                    section.left_margin,
                ):
                    self.assertEqual(margin.twips, geometry["margin"])
                self.assertEqual(
                    section.header_distance.twips,
                    geometry["header"],
                )
                self.assertEqual(
                    section.footer_distance.twips,
                    geometry["footer"],
                )
                self.assertFalse(section.header.is_linked_to_previous)
                self.assertFalse(section.footer.is_linked_to_previous)
        _assert_header_footer_contract(self, document)

    def test_步骤表模块分页和汇总结构固定(self) -> None:
        from docx.oxml.ns import qn

        document = _build_generated_document()
        step_tables = _step_tables(document)
        self.assertEqual(len(step_tables), 100)
        for table in step_tables:
            self.assertEqual(_grid_widths(table), CASE_STEP_WIDTHS_DXA)

        expected_headings = [
            f"{module.code}  {module.title}"
            for module in self.cases_module.MODULES
        ]
        module_paragraphs = [
            paragraph
            for paragraph in document.paragraphs
            if paragraph.text in expected_headings
        ]
        self.assertEqual(
            [paragraph.text for paragraph in module_paragraphs],
            expected_headings,
        )
        for paragraph in module_paragraphs[1:]:
            previous = paragraph._p.getprevious()
            self.assertIsNotNone(previous)
            page_breaks = previous.xpath(
                ".//w:br[@w:type='page']"
            )
            self.assertEqual(len(page_breaks), 1)
        first_previous = module_paragraphs[0]._p.getprevious()
        self.assertFalse(
            first_previous is not None
            and first_previous.xpath(".//w:br[@w:type='page']")
        )

        summary_tables = [
            table
            for table in document.tables
            if [cell.text for cell in table.rows[0].cells]
            == ["模块", "P0", "P1", "合计", "通过", "失败", "阻塞", "未测"]
        ]
        self.assertEqual(len(summary_tables), 1)
        summary = summary_tables[0]
        self.assertEqual(len(summary.rows), 21)
        self.assertEqual(
            [row.cells[0].text for row in summary.rows[1:-1]],
            [module.code for module in self.cases_module.MODULES],
        )
        self.assertEqual(summary.rows[-1].cells[0].text, "总计")
        self.assertEqual(summary.rows[-1].cells[3].text, "100")
        self.assertIsNotNone(
            summary.rows[0]._tr.get_or_add_trPr().find(
                qn("w:tblHeader")
            )
        )
        metrics_tables = [
            table
            for table in document.tables
            if [cell.text for cell in table.rows[0].cells]
            == ["P0 通过率", "P1 通过率", "关键缺陷数", "总用例数"]
        ]
        self.assertEqual(len(metrics_tables), 1)
        self.assertIsNotNone(
            metrics_tables[0].rows[0]._tr.get_or_add_trPr().find(
                qn("w:tblHeader")
            )
        )

    def test_每条非首用例从显式新页开始(self) -> None:
        from docx.oxml.ns import qn

        document = _build_generated_document()
        title_tables = _case_title_tables(document)
        self.assertEqual(len(title_tables), 100)

        for module in self.cases_module.MODULES:
            for case_index, case in enumerate(module.cases):
                with self.subTest(case_id=case.case_id):
                    title_table = title_tables[case.case_id]
                    previous = title_table._tbl.getprevious()
                    self.assertIsNotNone(previous)
                    self.assertEqual(previous.tag, qn("w:p"))
                    page_breaks = previous.xpath(
                        ".//w:br[@w:type='page']"
                    )
                    if case_index == 0:
                        self.assertEqual(len(page_breaks), 0)
                    else:
                        self.assertEqual(len(page_breaks), 1)

    def test_验收阈值和可填写字段完整(self) -> None:
        document = _build_generated_document()
        all_text = _document_text(document)
        required_text = (
            "P0 用例通过率必须为 100%",
            "P1 用例通过率必须不低于 95%",
        )
        for text in required_text:
            with self.subTest(text=text):
                self.assertIn(text, all_text)
        _assert_case_form_contract(
            self,
            document,
            self.cases_module.iter_cases(),
        )

    def test_样式和直接格式字体映射固定(self) -> None:
        document = _build_generated_document()
        for style_name, (
            size,
            color,
            before,
            after,
            line_spacing,
        ) in EXPECTED_STYLE_TOKENS.items():
            with self.subTest(style=style_name):
                style = document.styles[style_name]
                self.assertEqual(style.font.size.pt, size)
                if color is not None:
                    self.assertEqual(str(style.font.color.rgb), color)
                self.assertEqual(
                    style.paragraph_format.space_before.pt
                    if style.paragraph_format.space_before
                    else 0,
                    before,
                )
                self.assertEqual(
                    style.paragraph_format.space_after.pt
                    if style.paragraph_format.space_after
                    else 0,
                    after,
                )
                self.assertEqual(
                    style.paragraph_format.line_spacing,
                    line_spacing,
                )
        _assert_font_contract(self, document)

    def test_关键结构合约可捕获四类变异(self) -> None:
        from docx.enum.section import WD_SECTION
        from docx.oxml.ns import qn

        document = _build_generated_document()

        original_start_type = document.sections[1].start_type
        document.sections[1].start_type = WD_SECTION.CONTINUOUS
        with self.subTest(mutation="section_start_type"):
            with self.assertRaises(AssertionError):
                _assert_section_start_contract(self, document)
        document.sections[1].start_type = original_start_type
        _assert_section_start_contract(self, document)

        header_run = document.sections[0].header.paragraphs[0].runs[0]
        original_header = header_run.text
        header_run.text = "错误页眉"
        with self.subTest(mutation="header_text"):
            with self.assertRaises(AssertionError):
                _assert_header_footer_contract(self, document)
        header_run.text = original_header
        _assert_header_footer_contract(self, document)

        direct_run = next(
            run
            for paragraph in _iter_document_paragraphs(document)
            for run in paragraph.runs
            if run._element.rPr is not None
            and run._element.rPr.rFonts is not None
        )
        r_fonts = direct_run._element.rPr.rFonts
        original_hansi = r_fonts.get(qn("w:hAnsi"))
        r_fonts.set(qn("w:hAnsi"), "Arial")
        with self.subTest(mutation="font_slot"):
            with self.assertRaises(AssertionError):
                _assert_font_contract(self, document)
        r_fonts.set(qn("w:hAnsi"), original_hansi)
        _assert_font_contract(self, document)

        record_cell = _record_tables(document)[0].rows[1].cells[0]
        original_record = record_cell.text
        record_cell.text = original_record.replace("备注：", "")
        with self.subTest(mutation="record_field"):
            with self.assertRaises(AssertionError):
                _assert_case_form_contract(
                    self,
                    document,
                    self.cases_module.iter_cases(),
                )
        record_cell.text = original_record
        _assert_case_form_contract(
            self,
            document,
            self.cases_module.iter_cases(),
        )


if __name__ == "__main__":
    unittest.main()
