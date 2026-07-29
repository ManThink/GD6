"""W5500 无 DMA 分段 SPI 驱动的源码合约测试。"""

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SOURCE_PATH = ROOT / "src" / "ethernet_w5500.c"


def function_body(source: str, name: str) -> str:
    match = re.search(
        rf"(?:static\s+)?[^\n;]*\b{re.escape(name)}\s*\([^;]*?\)\s*\{{",
        source,
        flags=re.DOTALL,
    )
    if not match:
        raise AssertionError(f"未找到函数 {name}")
    depth = 1
    for index in range(match.end(), len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[match.end():index]
    raise AssertionError(f"函数 {name} 未闭合")


class W5500NoDmaSpiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.source = SOURCE_PATH.read_text(encoding="utf-8")

    def test_SPI2关闭DMA且同步队列仅保留一个槽位(self) -> None:
        init = function_body(self.source, "ethernet_w5500_init")
        self.assertIn(
            "spi_bus_initialize(W5500_SPI_HOST, &buscfg, SPI_DMA_DISABLED)",
            init,
        )
        self.assertNotIn("SPI_DMA_CH_AUTO", init)
        self.assertRegex(init, r"\.queue_size\s*=\s*1\s*,")

    def test_W5500完整配置四个自定义SPI回调(self) -> None:
        init = function_body(self.source, "ethernet_w5500_init")
        for assignment in (
            "w5500_cfg.custom_spi_driver.config = &custom_spi_cfg;",
            "w5500_cfg.custom_spi_driver.init = w5500_spi_custom_init;",
            "w5500_cfg.custom_spi_driver.deinit = w5500_spi_custom_deinit;",
            "w5500_cfg.custom_spi_driver.read = w5500_spi_custom_read;",
            "w5500_cfg.custom_spi_driver.write = w5500_spi_custom_write;",
        ):
            self.assertIn(assignment, init)

    def test_逻辑访问在同一锁和总线所有权内分段(self) -> None:
        body = function_body(self.source, "w5500_spi_custom_transfer")
        take = body.index("xSemaphoreTake")
        acquire = body.index("spi_device_acquire_bus")
        loop = body.index("while (offset < len)")
        transmit = body.index("spi_device_polling_transmit")
        release = body.index("spi_device_release_bus")
        give = body.index("xSemaphoreGive")
        self.assertLess(take, acquire)
        self.assertLess(acquire, loop)
        self.assertLess(loop, transmit)
        self.assertLess(transmit, release)
        self.assertLess(release, give)

    def test_每段不超过CPU_FIFO且推进数据和16位地址(self) -> None:
        body = function_body(self.source, "w5500_spi_custom_transfer")
        self.assertIn("SOC_SPI_MAXIMUM_BUFFER_SIZE", body)
        self.assertIn("uint16_t command = (uint16_t)cmd;", body)
        self.assertIn("command = (uint16_t)(command + chunk);", body)
        self.assertIn("tx_bytes ? tx_bytes + offset : NULL", body)
        self.assertIn("rx_bytes ? rx_bytes + offset : NULL", body)
        self.assertIn("offset += chunk;", body)

    def test_传输路径不执行运行期堆分配(self) -> None:
        body = function_body(self.source, "w5500_spi_custom_transfer")
        self.assertNotRegex(body, r"\b(?:malloc|calloc|realloc|heap_caps_malloc)\s*\(")

    def test_分段错误保留真实错误并统一释放资源(self) -> None:
        body = function_body(self.source, "w5500_spi_custom_transfer")
        self.assertIn("esp_err_to_name(ret)", body)
        self.assertIn("return ret;", body)
        self.assertIn("if (bus_acquired)", body)
        self.assertIn("spi_device_release_bus(context->device);", body)
        self.assertIn("xSemaphoreGive(context->mutex);", body)

    def test_初始化失败按逆序清理设备和上下文(self) -> None:
        init = function_body(self.source, "w5500_spi_custom_init")
        deinit = function_body(self.source, "w5500_spi_custom_deinit")
        self.assertIn("spi_bus_add_device", init)
        self.assertIn("xSemaphoreCreateMutex", init)
        self.assertIn("spi_bus_remove_device(context->device);", init)
        self.assertIn("free(context);", init)
        self.assertIn("spi_bus_remove_device(context->device)", deinit)
        self.assertIn("vSemaphoreDelete(context->mutex);", deinit)
        self.assertIn("free(context);", deinit)


if __name__ == "__main__":
    unittest.main()
