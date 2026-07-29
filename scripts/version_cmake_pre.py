# PlatformIO pre-script：在 framework 读取旧 code model 前同步固件版本。
Import("env")

import sys
from pathlib import Path


PROJECT_DIR = Path(env.subst("$PROJECT_DIR"))
SCRIPT_DIR = str(PROJECT_DIR / "scripts")
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

from version_cmake_sync import VersionSyncError, invalidate_stale_cmake


try:
    result = invalidate_stale_cmake(
        PROJECT_DIR,
        Path(env.subst("$BUILD_DIR")),
    )
except VersionSyncError as exc:
    print(f"version_cmake_pre: ERROR {exc}")
    env.Exit(1)
else:
    if result.invalidated:
        cached = result.cached_version or "<无有效缓存>"
        print(
            "version_cmake_pre: 固件版本 "
            f"{cached} -> {result.current_version}，已使 CMake 配置缓存失效"
        )
