#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""一键按 LoRaWAN 区域标准构建固件与 SPIFFS 镜像。

工作原理
--------
应用代码本身与频段无关；区域差异全部在 ``global_conf.json``
（SPIFFS + 固件内嵌的恢复出厂默认）。本脚本对每个目标区域：

1. 把 ``data/regions/<REGION>.json`` 覆盖为 ``data/global_conf.json``
2. 调用 PlatformIO 构建固件（会把 conf 嵌入固件）与 ``buildfs``
3. 把产物按类型写到 ``dist/<type>/``（firmware / spiffs / full 等），
   文件名带版本与区域前缀，同类型各区域集中在同一目录，方便一并上传
4. 全部结束后恢复原先的 ``data/global_conf.json``

用法
----
::

    # 列出可用区域
    python scripts/build_regions.py --list

    # 构建全部区域
    python scripts/build_regions.py

    # 只构建指定区域
    python scripts/build_regions.py EU868 US915

    # 仅生成 SPIFFS（不重编固件；适合 conf 调试）
    python scripts/build_regions.py --fs-only AS923

    # 把某区域设为日常开发默认（改 data/global_conf.json）
    python scripts/build_regions.py --activate AS923

    # 产物目录 / PlatformIO 环境名
    python scripts/build_regions.py -o release -e esp32-s3-devkitc-1 EU868
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

# 仓库根目录（scripts/ 的上一级）
ROOT = Path(__file__).resolve().parent.parent
REGIONS_DIR = ROOT / "data" / "regions"
ACTIVE_CONF = ROOT / "data" / "global_conf.json"
VERSION_FILE = ROOT / "version.txt"
DEFAULT_ENV = "esp32-s3-devkitc-1"
DEFAULT_OUT = "dist"

# 构建期 PlatformIO 产物路径（相对 .pio/build/<env>/）
PIO_ARTIFACTS = {
    "firmware": "firmware.bin",
    "spiffs": "spiffs.bin",
    "bootloader": "bootloader.bin",
    "partitions": "partitions.bin",
    "otadata": "ota_data_initial.bin",
    "partition_table": "partition_table/partition-table.bin",
}

# 产物按类型分目录（不再按区域分子目录）
ARTIFACT_DIRS = {
    "firmware": "firmware",
    "spiffs": "spiffs",
    "bootloader": "bootloader",
    "partition_table": "partition-table",
    "partitions": "partition-table",
    "otadata": "otadata",
    "full": "full",
    "global_conf": "global_conf",
    "build_info": "build_info",
}

FLASH_SIZE_BYTES = 8 * 1024 * 1024
FULL_IMAGE_LAYOUT = (
    ("bootloader", "bootloader", 0x0),
    ("partition-table", "partition_table", 0x8000),
    ("otadata", "otadata", 0xF000),
    ("firmware", "firmware", 0x20000),
    ("spiffs", "spiffs", 0x5A0000),
)


def list_regions() -> list[str]:
    """扫描 data/regions/*.json，返回排序后的区域名。"""
    if not REGIONS_DIR.is_dir():
        return []
    names = []
    for p in REGIONS_DIR.glob("*.json"):
        names.append(p.stem)
    return sorted(names, key=str.upper)


def read_version() -> str:
    if VERSION_FILE.is_file():
        v = VERSION_FILE.read_text(encoding="utf-8").strip()
        if v:
            return v
    return "0.0.0"


def validate_region_json(path: Path) -> None:
    """基本校验：合法 JSON，且含 SX130x_conf / gateway_conf.region。"""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as e:
        raise SystemExit("区域配置 JSON 无效: %s\n  %s" % (path, e)) from e
    if not isinstance(data, dict):
        raise SystemExit("区域配置根节点必须是对象: %s" % path)
    if "SX130x_conf" not in data:
        raise SystemExit("缺少 SX130x_conf: %s" % path)
    gw = data.get("gateway_conf") or {}
    if not isinstance(gw, dict) or not gw.get("region"):
        raise SystemExit("缺少 gateway_conf.region: %s" % path)


def find_pio() -> list[str]:
    """返回可执行的 pio 命令前缀（优先 PATH，其次 platformio 模块）。"""
    for cmd in ("pio", "platformio"):
        if shutil.which(cmd):
            return [cmd]
    # 兜底：python -m platformio
    return [sys.executable, "-m", "platformio"]


def run_pio(pio: list[str], env: str, targets: list[str], cwd: Path) -> None:
    cmd = pio + ["run", "-e", env]
    for t in targets:
        cmd.extend(["-t", t])
    print(">>", " ".join(cmd), flush=True)
    r = subprocess.run(cmd, cwd=str(cwd))
    if r.returncode != 0:
        raise SystemExit("PlatformIO 构建失败 (exit %d)" % r.returncode)


def copy_if_exists(src: Path, dst: Path) -> bool:
    if not src.is_file():
        return False
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)
    return True


def merge_full_image(parts, output: Path, image_size: int = FLASH_SIZE_BYTES) -> None:
    output.unlink(missing_ok=True)
    loaded = []
    for label, path, offset in parts:
        if not path.is_file():
            raise SystemExit("瀹屾暣闀滃儚缂哄皯 %s: %s" % (label, path))
        data = path.read_bytes()
        end = offset + len(data)
        if offset < 0 or end > image_size:
            raise SystemExit("瀹屾暣闀滃儚 %s 瓒婄晫: 0x%x..0x%x" % (label, offset, end))
        loaded.append((label, offset, end, data))
    ordered = sorted(loaded, key=lambda item: item[1])
    for previous, current in zip(ordered, ordered[1:]):
        if current[1] < previous[2]:
            raise SystemExit("瀹屾暣闀滃儚鍒嗗尯閲嶅彔: %s / %s" % (previous[0], current[0]))
    image = bytearray(b"\xff") * image_size
    for _, offset, end, data in loaded:
        image[offset:end] = data
    temp = output.with_suffix(output.suffix + ".tmp")
    try:
        temp.write_bytes(image)
        temp.replace(output)
    finally:
        temp.unlink(missing_ok=True)


def _artifact_path(out_root: Path, kind: str, name: str) -> Path:
    return out_root / ARTIFACT_DIRS[kind] / name


def _rel_to_root(path: Path, out_root: Path) -> str:
    return path.relative_to(out_root).as_posix()


def _remove_legacy_region_artifacts(out_root: Path, region: str, prefix: str) -> None:
    """清掉旧版 ``dist/<REGION>/`` 残留，避免和按类型分目录的产物并存。"""
    legacy = out_root / region
    if not legacy.is_dir():
        return
    leftovers = (
        "%s-firmware.bin" % prefix,
        "%s-bootloader.bin" % prefix,
        "%s-partition-table.bin" % prefix,
        "%s-partitions.bin" % prefix,
        "%s-otadata.bin" % prefix,
        "%s-spiffs.bin" % prefix,
        "%s-global_conf.json" % prefix,
        "%s-full.bin" % prefix,
        "build_info.json",
    )
    for name in leftovers:
        (legacy / name).unlink(missing_ok=True)
    try:
        next(legacy.iterdir())
    except StopIteration:
        legacy.rmdir()


def collect_artifacts(
    env: str,
    region: str,
    version: str,
    out_root: Path,
    fs_only: bool,
) -> list[str]:
    """从 .pio/build/<env>/ 收集产物到 out_root/<type>/，返回相对路径列表。"""
    build_dir = ROOT / ".pio" / "build" / env
    prefix = "GD6-%s-%s" % (version, region)
    _remove_legacy_region_artifacts(out_root, region, prefix)
    copied: list[str] = []
    copied_outputs: dict[str, Path] = {}

    mapping = []
    if not fs_only:
        mapping.append(("firmware", PIO_ARTIFACTS["firmware"], "%s-firmware.bin" % prefix))
        # 整片初烧辅助镜像（可选，有则拷）
        mapping.append(("bootloader", PIO_ARTIFACTS["bootloader"], "%s-bootloader.bin" % prefix))
        mapping.append(("partition_table", PIO_ARTIFACTS["partition_table"], "%s-partition-table.bin" % prefix))
        mapping.append(("partitions", PIO_ARTIFACTS["partitions"], "%s-partitions.bin" % prefix))
        mapping.append(("otadata", PIO_ARTIFACTS["otadata"], "%s-otadata.bin" % prefix))
    mapping.append(("spiffs", PIO_ARTIFACTS["spiffs"], "%s-spiffs.bin" % prefix))

    for kind, rel, name in mapping:
        src = build_dir / rel
        # partitions.bin 有时在根目录，partition-table 在子目录
        if not src.is_file() and rel == PIO_ARTIFACTS["partition_table"]:
            alt = build_dir / "partitions.bin"
            if alt.is_file():
                src = alt
        output = _artifact_path(out_root, kind, name)
        copied_outputs[kind] = output
        output.unlink(missing_ok=True)
        if copy_if_exists(src, output):
            copied.append(_rel_to_root(output, out_root))
        elif name.endswith("-firmware.bin") or name.endswith("-spiffs.bin"):
            print("WARNING: 缺少产物 %s" % src, flush=True)

    # 同步一份本区域 conf，方便核对
    conf_path = _artifact_path(out_root, "global_conf", "%s-global_conf.json" % prefix)
    conf_path.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ACTIVE_CONF, conf_path)
    copied.append(_rel_to_root(conf_path, out_root))

    full_rel = None
    if not fs_only:
        parts = [
            (label, copied_outputs[kind], offset)
            for label, kind, offset in FULL_IMAGE_LAYOUT
        ]
        full_path = _artifact_path(out_root, "full", "%s-full.bin" % prefix)
        full_path.parent.mkdir(parents=True, exist_ok=True)
        merge_full_image(parts, full_path)
        full_rel = _rel_to_root(full_path, out_root)
        copied.append(full_rel)

    # 构建元数据
    meta = {
        "region": region,
        "version": version,
        "env": env,
        "built_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "files": copied,
        "flash_size": "8MB",
        "full_image": full_rel,
        "flash_offsets": {
            "bootloader": "0x0",
            "partition-table": "0x8000",
            "otadata": "0xf000",
            "firmware": "0x20000",
            "spiffs": "0x5A0000",
        },
    }
    meta_path = _artifact_path(out_root, "build_info", "%s-build_info.json" % prefix)
    meta_path.parent.mkdir(parents=True, exist_ok=True)
    meta_path.write_text(
        json.dumps(meta, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )
    copied.append(_rel_to_root(meta_path, out_root))
    return copied


def activate_region(region: str) -> None:
    src = REGIONS_DIR / ("%s.json" % region)
    if not src.is_file():
        raise SystemExit("未知区域: %s（可用: %s）" % (region, ", ".join(list_regions())))
    validate_region_json(src)
    shutil.copy2(src, ACTIVE_CONF)
    print("已激活区域 %s → data/global_conf.json" % region)


def build_one(
    region: str,
    pio: list[str],
    env: str,
    out_root: Path,
    fs_only: bool,
    version: str,
) -> None:
    src = REGIONS_DIR / ("%s.json" % region)
    if not src.is_file():
        raise SystemExit("未知区域: %s" % region)
    validate_region_json(src)

    print("\n======== 构建区域 %s ========" % region, flush=True)
    shutil.copy2(src, ACTIVE_CONF)
    print("已切换 data/global_conf.json ← regions/%s.json" % region, flush=True)

    if fs_only:
        run_pio(pio, env, ["buildfs"], ROOT)
    else:
        # 先完整构建固件（含 embed），再 buildfs
        run_pio(pio, env, [], ROOT)
        run_pio(pio, env, ["buildfs"], ROOT)

    copied = collect_artifacts(env, region, version, out_root, fs_only)
    print("产物 → %s" % out_root)
    for name in copied:
        print("  - %s" % name)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="按 LoRaWAN 区域一键构建 GD6 固件与 SPIFFS 镜像",
    )
    parser.add_argument(
        "regions",
        nargs="*",
        help="要构建的区域（默认全部）。例如 EU868 US915",
    )
    parser.add_argument(
        "--list",
        action="store_true",
        help="列出 data/regions/ 下可用区域后退出",
    )
    parser.add_argument(
        "--activate",
        metavar="REGION",
        help="仅把指定区域写入 data/global_conf.json（不构建）",
    )
    parser.add_argument(
        "--fs-only",
        action="store_true",
        help="只构建 SPIFFS（spiffs.bin），不重编固件",
    )
    parser.add_argument(
        "-e",
        "--env",
        default=DEFAULT_ENV,
        help="PlatformIO 环境名（默认 %s）" % DEFAULT_ENV,
    )
    parser.add_argument(
        "-o",
        "--output",
        default=DEFAULT_OUT,
        help="产物根目录（默认 %s；其下按类型分子目录）" % DEFAULT_OUT,
    )
    args = parser.parse_args(argv)

    available = list_regions()
    if not available:
        print("错误: 未找到 data/regions/*.json", file=sys.stderr)
        return 1

    if args.list:
        print("可用区域:")
        for r in available:
            conf = REGIONS_DIR / ("%s.json" % r)
            try:
                data = json.loads(conf.read_text(encoding="utf-8"))
                region_tag = (data.get("gateway_conf") or {}).get("region", "?")
                r0 = ((data.get("SX130x_conf") or {}).get("radio_0") or {}).get("freq")
                r1 = ((data.get("SX130x_conf") or {}).get("radio_1") or {}).get("freq")
                print("  %-8s  gateway_conf.region=%-8s  radio0=%s  radio1=%s"
                      % (r, region_tag, r0, r1))
            except Exception:
                print("  %s" % r)
        return 0

    if args.activate:
        activate_region(args.activate)
        return 0

    # 解析目标区域（大小写不敏感）
    if args.regions:
        wanted = []
        for r in args.regions:
            match = next((a for a in available if a.upper() == r.upper()), None)
            if not match:
                print("错误: 未知区域 %r\n可用: %s" % (r, ", ".join(available)),
                      file=sys.stderr)
                return 1
            wanted.append(match)
    else:
        wanted = available

    version = read_version()
    out_root = (ROOT / args.output).resolve()
    pio = find_pio()
    print("版本: %s" % version)
    print("区域: %s" % ", ".join(wanted))
    print("产物: %s" % out_root)
    print("pio:  %s" % " ".join(pio))

    # 备份当前 active conf，构建后还原
    backup: bytes | None = None
    if ACTIVE_CONF.is_file():
        backup = ACTIVE_CONF.read_bytes()

    failed: list[str] = []
    try:
        for region in wanted:
            try:
                build_one(region, pio, args.env, out_root, args.fs_only, version)
            except SystemExit as e:
                # 单区失败不中断其它区（记录后继续）
                print("ERROR [%s]: %s" % (region, e), file=sys.stderr)
                failed.append(region)
    finally:
        if backup is not None:
            ACTIVE_CONF.write_bytes(backup)
            print("\n已恢复 data/global_conf.json（构建前内容）", flush=True)

    # 汇总
    print("\n======== 完成 ========")
    print("成功: %d  失败: %d" % (len(wanted) - len(failed), len(failed)))
    if failed:
        print("失败区域: %s" % ", ".join(failed))
        return 1
    print("镜像目录: %s（按类型分目录）" % out_root)
    return 0


if __name__ == "__main__":
    sys.exit(main())
