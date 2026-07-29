"""按 version.txt 与 CMake 缓存版本差异触发 ESP-IDF 重新配置。"""

from dataclasses import dataclass
import json
from pathlib import Path


class VersionSyncError(RuntimeError):
    """版本同步无法安全继续时抛出。"""


@dataclass(frozen=True)
class SyncResult:
    invalidated: bool
    current_version: str
    cached_version: str | None
    cache_path: Path


def read_project_version(version_file: Path) -> str:
    try:
        version = version_file.read_text(encoding="utf-8").strip()
    except OSError as exc:
        raise VersionSyncError(
            f"无法读取 version.txt：{version_file}：{exc}"
        ) from exc
    if not version:
        raise VersionSyncError(f"version.txt 为空：{version_file}")
    return version


def read_cached_version(project_description: Path) -> str | None:
    try:
        payload = json.loads(project_description.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError):
        return None
    if not isinstance(payload, dict):
        return None
    version = payload.get("project_version")
    if not isinstance(version, str) or not version.strip():
        return None
    return version.strip()


def invalidate_stale_cmake(project_dir: Path, build_dir: Path) -> SyncResult:
    project_dir = Path(project_dir)
    build_dir = Path(build_dir)
    current_version = read_project_version(project_dir / "version.txt")
    cache_path = build_dir / "CMakeCache.txt"
    project_description = build_dir / "project_description.json"

    if not cache_path.is_file():
        return SyncResult(False, current_version, None, cache_path)

    cached_version = read_cached_version(project_description)
    if cached_version == current_version:
        return SyncResult(False, current_version, cached_version, cache_path)

    try:
        cache_path.unlink()
    except OSError as exc:
        raise VersionSyncError(
            f"无法删除过期 CMake 缓存：{cache_path}：{exc}"
        ) from exc
    return SyncResult(True, current_version, cached_version, cache_path)
