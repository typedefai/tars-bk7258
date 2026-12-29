# TARS BK7258 Hello World + SSD1306 OLED + PDM MEMS Mic Test

最小验证固件：

- 驱动 0.96 寸 SSD1306 128x64 I2C OLED，显示双路 PDM 麦克风电平与柱状图
- 采集双 PDM MEMS 麦克风（左/右声道，32 kHz）
- 循环「录音 5 s → 回放 5 s」：32 kHz 立体声 → 16 kHz 单声道，存入 PSRAM 后经 NS4150B + 8Ω 1W 喇叭播放
- OLED 显示当前状态：`REC/PLAY xx.xs/5.0s`、左右声道 dB 条和 5 s 进度条
- 驱动测试 LED（P25）已移除，保留串口日志用于麦克风/回放调试

> 当前构建为 MEMS → 功放 5 s 录放循环，不再播放内嵌测试语音，也不是实时直通
> （实时直通在有声反馈时会出现啸叫/尖噪；录音时 PA 关闭，回放前 200 ms 才打开 PA）。
> DAC 预初始化为 APLL 时钟，与 DMIC 共用 APLL，避免 SDK `audio_play`
> 默认把音频时钟切到 XTAL 导致 DMIC 停摆。
> 回放增益：`MIC_PLAYBACK_GAIN=2`（+6 dB）+ DAC 音量 `0x20`（-13 dB），可按需调整。
>
> DMIC 采集说明：
> - 采样率 32 kHz（PDM CLK 2.048 MHz），避免 16 kHz 时的 1.024 MHz 落在麦克风时钟死区
> - BK7258 DMIC 与模拟 ADC 共用 CIC/抽取链，`bk_aud_dmic_start()` 后额外置
>   `AUD_CONFIG (0x478000C0) bit3 adc_enable=1`，否则 DMIC FIFO 恒空
> - CP 配置关闭 `CONFIG_LPO_MP_A_FORCE_USE_EXT32K`，避免外部 32K 晶振与 P8/P9 冲突

## 硬件对应

```text
OLED（I2C1，4-pin 模块）:
  OLED_SCL -> BK7258_L Pin12 / GPIO P0 / I2C1_SCL
  OLED_SDA -> BK7258_L Pin11 / GPIO P1 / I2C1_SDA
  OLED_VCC -> 3V3
  OLED_GND -> GND

PDM MEMS 麦克风（双麦）:
  MIC_CLK -> BK7258_L Pin14 / GPIO P8 / DMIC_CLK
  MIC_DAT -> BK7258_L Pin13 / GPIO P9 / DMIC_DAT
  左麦（U9）L/R -> GND；右麦（U8）L/R -> 3V3
  VDD -> 3V3 + 100nF

功放 NS4150B（+5V 供电，CN1 接 8Ω 1W 喇叭）:
  AUDLP/AUDLN -> BK7258_L Pin16 / AUDLP、Pin15 / AUDLN
  PA_EN / U10 pin1 CTRL -> H5.2 / BK7258_L Pin8 / GPIO P24
  （固件在播放期间驱动 P24 高电平使能功放，播放结束拉低关断）

串口：CH340K UART0，115200 8N1（已恢复日志输出）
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
62f1d3af182897398e9c6ac3eb3d8506d5c9c314aaf58b5a38351e14c6bc0872
```

在线烧录工具中选择该 BIN，起始地址 `0x0`，点击烧录。烧录完成后串口会输出
`MIC_TEST` 诊断日志（DMA ISR 次数、ring buffer fill、FIFO 状态、原始样本和 dB）
以及 `SPEAKER_LOOP` 回放初始化、`record done... playback start` / `playback done...`
状态切换日志，OLED 上显示录音/回放状态与双路麦克风电平：

```text
TARS
REC  2.3s/5.0s
L:-32dB ####------
R:-35dB ###-------
[####------]
```

回放阶段第一行变为 `PLAY 2.3s/5.0s`，进度条继续推进；对着麦克风说话/拍手时，
`L`/`R` 的 dB 值和柱状图应明显上升，5 秒后喇叭应播放刚刚录下的声音。

（左麦为 `L` 声道，右麦为 `R` 声道；两路同时采集。P25/LED2 不再闪烁。）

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

- `ap/ap_main.c`：初始化 OLED、周期放音与麦克风，循环刷新 OLED 电平显示。
- `ap/oled_ssd1306.c` / `oled_ssd1306.h`：SSD1306 I2C 驱动（初始化、页模式刷新、
  5x7 字体文字绘制，自动探测 0x3C/0x3D）。
- `ap/font5x7.h`：Adafruit-GFX 经典 5x7 ASCII 字体（BSD License）。
- `ap/mic_test.c` / `mic_test.h`：初始化 DMIC1（P8/P9）双声道 32 kHz 采集（PDM CLK 2.048 MHz），
  DMA 搬运到环形缓冲，计算左右声道 RMS/峰值/dB 并提供给 OLED。
- `ap/speaker_test.c` / `speaker_test.h`：NS4150B 回放出口；DAC 以 APLL 预初始化，
  接收 `mic_test.c` 送来的 16 kHz 单声道 PCM 并写入 `audio_play`，PA_EN 由 `mic_test.c`
  在回放前 200 ms 拉高、队列排空后拉低。
- `ap/mic_test.c` / `mic_test.h`：DMIC 采集、32k→16k 降采样、5 s PSRAM 录音缓冲、
  录放状态机与 OLED 状态/进度接口。
- `ap/tars_voice_pcm.c` / `.h`：早期内嵌测试语音，当前不参与编译。
- `ap/config/bk7258_ap/usr_gpio_cfg.h`：
  - 把 GPIO_0 / GPIO_1 配为 I2C1_SCL / I2C1_SDA（第二功能使能）
  - 把 GPIO_24 / GPIO_25 从默认 LCD_G7 / LCD_G6 复用改为普通 GPIO 输出
- `ap/config/bk7258_ap/config`：开启 `CONFIG_AUDIO_DMIC=y`、`CONFIG_AUDIO_PLAY=y`，`CONFIG_LOG_LEVEL=6`。
- `ap/config/bk7258_ap/usr_gpio_cfg.h`：`GPIO_25` 改为高阻 + 下拉，不再驱动测试 LED（已移除 P25 闪烁及对应日志）。
- `cp/cp_main.c`：最小 CP 入口，负责拉起 CP1 并初始化系统日志通道。
