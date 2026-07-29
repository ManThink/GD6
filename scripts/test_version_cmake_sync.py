"""version.txt 自动触发 ESP-IDF CMake 重新配置的行为测试。"""

import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "scripts" / "version_cmake_sync.py"
PLATFORMIO_INI = ROOT / "platformio.ini"


def load_sync_module():
    if not MODULE_PATH.is_file():
        raise AssertionError("缺少 scripts/version_cmake_sync.py")
    spec = importlib.util.spec_from_file_location("version_cmake_sync", MODULE_PATH)
    if spec is None or spec.loader is None:
        raise AssertionError("无法加载 version_cmake_sync 模块")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


class VersionCmakeSyncTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.project_dir = self.root / "project"
        self.build_dir = self.project_dir / ".pio" / "build" / "test"
        self.build_dir.mkdir(parents=True)
        self.module = load_sync_module()

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def write_version(self, value: str) -> None:
        self.project_dir.mkdir(parents=True, exist_ok=True)
        (self.project_dir / "version.txt").write_text(value, encoding="utf-8")

    def write_cache(self, cached_version="1.0.0") -> None:
        (self.build_dir / "CMakeCache.txt").write_text(
            "缓存占位\n", encoding="utf-8"
        )
        (self.build_dir / "project_description.json").write_text(
            json.dumps({"project_version": cached_version}),
            encoding="utf-8",
        )

    def test_版本一致时保留全部构建缓存(self) -> None:
        self.write_version("1.0.0\n")
        self.write_cache("1.0.0")
        build_ninja = self.build_dir / "build.ninja"
        build_ninja.write_text("ninja\n", encoding="utf-8")

        result = self.module.invalidate_stale_cmake(
            self.project_dir, self.build_dir
        )

        self.assertFalse(result.invalidated)
        self.assertEqual(result.current_version, "1.0.0")
        self.assertEqual(result.cached_version, "1.0.0")
        self.assertTrue((self.build_dir / "CMakeCache.txt").is_file())
        self.assertTrue(build_ninja.is_file())

    def test_版本变化时只删除CMakeCache(self) -> None:
        self.write_version("1.0.1\n")
        self.write_cache("1.0.0")
        preserved = [
            self.build_dir / "build.ninja",
            self.build_dir / "firmware.elf",
            self.build_dir / "object.o",
        ]
        for path in preserved:
            path.write_bytes(b"keep")

        result = self.module.invalidate_stale_cmake(
            self.project_dir, self.build_dir
        )

        self.assertTrue(result.invalidated)
        self.assertEqual(result.current_version, "1.0.1")
        self.assertEqual(result.cached_version, "1.0.0")
        self.assertFalse((self.build_dir / "CMakeCache.txt").exists())
        for path in preserved:
            self.assertTrue(path.is_file(), str(path))

    def test_损坏或缺少缓存版本时重新配置(self) -> None:
        self.write_version("1.0.1\n")
        for content in (
            "{损坏",
            json.dumps({"project_name": "GD6"}),
            "[]",
            b"\xff\xfe",
        ):
            with self.subTest(content=content):
                self.write_cache("1.0.0")
                project_description = (
                    self.build_dir / "project_description.json"
                )
                if isinstance(content, bytes):
                    project_description.write_bytes(content)
                else:
                    project_description.write_text(content, encoding="utf-8")

                result = self.module.invalidate_stale_cmake(
                    self.project_dir, self.build_dir
                )

                self.assertTrue(result.invalidated)
                self.assertIsNone(result.cached_version)
                self.assertFalse((self.build_dir / "CMakeCache.txt").exists())

    def test_首次配置没有Cache时不删除其他文件(self) -> None:
        self.write_version("1.0.1\n")
        build_ninja = self.build_dir / "build.ninja"
        build_ninja.write_text("ninja\n", encoding="utf-8")

        result = self.module.invalidate_stale_cmake(
            self.project_dir, self.build_dir
        )

        self.assertFalse(result.invalidated)
        self.assertIsNone(result.cached_version)
        self.assertTrue(build_ninja.is_file())

    def test_版本文件缺失或为空时拒绝构建(self) -> None:
        for value in (None, "", "  \r\n"):
            with self.subTest(value=value):
                version_file = self.project_dir / "version.txt"
                if version_file.exists():
                    version_file.unlink()
                if value is not None:
                    self.write_version(value)

                with self.assertRaisesRegex(
                    self.module.VersionSyncError,
                    "version.txt",
                ):
                    self.module.invalidate_stale_cmake(
                        self.project_dir, self.build_dir
                    )

    def test_PlatformIO注册版本同步和默认配置脚本(self) -> None:
        source = PLATFORMIO_INI.read_text(encoding="utf-8")
        version_entry = "pre:scripts/version_cmake_pre.py"
        defaults_entry = "pre:scripts/embed_defaults_copy.py"
        self.assertIn(version_entry, source)
        self.assertIn(defaults_entry, source)
        self.assertLess(source.index(version_entry), source.index(defaults_entry))

        class FakeEnv:
            def subst(fake_self, variable: str) -> str:
                values = {
                    "$PROJECT_DIR": str(ROOT),
                    "$BUILD_DIR": str(self.build_dir),
                }
                return values[variable]

            def Exit(fake_self, code: int) -> None:
                self.fail(f"pre-script 不应调用 env.Exit({code})")

        def fake_import(name: str) -> None:
            self.assertEqual(name, "env")

        previous_module = sys.modules.pop("version_cmake_sync", None)
        try:
            pre_script = ROOT / "scripts" / "version_cmake_pre.py"
            code = compile(
                pre_script.read_text(encoding="utf-8"),
                str(pre_script),
                "exec",
            )
            exec(code, {"Import": fake_import, "env": FakeEnv()})
        finally:
            sys.modules.pop("version_cmake_sync", None)
            if previous_module is not None:
                sys.modules["version_cmake_sync"] = previous_module


if __name__ == "__main__":
    unittest.main()
