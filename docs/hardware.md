# 硬件

## 目标板：Waveshare ESP32-S3-Touch-AMOLED-2.16

| 项 | 值 |
|---|---|
| MCU | ESP32-S3（16MB Flash，8MB PSRAM，Octal） |
| 屏幕 | 2.16" 480×480 圆形 AMOLED，CO5300，QSPI（SPI2） |
| 触摸 | CST9220，I2C（地址 0x5A） |
| PMIC | AXP2101（I2C 0x34，电池/电源遥测） |
| IMU | QMI8658（I2C 0x6B，本项目可选） |
| 音频 | ES8311/ES7210（本项目不用） |
| TF 卡 | SPI3（本项目 M4 可选） |

### 引脚（来源：Waveshare 原理图 / BSP，与 `../lume/firmware/boards/waveshare_esp32_s3_touch_amoled_2_16/lume_board_profile.h` 一致）

| 功能 | GPIO |
|---|---|
| I2C SCL / SDA | 14 / 15 |
| LCD QSPI SCLK | 38 |
| LCD QSPI DATA0–3 | 4 / 5 / 6 / 7 |
| LCD CS | 12 |
| LCD RST | 39 |
| TP RST / INT | 40 / 11 |
| I2S（不用） | MCLK 42, SCLK 9, LRCK 45, DOUT 8, DIN 10, PA 46 |
| TF 卡 SPI | MOSI 1, CLK 2, MISO 3, CS 41 |

### CO5300 关键参数

- 面板 480×480 RGB565；QSPI 写命令 `0x02`、写数据 `0x32`；`0x3A = 0x55`（16bpp，大端 RGB565）。
- 列偏移 0（2.16 板无 gap）；CASET/RASET 行列 0..479。
- 复位低 10ms / 高 150ms；初始化命令表见 Waveshare BSP 或 lume 板级 profile。
- 像素时钟参考 40 MHz（面板 20ns 写周期；若花屏先从降频排查）。

## USB-OTG Host 接线（关键）

板载 USB-C 走 ESP32-S3 原生 USB（**GPIO19 = D-，GPIO20 = D+**），出厂是 device 模式（USB-Serial/JTAG 烧录/日志）。要把手机当 USB 设备连进来：

1. **固件层**：切换为 USB OTG host —— Kconfig 关闭 `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG`（Console 改走 UART0），使用 `usb_host` 组件；`usb_host_install()` 会把该外设配置为 host。
2. **电源**：手机只会在 VBUS 有 5V 时进入 USB 设备模式。板子不能给手机供电，需要：
   - 带外部 5V 供电的 USB-OTG 转接线（VBUS 由外部 5V 提供，D+/D- 接 GPIO19/20，GND 共地），或
   - 飞线：5V 电源 → USB 线的 VBUS。
3. 调试输出改到 UART0（板上有 UART 排针）或通过屏幕本身。

> 备注：屏幕/触摸驱动运行正常但 USB host 未接机时，固件必须能正常降级运行（无 USB 设备也可用 Wi-Fi 路径）。

## 其他板子

板级代码隔离在 `firmware/components/board/`，新增板卡只需提供：显示/触摸驱动 + 分辨率 + 引脚表（`board_config.h` 或 Kconfig profile）。USB host 引脚若不在 GPIO19/20 则需硬件外接 USB PHY。
