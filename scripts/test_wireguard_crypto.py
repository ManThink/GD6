"""Host 测试：WireGuard RFC 密码学向量与 Noise_IKpsk2 双端回环协议测试。"""

import subprocess
import tempfile
import unittest
from pathlib import Path

import tccbox


ROOT = Path(__file__).resolve().parents[1]
WG_SRC = ROOT / "components" / "esp_wireguard" / "src"
HOST = ROOT / "scripts" / "wireguard_host"


class WireGuardCryptoProtoHostTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.tmp = tempfile.TemporaryDirectory(prefix="gd6-wg-crypto-")
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.out = Path(cls.tmp.name) / "test_crypto_proto.exe"

        tcc = Path(tccbox.tcc_bin_path())
        cmd = [
            str(tcc),
            "-DWIREGUARD_HOST_TEST",
            f"-I{WG_SRC}",
            f"-I{tccbox.tcc_include_dir()}",
            f"-L{tccbox.tcc_lib_dir()}",
            "-o",
            str(cls.out),
            str(WG_SRC / "crypto" / "wg_crypto_util.c"),
            str(WG_SRC / "crypto" / "wg_blake2s.c"),
            str(WG_SRC / "crypto" / "wg_chachapoly.c"),
            str(WG_SRC / "crypto" / "wg_x25519.c"),
            str(WG_SRC / "wireguard_proto.c"),
            str(HOST / "test_crypto_proto.c"),
        ]
        subprocess.run(cmd, check=True, cwd=HOST)

    def test_crypto_vectors_and_noise_loopback(self) -> None:
        result = subprocess.run([str(self.out)], cwd=HOST, capture_output=True, text=True, timeout=15)
        if result.returncode != 0:
            self.fail(result.stderr or result.stdout or f"exit {result.returncode}")
        self.assertIn("ok", result.stdout)


if __name__ == "__main__":
    unittest.main()
