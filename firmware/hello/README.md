# TARS BK7258 Hello World + SSD1306 OLED + Speaker Test

最小验证固件：

- 驱动测试 LED（BK7258_L Pin9 / GPIO P25，对应原理图 LED2），每 500 ms 翻转一次
- 驱动 0.96 寸 SSD1306 128x64 I2C OLED，显示状态与计数器
- 通过 NS4150B 播放一段 TTS 测试语音，并在 OLED 上显示 `SPEAKING xx%`
- 通过 DL_UART0 / UART0 输出日志（115200 8N1）

## 硬件对应

```text
LED:
  BK7258_L Pin9 / GPIO P25 -> R25(1.5kΩ) -> LED2 -> GND（高电平点亮）

OLED（I2C1，4-pin 模块）:
  OLED_SCL -> BK7258_L Pin12 / GPIO P0 / I2C1_SCL
  OLED_SDA -> BK7258_L Pin11 / GPIO P1 / I2C1_SDA
  OLED_VCC -> 3V3
  OLED_GND -> GND

功放 NS4150B（+5V 供电，CN1 接 8Ω 1W 喇叭）:
  AUDLP/AUDLN -> BK7258_L Pin16 / AUDLP、Pin15 / AUDLN
  PA_EN / U10 pin1 CTRL -> H5.2 / BK7258_L Pin8 / GPIO P24
  （固件在播放期间驱动 P24 高电平使能功放，播放结束拉低关断）

串口日志：CH340K UART0，115200 8N1
```

> 注意：NS4150B CTRL 低电平关断、高电平使能；PA_EN 不能再只靠 R12 下拉悬空，
> 当前板已返修连接到 H5.2 / GPIO P24。

> 注意：PCB 上 R37/R38 已交叉返修，CH340K TXD -> Pin36/P10/RX，
> CH340K RXD <- Pin37/P11/TX。

## 直接烧录

仓库已附带编译好的完整镜像：

```text
firmware/hello/all-app.bin
```

SHA256：

```text
03d3891bf49e3608aecd57d429a707bce8e347e2a45f9cbb2f4754515a143589
```

在线烧录工具中选择该 BIN，起始地址 `0x0`，点击烧录。烧录完成后自动打开的
串口日志（或手动打开 `/dev/cu.wchusbserial*`，115200）应输出：

```text
OLED: SSD1306 ready on I2C1 (P0=SCL, P1=SDA), addr=0x3C
TARS_HELLO: Hello from TARS BK7258! Test LED on Pin9 / GPIO P25
TARS_HELLO: P25 LED ON
TARS_HELLO: P25 LED OFF
...
```

OLED 上应显示：

```text
TARS
Speaker ready
I2C1 P0/P1 0x3C
P25 LED blink
tick 0
```

播放测试语音时切换为：

```text
TARS
SPEAKING 42%
Hello from TARS
Speaker test OK
P25 LED blink
```

测试语音使用 16 kHz 单声道 16-bit PCM，内容为 "Hello from TARS. Speaker test
OK."，约每 7 秒循环播放一次；同时板载 LED2 以约 1 Hz 周期闪烁。

若 OLED 无显示，先看日志中是否有 `SSD1306 not found`：固件会依次探测 I2C 地址
`0x3C` 和 `0x3D`，并确认日志中的地址与模块一致。

## 从源码编译

基于 Armino SMP SDK `release/v3.1.1.9`（工具链 gcc-arm-none-eabi 10.3-2021.10）：

```bash
git clone -b release/v3.1.1.9 --depth 1 \
  https://gitee.com/bekencorp/bk_avdk_smp.git bk_avdk_smp
cp -a firmware/hello bk_avdk_smp/projects/hello
cd bk_avdk_smp
make bk7258 PROJECT=hello
```

生成文件：

```text
build/bk7258/hello/package/all-app.bin
```

## 代码说明

- `ap/ap_main.c`：初始化 LED、OLED，循环翻转 LED、刷新 OLED 并打印日志。
- `ap/oled_ssd1306.c` / `oled_ssd1306.h`：SSD1306 I2C 驱动（初始化、页模式刷新、
  5x7 字体文字绘制，自动探测 0x3C/0x3D）。
- `ap/font5x7.h`：Adafruit-GFX 经典 5x7 ASCII 字体（BSD License）。
- `ap/speaker_test.c` / `speaker_test.h`：使用 Armino `audio_play` 播放内嵌 TTS PCM，
  控制 PA_EN（GPIO P24），提供播放状态/进度给 OLED。
- `ap/tars_voice_pcm.c` / `.h`：内嵌 16 kHz 单声道 PCM 测试语音。
- `ap/config/bk7258_ap/usr_gpio_cfg.h`：
  - 把 GPIO_0 / GPIO_1 配为 I2C1_SCL / I2C1_SDA（第二功能使能）
  - 把 GPIO_24 / GPIO_25 从默认 LCD_G7 / LCD_G6 复用改为普通 GPIO 输出
- `ap/config/bk7258_ap/config`：开启 `CONFIG_AUDIO_PLAY=y`（使用内部音频 DAC）。
- `cp/cp_main.c`：最小 CP 入口，负责拉起 CP1 并初始化系统日志通道。
