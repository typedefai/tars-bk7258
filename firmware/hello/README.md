# TARS BK7258 Hello World + SSD1306 OLED + GC2145 Camera Test

最小验证固件：

- 驱动 0.96 寸 SSD1306 128x64 I2C OLED
- 驱动 GC2145 DVP 摄像头（I2C0/SCCB + DVP 8-bit YUYV，640x480 @ 20 fps）
- OLED 实时显示摄像头画面黑白预览（75x56 居中）及帧率状态
- 串口输出 `CAM_TEST` 帧统计日志（frames/fps/seq/len/Y min/max/avg/err）
- 驱动测试 LED（P25）已移除，保留串口日志用于摄像头调试

> 当前构建专注摄像头验证：启动摄像头预览，不再启动 MEMS 录放回环；
> `mic_test.c` / `speaker_test.c` 源码保留，后续可重新接入。
>
> 摄像头说明：
> - CAM_EN（Pin7 / P23）拉高给三路 LDO 上电，CAM_RST（Pin6 / P22）低→高复位，
>   CAM_PWDN 硬件 10k 下拉 GND
> - SCCB 使用 I2C0：Pin4 / P20 = I2C0_SCL，Pin5 / P21 = I2C0_SDA；注意不是 OLED 的 I2C1
> - DVP：Pin51 / P27 = MCLK，Pin57 / P29 = PCLK，Pin56 / P30 = HSYNC，
>   Pin61 / P31 = VSYNC，Pin58/53/62/66/71/63/72/67 = P32~P39 = D0~D7
> - SDK `bk_dvp` 驱动开启 DVP_CAMERA/YUV_BUF/GC2145 时需要同时开启 CONFIG_H264 与
>   CONFIG_JPEGENC_HW 才能通过链接（当前仅用 YUV 模式）
> - YUV 帧缓冲从 PSRAM_YUV/Display slab 分配 3 帧（640x480x2 = 614400 B/帧）
>
## 硬件对应

```text
OLED（I2C1，4-pin 模块）:
  OLED_SCL -> BK7258_L Pin12 / GPIO P0 / I2C1_SCL
  OLED_SDA -> BK7258_L Pin11 / GPIO P1 / I2C1_SDA
  OLED_VCC -> 3V3
  OLED_GND -> GND

GC2145 DVP 摄像头:
  CAM_SCL   -> BK7258_L Pin4  / GPIO P20 / I2C0_SCL
  CAM_SDA   -> BK7258_L Pin5  / GPIO P21 / I2C0_SDA
  CAM_RST   -> BK7258_L Pin6  / GPIO P22（低有效，上拉到 CAM_IOVDD_2V8）
  CAM_EN    -> BK7258_L Pin7  / GPIO P23（三路 LDO CE，高有效）
  DVP_MCLK  -> BK7258_L Pin51 / GPIO P27
  DVP_PCLK  -> BK7258_L Pin57 / GPIO P29
  DVP_HSYNC -> BK7258_L Pin56 / GPIO P30
  DVP_VSYNC -> BK7258_L Pin61 / GPIO P31
  DVP_D0~D7 -> Pin58/Pin53/Pin62/Pin66/Pin71/Pin63/Pin72/Pin67
               -> GPIO P32..P39
  CAM_PWDN  -> 10k 下拉到 GND

保留音频硬件（当前构建未启动）:
  PDM MIC_CLK/MIC_DAT -> Pin14/P8、Pin13/P9
  NS4150B PA_EN -> H5.2 / Pin8 / GPIO P24

串口：CH340K UART0，115200 8N1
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
ad0bd6527df65c888dea5c579538ffd53a46b82d43f7bc4773770b09fa019c5c
```

在线烧录工具中选择该 BIN，起始地址 `0x0`，点击烧录。烧录完成后串口会输出
GC2145/SDK DVP 初始化日志和 `CAM_TEST` 帧统计日志，OLED 显示黑白预览及底部状态行：

```text
（上半 56 行：GC2145 640x480 黑白预览）
GC2145 640x480 20fps
```

若检测不到摄像头，OLED 显示 `CAM FAIL` 及 `SCL=P20 SDA=P21 / RST=P22 EN=P23`，
串口会打印 `gc2145` detect/`no dvp camera found` 等错误；初始化失败后固件会拉低
`CAM_EN(P23)` 关闭摄像头电源，避免异常接线时摄像头持续发热。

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

- `ap/ap_main.c`：初始化 media_service、OLED 与 GC2145 摄像头，循环刷新 OLED 预览与 fps 状态。
- `ap/oled_ssd1306.c` / `oled_ssd1306.h`：SSD1306 I2C 驱动（初始化、页模式刷新、
  5x7 字体文字绘制，自动探测 0x3C/0x3D）。
- `ap/font5x7.h`：Adafruit-GFX 经典 5x7 ASCII 字体（BSD License）。
- `ap/camera_test.c` / `camera_test.h`：GC2145 上电/复位、`bk_dvp_open` 初始化、
  帧缓冲池管理、YUYV 下采样黑白预览、帧率统计与 `CAM_TEST` 日志。
- `ap/mic_test.c` / `ap/speaker_test.c`：已实现的 PDM 双麦 5 s 录放回环（当前版本不启动，保留待集成）。
- `ap/tars_voice_pcm.c` / `.h`：早期内嵌测试语音，当前不参与编译。
- `ap/oled_ssd1306.c` / `oled_ssd1306.h`：新增 `oled_blit_pages()` 用于写入整屏预览页缓冲。
- `ap/config/bk7258_ap/usr_gpio_cfg.h`：
  - GPIO_0 / GPIO_1：I2C1_SCL / I2C1_SDA（OLED）
  - GPIO_20 / GPIO_21：I2C0_SCL / I2C0_SDA（摄像头 SCCB，上拉使能）
  - GPIO_22 / GPIO_23：CAM_RST / CAM_EN（高阻，运行时配置为输出）
  - GPIO_27 / P29~P39：JPEG MCLK/PCLK/HSYNC/VSYNC/PXDATA0~7（第二功能使能）
  - GPIO_24：PA_EN 输出（当前未使用）；GPIO_25：高阻下拉（LED2 熄灭）
- `ap/config/bk7258_ap/config`：开启 `CONFIG_YUV_BUF=y`、`CONFIG_DVP_CAMERA=y`、
  `CONFIG_DVP_CAMERA_I2C_ID=0`、`CONFIG_DVP_GC2145=y`，以及 SDK 链接所需的
  `CONFIG_JPEGENC_HW=y` / `CONFIG_H264=y`；`CONFIG_LOG_LEVEL=6`。
- `cp/cp_main.c`：最小 CP 入口，负责拉起 CP1 并初始化系统日志通道。
