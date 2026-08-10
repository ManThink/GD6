"""生成《GD6 整机功能验收测试用例》Word 文档。"""

from collections import Counter
from pathlib import Path
from typing import Iterable, Sequence

from docx import Document
from docx.document import Document as DocumentType
from docx.enum.section import WD_ORIENT, WD_SECTION
from docx.enum.table import WD_ALIGN_VERTICAL, WD_TABLE_ALIGNMENT
from docx.enum.text import (
    WD_ALIGN_PARAGRAPH,
    WD_BREAK,
    WD_TAB_ALIGNMENT,
)
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.section import Section
from docx.shared import Inches, Pt, RGBColor, Twips
from docx.table import _Cell, _Row, Table

from scripts.gd6_functional_test_cases import MODULES, TestCase, iter_cases


OUTPUT_PATH = Path("docs/GD6整机功能验收测试用例.docx")
PRESET_NAME = "compact_reference_guide"
HEADER_TEMPLATE = "editorial_cover"

COLORS = {
    "blue": "2E74B5",
    "dark_blue": "1F4D78",
    "ink": "0B2545",
    "blue_gray": "E8EEF5",
    "light_gray": "F2F4F7",
    "callout": "F4F6F9",
    "risk": "9B1C1C",
    "muted": "5B6573",
    "white": "FFFFFF",
    "border": "AAB7C4",
}

PORTRAIT_WIDTH_DXA = 9360
LANDSCAPE_WIDTH_DXA = 14112
CASE_STEP_WIDTHS_DXA = (576, 5256, 5256, 3024)
# 本文档的表格均占满可用正文宽度，缩进必须为 0，避免“缩进 + 表宽”越界。
TABLE_INDENT_DXA = 0
BODY_FONT = "Calibri"
EAST_ASIA_FONT = "Microsoft YaHei"


def _rgb(hex_color: str) -> RGBColor:
    return RGBColor.from_string(hex_color)


def _set_rfonts(element, ascii_font: str = BODY_FONT) -> None:
    r_pr = element.get_or_add_rPr()
    r_fonts = r_pr.rFonts
    if r_fonts is None:
        r_fonts = OxmlElement("w:rFonts")
        r_pr.insert(0, r_fonts)
    r_fonts.set(qn("w:ascii"), ascii_font)
    r_fonts.set(qn("w:hAnsi"), ascii_font)
    r_fonts.set(qn("w:eastAsia"), EAST_ASIA_FONT)
    r_fonts.set(qn("w:cs"), ascii_font)


def _format_run(
    run,
    *,
    size: float | None = None,
    bold: bool | None = None,
    italic: bool | None = None,
    color: str | None = None,
) -> None:
    run.font.name = BODY_FONT
    _set_rfonts(run._element)
    if size is not None:
        run.font.size = Pt(size)
    if bold is not None:
        run.bold = bold
    if italic is not None:
        run.italic = italic
    if color is not None:
        run.font.color.rgb = _rgb(color)


def apply_document_styles(document: DocumentType) -> None:
    """应用 compact_reference_guide 的精确样式令牌。"""

    normal = document.styles["Normal"]
    normal.font.name = BODY_FONT
    normal.font.size = Pt(11)
    _set_rfonts(normal._element)
    normal.paragraph_format.space_before = Pt(0)
    normal.paragraph_format.space_after = Pt(6)
    normal.paragraph_format.line_spacing = 1.25

    heading_tokens = {
        "Heading 1": (16, COLORS["blue"], 18, 10),
        "Heading 2": (13, COLORS["blue"], 14, 7),
        "Heading 3": (12, COLORS["dark_blue"], 10, 5),
    }
    for style_name, (size, color, before, after) in heading_tokens.items():
        style = document.styles[style_name]
        style.font.name = BODY_FONT
        style.font.size = Pt(size)
        style.font.bold = True
        style.font.color.rgb = _rgb(color)
        _set_rfonts(style._element)
        style.paragraph_format.space_before = Pt(before)
        style.paragraph_format.space_after = Pt(after)
        style.paragraph_format.line_spacing = 1.0
        style.paragraph_format.keep_with_next = True


def configure_portrait_section(section: Section) -> None:
    """设置纵向 Letter 页面。"""

    section.orientation = WD_ORIENT.PORTRAIT
    section.page_width = Inches(8.5)
    section.page_height = Inches(11)
    section.top_margin = Inches(1)
    section.right_margin = Inches(1)
    section.bottom_margin = Inches(1)
    section.left_margin = Inches(1)
    section.header_distance = Inches(0.492)
    section.footer_distance = Inches(0.492)
    add_running_header_footer(section, "GD6 | 整机功能验收")


def configure_landscape_section(section: Section) -> None:
    """设置横向 Letter 用例页。"""

    section.orientation = WD_ORIENT.LANDSCAPE
    section.page_width = Inches(11)
    section.page_height = Inches(8.5)
    section.top_margin = Inches(0.6)
    section.right_margin = Inches(0.6)
    section.bottom_margin = Inches(0.6)
    section.left_margin = Inches(0.6)
    section.header_distance = Inches(0.35)
    section.footer_distance = Inches(0.35)
    add_running_header_footer(section, "GD6 | 功能验收用例")


def _replace_single_property(parent, tag: str, **attributes: str):
    existing = parent.find(qn(tag))
    if existing is not None:
        parent.remove(existing)
    element = OxmlElement(tag)
    for name, value in attributes.items():
        element.set(qn(f"w:{name}"), value)
    parent.append(element)
    return element


def set_fixed_table_geometry(
    table: Table,
    widths_dxa: Sequence[int],
    indent_dxa: int = TABLE_INDENT_DXA,
) -> None:
    """同步设置表宽、缩进、网格和单元格宽度。"""

    if not widths_dxa or len(table.columns) != len(widths_dxa):
        raise ValueError("表格列数必须与固定宽度数量一致")
    total_width = sum(widths_dxa)
    table.autofit = False
    table.alignment = WD_TABLE_ALIGNMENT.LEFT
    tbl_pr = table._tbl.tblPr
    _replace_single_property(
        tbl_pr, "w:tblW", type="dxa", w=str(total_width)
    )
    _replace_single_property(
        tbl_pr, "w:tblInd", type="dxa", w=str(indent_dxa)
    )
    _replace_single_property(tbl_pr, "w:tblLayout", type="fixed")

    tbl_grid = table._tbl.tblGrid
    for child in list(tbl_grid):
        tbl_grid.remove(child)
    for width in widths_dxa:
        grid_col = OxmlElement("w:gridCol")
        grid_col.set(qn("w:w"), str(width))
        tbl_grid.append(grid_col)

    for column, width in zip(table.columns, widths_dxa):
        column.width = Twips(width)
    for row in table.rows:
        for cell, width in zip(row.cells, widths_dxa):
            cell.width = Twips(width)
            tc_pr = cell._tc.get_or_add_tcPr()
            _replace_single_property(
                tc_pr, "w:tcW", type="dxa", w=str(width)
            )
            set_cell_margins(cell)
            cell.vertical_alignment = WD_ALIGN_VERTICAL.CENTER
        prevent_row_split(row)


def set_cell_margins(
    cell: _Cell,
    top: int = 80,
    bottom: int = 80,
    start: int = 120,
    end: int = 120,
) -> None:
    """设置单元格内部留白，单位为 DXA。"""

    tc_pr = cell._tc.get_or_add_tcPr()
    tc_mar = tc_pr.find(qn("w:tcMar"))
    if tc_mar is None:
        tc_mar = OxmlElement("w:tcMar")
        tc_pr.append(tc_mar)
    for edge, value in (
        ("top", top),
        ("bottom", bottom),
        ("start", start),
        ("end", end),
    ):
        edge_element = tc_mar.find(qn(f"w:{edge}"))
        if edge_element is None:
            edge_element = OxmlElement(f"w:{edge}")
            tc_mar.append(edge_element)
        edge_element.set(qn("w:w"), str(value))
        edge_element.set(qn("w:type"), "dxa")


def repeat_table_header(row: _Row) -> None:
    """将指定行标记为跨页重复表头。"""

    tr_pr = row._tr.get_or_add_trPr()
    if tr_pr.find(qn("w:tblHeader")) is None:
        tbl_header = OxmlElement("w:tblHeader")
        tbl_header.set(qn("w:val"), "true")
        tr_pr.append(tbl_header)


def prevent_row_split(row: _Row) -> None:
    """禁止一行跨页拆分，但不固定行高。"""

    tr_pr = row._tr.get_or_add_trPr()
    if tr_pr.find(qn("w:cantSplit")) is None:
        tr_pr.append(OxmlElement("w:cantSplit"))
    tr_height = tr_pr.find(qn("w:trHeight"))
    if tr_height is not None:
        tr_pr.remove(tr_height)


def add_page_number(paragraph) -> None:
    """插入可由 Word 更新的 PAGE 字段。"""

    begin = OxmlElement("w:fldChar")
    begin.set(qn("w:fldCharType"), "begin")
    instruction = OxmlElement("w:instrText")
    instruction.set(qn("xml:space"), "preserve")
    instruction.text = " PAGE "
    separate = OxmlElement("w:fldChar")
    separate.set(qn("w:fldCharType"), "separate")
    display = OxmlElement("w:t")
    display.text = "1"
    end = OxmlElement("w:fldChar")
    end.set(qn("w:fldCharType"), "end")
    run = paragraph.add_run()
    run._r.extend((begin, instruction, separate, display, end))
    _format_run(run, size=9, color=COLORS["muted"])


def _clear_paragraph(paragraph) -> None:
    for child in list(paragraph._p):
        if child.tag != qn("w:pPr"):
            paragraph._p.remove(child)


def add_running_header_footer(
    section: Section,
    section_label: str,
) -> None:
    """设置安静的运行页眉与右对齐页码。"""

    section.header.is_linked_to_previous = False
    section.footer.is_linked_to_previous = False

    header = section.header.paragraphs[0]
    _clear_paragraph(header)
    header.paragraph_format.space_after = Pt(0)
    header.paragraph_format.tab_stops.add_tab_stop(
        section.page_width - section.left_margin - section.right_margin,
        WD_TAB_ALIGNMENT.RIGHT,
    )
    left = header.add_run(section_label)
    _format_run(left, size=9, bold=True, color=COLORS["dark_blue"])
    right = header.add_run("\t测试规程")
    _format_run(right, size=9, color=COLORS["muted"])

    footer = section.footer.paragraphs[0]
    _clear_paragraph(footer)
    footer.alignment = WD_ALIGN_PARAGRAPH.RIGHT
    footer.paragraph_format.space_before = Pt(0)
    footer.paragraph_format.space_after = Pt(0)
    prefix = footer.add_run("第 ")
    _format_run(prefix, size=9, color=COLORS["muted"])
    add_page_number(footer)
    suffix = footer.add_run(" 页")
    _format_run(suffix, size=9, color=COLORS["muted"])


def _set_cell_shading(cell: _Cell, fill: str) -> None:
    tc_pr = cell._tc.get_or_add_tcPr()
    shading = tc_pr.find(qn("w:shd"))
    if shading is None:
        shading = OxmlElement("w:shd")
        tc_pr.append(shading)
    shading.set(qn("w:fill"), fill)
    shading.set(qn("w:val"), "clear")


def _set_table_borders(table: Table, color: str = COLORS["border"]) -> None:
    tbl_pr = table._tbl.tblPr
    borders = tbl_pr.find(qn("w:tblBorders"))
    if borders is None:
        borders = OxmlElement("w:tblBorders")
        tbl_pr.append(borders)
    for edge in ("top", "left", "bottom", "right", "insideH", "insideV"):
        border = borders.find(qn(f"w:{edge}"))
        if border is None:
            border = OxmlElement(f"w:{edge}")
            borders.append(border)
        border.set(qn("w:val"), "single")
        border.set(qn("w:sz"), "6")
        border.set(qn("w:space"), "0")
        border.set(qn("w:color"), color)


def _prepare_table(
    table: Table,
    widths: Sequence[int],
    *,
    header: bool = False,
) -> None:
    set_fixed_table_geometry(table, widths, TABLE_INDENT_DXA)
    _set_table_borders(table)
    if header and table.rows:
        repeat_table_header(table.rows[0])


def _set_cell_text(
    cell: _Cell,
    text: str,
    *,
    size: float = 9.5,
    bold: bool = False,
    color: str = COLORS["ink"],
    align: WD_ALIGN_PARAGRAPH = WD_ALIGN_PARAGRAPH.LEFT,
    fill: str | None = None,
) -> None:
    cell.text = ""
    paragraph = cell.paragraphs[0]
    paragraph.alignment = align
    paragraph.paragraph_format.space_before = Pt(0)
    paragraph.paragraph_format.space_after = Pt(0)
    paragraph.paragraph_format.line_spacing = 1.15
    run = paragraph.add_run(text)
    _format_run(run, size=size, bold=bold, color=color)
    if fill is not None:
        _set_cell_shading(cell, fill)


def _add_heading(document: DocumentType, text: str, level: int) -> None:
    paragraph = document.add_heading(text, level=level)
    paragraph.paragraph_format.keep_with_next = True


def _add_body(
    document: DocumentType,
    text: str,
    *,
    bold_lead: str | None = None,
) -> None:
    paragraph = document.add_paragraph()
    if bold_lead:
        lead = paragraph.add_run(bold_lead)
        _format_run(lead, bold=True, color=COLORS["ink"])
    run = paragraph.add_run(text)
    _format_run(run, color=COLORS["ink"])


def add_cover(document: DocumentType) -> None:
    """创建 editorial_cover 封面。"""

    section = document.sections[0]
    add_running_header_footer(section, "GD6 | 整机功能验收")

    kicker = document.add_paragraph()
    kicker.alignment = WD_ALIGN_PARAGRAPH.CENTER
    kicker.paragraph_format.space_before = Pt(96)
    kicker.paragraph_format.space_after = Pt(18)
    run = kicker.add_run("FUNCTIONAL ACCEPTANCE TEST")
    _format_run(run, size=10, bold=True, color=COLORS["blue"])

    title = document.add_paragraph()
    title.alignment = WD_ALIGN_PARAGRAPH.CENTER
    title.paragraph_format.space_after = Pt(8)
    run = title.add_run("GD6 整机功能验收测试用例")
    _format_run(run, size=28, bold=True, color=COLORS["ink"])

    subtitle = document.add_paragraph()
    subtitle.alignment = WD_ALIGN_PARAGRAPH.CENTER
    subtitle.paragraph_format.space_after = Pt(28)
    run = subtitle.add_run("ESP32-S3 + SX1302 LoRaWAN 网关")
    _format_run(run, size=14, color=COLORS["dark_blue"])

    metadata = document.add_table(rows=4, cols=2)
    _prepare_table(metadata, (2200, 7160))
    metadata_rows = (
        ("文档版本", "1.0"),
        ("适用固件", "执行时填写：________________________"),
        ("部署区域", "执行时填写：________________________"),
        ("编制日期", "2026-07-29"),
    )
    for row, (label, value) in zip(metadata.rows, metadata_rows):
        _set_cell_text(
            row.cells[0],
            label,
            bold=True,
            fill=COLORS["blue_gray"],
        )
        _set_cell_text(row.cells[1], value)

    sign_title = document.add_paragraph()
    sign_title.paragraph_format.space_before = Pt(42)
    sign_title.paragraph_format.space_after = Pt(6)
    sign_run = sign_title.add_run("文件签署")
    _format_run(sign_run, size=10, bold=True, color=COLORS["dark_blue"])

    signatures = document.add_table(rows=2, cols=3)
    _prepare_table(signatures, (3120, 3120, 3120))
    for cell, label in zip(
        signatures.rows[0].cells,
        ("编制", "测试", "审核"),
    ):
        _set_cell_text(
            cell,
            label,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    for cell in signatures.rows[1].cells:
        _set_cell_text(
            cell,
            "签字：________________\n日期：________________",
            size=9,
        )

    document.add_paragraph().add_run().add_break(WD_BREAK.PAGE)


def _add_label_value_table(
    document: DocumentType,
    rows: Iterable[tuple[str, str]],
) -> Table:
    row_values = tuple(rows)
    table = document.add_table(rows=len(row_values), cols=2)
    _prepare_table(table, (1800, 7560))
    for row, (label, value) in zip(table.rows, row_values):
        _set_cell_text(
            row.cells[0],
            label,
            bold=True,
            fill=COLORS["blue_gray"],
        )
        _set_cell_text(row.cells[1], value)
    return table


def add_front_matter(document: DocumentType) -> None:
    """创建测试说明、环境、配置与覆盖汇总。"""

    _add_heading(document, "1. 测试说明", 1)
    _add_heading(document, "1.1 测试目的与范围", 2)
    _add_body(
        document,
        "本规程用于 GD6 整机出厂及项目交付验收，覆盖启动、网络、"
        "LoRaWAN、Web、远程管理、升级、恢复与异常耐久能力。"
        "烧录工具自身的独立功能验证不在范围内，但完整镜像烧录结果属于验收内容。",
    )

    _add_heading(document, "1.2 优先级与验收判定", 2)
    priority_table = document.add_table(rows=3, cols=3)
    _prepare_table(priority_table, (1200, 3260, 4900), header=True)
    for cell, text in zip(priority_table.rows[0].cells, ("等级", "定义", "判定")):
        _set_cell_text(
            cell,
            text,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    rows = (
        ("P0", "核心功能或安全恢复路径", "P0 用例通过率必须为 100%"),
        ("P1", "重要功能、易用性与耐久性", "P1 用例通过率必须不低于 95%"),
    )
    for row, values in zip(priority_table.rows[1:], rows):
        for index, value in enumerate(values):
            _set_cell_text(
                row.cells[index],
                value,
                bold=index == 0,
                color=COLORS["risk"] if value == "P0" else COLORS["ink"],
                align=(
                    WD_ALIGN_PARAGRAPH.CENTER
                    if index == 0
                    else WD_ALIGN_PARAGRAPH.LEFT
                ),
            )
    _add_body(
        document,
        "存在未关闭的 P0 失败、阻塞项或关键缺陷时，整机判定为不通过。"
        "P1 达标且无关键缺陷时可判定通过；偏差必须在汇总页记录。",
        bold_lead="验收规则：",
    )

    _add_heading(document, "2. 测试环境与设备", 1)
    environment = document.add_table(rows=8, cols=3)
    _prepare_table(environment, (2100, 3660, 3600), header=True)
    for cell, text in zip(
        environment.rows[0].cells,
        ("类别", "必备资源", "执行记录"),
    ):
        _set_cell_text(
            cell,
            text,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    environment_rows = (
        ("被测设备", "GD6 样机、稳定电源、串口线", "编号/版本：________________"),
        ("LoRa", "LoRa 节点、天线、目标区域 LNS", "区域/频点：________________"),
        ("以太网", "DHCP 与静态网络、可控交换机", "网段：____________________"),
        ("Wi-Fi", "2.4 GHz AP 与测试终端", "SSID：_____________________"),
        ("蜂窝", "有效 SIM、4G 网络与天线", "运营商/APN：_______________"),
        ("服务", "UDP LNS、BasicStation LNS、MQTT Broker", "地址：_____________________"),
        ("升级", "有效、无效、截断及超大 OTA 镜像", "校验值：___________________"),
    )
    for row, values in zip(environment.rows[1:], environment_rows):
        for index, value in enumerate(values):
            _set_cell_text(row.cells[index], value, bold=index == 0)

    _add_heading(document, "3. 标准配置记录", 1)
    config = document.add_table(rows=7, cols=4)
    _prepare_table(config, (1600, 3080, 1600, 3080), header=True)
    for cell, text in zip(
        config.rows[0].cells,
        ("项目", "基准值", "项目", "基准值"),
    ):
        _set_cell_text(
            cell,
            text,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    config_rows = (
        ("样机编号", "________________", "固件版本", "________________"),
        ("GatewayID", "________________", "部署区域", "________________"),
        ("Ethernet", "DHCP / 静态：____", "Wi-Fi STA", "SSID：___________"),
        ("Soft-AP", "GD6-{大写 GatewayID}", "Soft-AP 地址", "192.168.4.1"),
        ("4G", "APN：____________", "首选链路", "________________"),
        ("转发模式", "PKTFWD / Station", "服务地址", "________________"),
    )
    for row, values in zip(config.rows[1:], config_rows):
        for index, value in enumerate(values):
            _set_cell_text(row.cells[index], value, bold=index in (0, 2))

    _add_heading(document, "4. 执行顺序与安全提示", 1)
    sequence = document.add_table(rows=6, cols=3)
    _prepare_table(sequence, (800, 3420, 5140), header=True)
    for cell, text in zip(sequence.rows[0].cells, ("阶段", "建议模块", "控制要求")):
        _set_cell_text(
            cell,
            text,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    sequence_rows = (
        ("1", "BOOT、IND、AUTH", "建立干净基线并记录样机身份。"),
        ("2", "ETH、WIFI、CELL、ROUTE、TIME", "逐链路验证并保留恢复入口。"),
        ("3", "LORA、PKTFWD、STATION、BRIDGE、REMOTE", "保存服务器侧日志作为交叉证据。"),
        ("4", "WEB、LOG、FS、OTA", "执行上传前记录分区、文件与版本状态。"),
        ("5", "RESET、FAULT", "最后执行破坏性、断网、断电和长稳测试。"),
    )
    for row, values in zip(sequence.rows[1:], sequence_rows):
        for index, value in enumerate(values):
            _set_cell_text(
                row.cells[index],
                value,
                bold=index == 0,
                align=(
                    WD_ALIGN_PARAGRAPH.CENTER
                    if index == 0
                    else WD_ALIGN_PARAGRAPH.LEFT
                ),
            )
    _add_body(
        document,
        "恢复出厂、OTA、文件系统填充、断电及网络扰动可能改变设备状态。"
        "执行前须备份配置、确认镜像及供电安全，并在完成后按汇总页恢复设备。",
        bold_lead="破坏性测试提示：",
    )

    _add_heading(document, "5. 覆盖汇总", 1)
    coverage = document.add_table(rows=len(MODULES) + 2, cols=5)
    _prepare_table(coverage, (1200, 4560, 900, 900, 1800), header=True)
    for cell, text in zip(
        coverage.rows[0].cells,
        ("模块", "功能范围", "P0", "P1", "合计"),
    ):
        _set_cell_text(
            cell,
            text,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    total_priority = Counter()
    for row, module in zip(coverage.rows[1:-1], MODULES):
        counts = Counter(case.priority for case in module.cases)
        total_priority.update(counts)
        values = (
            module.code,
            module.title,
            str(counts["P0"]),
            str(counts["P1"]),
            str(len(module.cases)),
        )
        for index, value in enumerate(values):
            _set_cell_text(
                row.cells[index],
                value,
                bold=index == 0,
                align=(
                    WD_ALIGN_PARAGRAPH.LEFT
                    if index == 1
                    else WD_ALIGN_PARAGRAPH.CENTER
                ),
            )
    totals = (
        "TOTAL",
        "19 个功能模块",
        str(total_priority["P0"]),
        str(total_priority["P1"]),
        str(sum(total_priority.values())),
    )
    for index, value in enumerate(totals):
        _set_cell_text(
            coverage.rows[-1].cells[index],
            value,
            bold=True,
            align=(
                WD_ALIGN_PARAGRAPH.LEFT
                if index == 1
                else WD_ALIGN_PARAGRAPH.CENTER
            ),
            fill=COLORS["light_gray"],
        )


def _add_case_title(document: DocumentType, case: TestCase) -> None:
    title_table = document.add_table(rows=1, cols=3)
    _prepare_table(title_table, (2520, 9696, 1896))
    _set_cell_text(
        title_table.cell(0, 0),
        case.case_id,
        size=10,
        bold=True,
        color=COLORS["white"],
        align=WD_ALIGN_PARAGRAPH.CENTER,
        fill=COLORS["dark_blue"],
    )
    _set_cell_text(
        title_table.cell(0, 1),
        case.title,
        size=10.5,
        bold=True,
        fill=COLORS["blue_gray"],
    )
    _set_cell_text(
        title_table.cell(0, 2),
        case.priority,
        size=10,
        bold=True,
        color=COLORS["risk"] if case.priority == "P0" else COLORS["blue"],
        align=WD_ALIGN_PARAGRAPH.CENTER,
        fill=COLORS["light_gray"],
    )


def _add_case_metadata(document: DocumentType, case: TestCase) -> None:
    metadata = document.add_table(rows=4, cols=2)
    _prepare_table(metadata, (1900, 12212))
    rows = (
        ("测试目的", case.objective),
        ("前置条件", "；".join(case.preconditions)),
        ("测试数据", "；".join(case.test_data)),
        ("证据要求", case.evidence),
    )
    for row, (label, value) in zip(metadata.rows, rows):
        _set_cell_text(
            row.cells[0],
            label,
            size=9,
            bold=True,
            fill=COLORS["light_gray"],
        )
        _set_cell_text(row.cells[1], value, size=9)


def _add_case_steps(document: DocumentType, case: TestCase) -> None:
    steps = document.add_table(rows=len(case.steps) + 1, cols=4)
    _prepare_table(steps, CASE_STEP_WIDTHS_DXA, header=True)
    for cell, text in zip(
        steps.rows[0].cells,
        ("序号", "操作步骤", "预期结果", "实际结果"),
    ):
        _set_cell_text(
            cell,
            text,
            size=9,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    for index, (row, step) in enumerate(zip(steps.rows[1:], case.steps), 1):
        values = (
            str(index),
            step.action,
            step.expected,
            "记录：________________________________",
        )
        for column, value in enumerate(values):
            _set_cell_text(
                row.cells[column],
                value,
                size=9,
                align=(
                    WD_ALIGN_PARAGRAPH.CENTER
                    if column == 0
                    else WD_ALIGN_PARAGRAPH.LEFT
                ),
            )


def _add_case_record(document: DocumentType) -> None:
    record = document.add_table(rows=2, cols=1)
    _prepare_table(record, (LANDSCAPE_WIDTH_DXA,))
    _set_cell_text(
        record.cell(0, 0),
        "结论：□ 通过    □ 失败    □ 阻塞    □ 未测"
        "        测试人：________________"
        "        日期：________________",
        size=9,
        bold=True,
        fill=COLORS["callout"],
    )
    _set_cell_text(
        record.cell(1, 0),
        "缺陷编号：____________________________"
        "        备注：____________________________________________________________",
        size=9,
    )
    spacer = document.add_paragraph()
    spacer.paragraph_format.space_before = Pt(0)
    spacer.paragraph_format.space_after = Pt(8)


def add_case_modules(document: DocumentType) -> None:
    """按模块生成横向、可打印填写的 100 条用例。"""

    for module_index, module in enumerate(MODULES):
        if module_index:
            document.add_paragraph().add_run().add_break(WD_BREAK.PAGE)
        _add_heading(
            document,
            f"{module.code}  {module.title}",
            1,
        )
        intro = document.add_paragraph()
        intro.paragraph_format.space_after = Pt(8)
        run = intro.add_run(
            f"本模块共 {len(module.cases)} 条用例。"
            "执行时逐步记录实际结果，并将证据文件与缺陷编号关联。"
        )
        _format_run(run, size=9.5, color=COLORS["muted"])
        for case_index, case in enumerate(module.cases):
            if case_index:
                document.add_paragraph().add_run().add_break(WD_BREAK.PAGE)
            _add_case_title(document, case)
            _add_case_metadata(document, case)
            _add_case_steps(document, case)
            _add_case_record(document)


def add_acceptance_summary(document: DocumentType) -> None:
    """创建最终验收统计、缺陷、恢复与签字页面。"""

    _add_heading(document, "GD6 整机功能验收汇总", 1)
    _add_body(
        document,
        "完成全部测试后填写本页。统计结果必须可追溯到用例记录和缺陷证据。",
    )

    summary = document.add_table(rows=len(MODULES) + 2, cols=8)
    summary_widths = (1700, 700, 700, 700, 1390, 1390, 1390, 1390)
    _prepare_table(summary, summary_widths, header=True)
    for cell, text in zip(
        summary.rows[0].cells,
        ("模块", "P0", "P1", "合计", "通过", "失败", "阻塞", "未测"),
    ):
        _set_cell_text(
            cell,
            text,
            size=8.5,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    total_priority = Counter()
    for row, module in zip(summary.rows[1:-1], MODULES):
        counts = Counter(case.priority for case in module.cases)
        total_priority.update(counts)
        values = (
            module.code,
            str(counts["P0"]),
            str(counts["P1"]),
            str(len(module.cases)),
            "____",
            "____",
            "____",
            "____",
        )
        for index, value in enumerate(values):
            _set_cell_text(
                row.cells[index],
                value,
                size=8.5,
                bold=index == 0,
                align=WD_ALIGN_PARAGRAPH.CENTER,
            )
    totals = (
        "总计",
        str(total_priority["P0"]),
        str(total_priority["P1"]),
        "100",
        "____",
        "____",
        "____",
        "____",
    )
    for index, value in enumerate(totals):
        _set_cell_text(
            summary.rows[-1].cells[index],
            value,
            size=8.5,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["light_gray"],
        )

    _add_heading(document, "验收指标", 2)
    metrics = document.add_table(rows=2, cols=4)
    _prepare_table(metrics, (2340, 2340, 2340, 2340), header=True)
    for cell, text in zip(
        metrics.rows[0].cells,
        ("P0 通过率", "P1 通过率", "关键缺陷数", "总用例数"),
    ):
        _set_cell_text(
            cell,
            text,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    for cell, text in zip(
        metrics.rows[1].cells,
        ("________ %", "________ %", "________ 个", "100"),
    ):
        _set_cell_text(
            cell,
            text,
            align=WD_ALIGN_PARAGRAPH.CENTER,
        )

    _add_heading(document, "失败与遗留缺陷清单", 2)
    defects = document.add_table(rows=6, cols=4)
    _prepare_table(defects, (1600, 1900, 3460, 2400), header=True)
    for cell, text in zip(
        defects.rows[0].cells,
        ("用例编号", "缺陷编号/等级", "问题与影响", "处理状态/计划"),
    ):
        _set_cell_text(
            cell,
            text,
            size=9,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    for row in defects.rows[1:]:
        for cell in row.cells:
            _set_cell_text(cell, "________________________________", size=8.5)

    _add_heading(document, "设备最终恢复状态", 2)
    restoration = document.add_table(rows=7, cols=3)
    _prepare_table(restoration, (900, 5160, 3300), header=True)
    for cell, text in zip(
        restoration.rows[0].cells,
        ("状态", "检查项目", "执行记录"),
    ):
        _set_cell_text(
            cell,
            text,
            size=9,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    restore_items = (
        "删除 FS 填充文件并确认 SPIFFS 正常挂载",
        "恢复项目网络、路由、区域及 GatewayID 配置",
        "恢复 Packet Forwarder/BasicStation 与 MQTT 配置",
        "确认 OTA 运行槽及固件版本为交付版本",
        "确认登录密码、Soft-AP 与远程管理策略符合交付要求",
        "完成 Web、LoRa 上下行和网络最终冒烟测试",
    )
    for row, item in zip(restoration.rows[1:], restore_items):
        _set_cell_text(
            row.cells[0],
            "□",
            size=11,
            align=WD_ALIGN_PARAGRAPH.CENTER,
        )
        _set_cell_text(row.cells[1], item, size=9)
        _set_cell_text(row.cells[2], "________________________", size=9)

    _add_heading(document, "最终结论与签署", 2)
    conclusion = _add_label_value_table(
        document,
        (
            ("验收结论", "□ 通过    □ 有条件通过    □ 不通过"),
            ("判定说明", "____________________________________________________________"),
        ),
    )
    for row in conclusion.rows:
        for cell in row.cells:
            for run in cell.paragraphs[0].runs:
                _format_run(run, size=9.5)

    signatures = document.add_table(rows=2, cols=3)
    _prepare_table(signatures, (3120, 3120, 3120))
    for cell, text in zip(
        signatures.rows[0].cells,
        ("测试", "复核", "批准"),
    ):
        _set_cell_text(
            cell,
            text,
            bold=True,
            align=WD_ALIGN_PARAGRAPH.CENTER,
            fill=COLORS["blue_gray"],
        )
    for cell in signatures.rows[1].cells:
        _set_cell_text(
            cell,
            "签字：________________\n日期：________________",
            size=9,
        )


def build_document(output_path: Path = OUTPUT_PATH) -> None:
    """构建并保存正式验收测试 DOCX。"""

    document = Document()
    document.core_properties.title = "GD6 整机功能验收测试用例"
    document.core_properties.subject = "GD6 整机出厂及项目交付功能验收"
    document.core_properties.author = "GD6 项目组"
    document.core_properties.comments = (
        f"设计预设：{PRESET_NAME}；封面模板：{HEADER_TEMPLATE}"
    )
    apply_document_styles(document)
    configure_portrait_section(document.sections[0])
    add_cover(document)
    add_front_matter(document)
    case_section = document.add_section(WD_SECTION.NEW_PAGE)
    configure_landscape_section(case_section)
    add_case_modules(document)
    summary_section = document.add_section(WD_SECTION.NEW_PAGE)
    configure_portrait_section(summary_section)
    add_acceptance_summary(document)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    document.save(output_path)


if __name__ == "__main__":
    build_document()
