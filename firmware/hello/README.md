# TARS BK7258 OLED + GC2145 Camera + TF Card + WiFi Control Panel

最小验证固件：

- 驱动 0.96 寸 SSD1306 128x64 I2C OLED
- 驱动 GC2145 DVP 摄像头（I2C0/SCCB + DVP 8-bit YUYV，640x480 @ 20 fps）
- OLED 实时显示摄像头画面黑白预览（75x56 居中），底部状态行显示控制面板 IP 与帧率
- 已关闭 `CAM_TEST` 周期性帧统计日志，仅在摄像头初始化失败时输出错误日志
- 驱动 TF 卡 SDIO 4-bit + FATFS：检查 SD_DET、挂载 `1:`、打印卡容量/剩余空间/根目录并写读校验 `TARS_SD.TXT`；挂载失败时打印扇区 0 原始数据
- 启动后抓取一帧摄像头 YUYV 图像，转换为 640x480 24-bit BMP 保存到 TF 卡 `1:/TARS_CAP.BMP`
- 板载 WiFi SoftAP + HTTP 控制面板：浏览器查看摄像头快照、状态与 SD 文件列表，并发送命令（抓拍存卡、列出文件、重启等）
- 驱动测试 LED（P25）已移除，保留串口日志用于调试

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
> - GC2145 总线输出 YUYV；BK7258 YUV_BUF 大端模式实际按 `[V, Y0, U, Y1]`
>   （VYUY / Cr Y Cb Y）存入帧缓冲（用 SDK encoder_example 的 YUYV 大端测试图验证，
>   只有按 VYUY 解析时肤色/白墙颜色正常）。固件默认使用 VYUY，并保留页面/命令
>   `layout` 手动切换 YUYV/YVYU/UYVY/VYUY/YYUV/UVYY；BMP 与 OLED 共用同一解析
>
## 硬件对应

```text
OLED（I2C1，4-pin 模块）:
  OLED_SCL -> BK7258_L Pin12 / GPIO P0 / I2C1_SCL
  OLED_SDA -> BK7258_L Pin11 / GPIO P1 / I2C1_SDA
  OLED_VCC -> 3V3
  OLED_GND -> GND

TF 卡（SDIO 4-bit + FATFS）:
  SD_CLK  -> BK7258_L Pin28 / GPIO P14
  SD_CMD  -> BK7258_L Pin29 / GPIO P15
  SD_D0   -> BK7258_L Pin30 / GPIO P16
  SD_D1   -> BK7258_L Pin31 / GPIO P17
  SD_D2   -> BK7258_L Pin32 / GPIO P18
  SD_D3   -> BK7258_L Pin33 / GPIO P19
  SD_DET  -> BK7258_L Pin24 / GPIO P5（低电平有卡，10k 上拉到 SD_VDD_3V3）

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

## 控制面板（WiFi SoftAP + HTTP）

固件启动摄像头与 TF 卡自检后，会拉起板载 WiFi 热点和 HTTP 服务：

```text
SoftAP SSID : TARS-XXXX（模组 WiFi MAC 末两字节，十六进制）
密码        : tars12345
控制面板    : http://192.168.10.1/
串口日志    : TARS_NET（打印 AP SSID / 密码 / IP / HTTP 端口）
OLED 状态行 : 192.168.10.1 20fps
```

用手机或电脑连接该 Wi-Fi 后，浏览器打开 `http://192.168.10.1/` 即可（手机若提示
“此网络无互联网连接”，选择保持连接即可）：

- 实时查看摄像头快照（160x120 / 320x240 / 640x480 可选，自动刷新，浏览器原生显示 BMP）
- 查看摄像头状态（fps、帧数）、SD 卡挂载/容量、AP SSID/IP 与运行时间
- 查看 SD 卡根目录文件列表
- 抓拍 640x480 BMP 保存到 TF 卡，或通过命令台发送命令
- 摄像头 YUV 字节序默认 VYUY + 页面 `YUV auto/...` 手动切换；`YUV stats` 打印字节槽位统计到串口（`TARS_NET` 标签 `yuvstats:`）；`Diag dump` 按钮（或命令 `diag`）一次抓帧并把 YUV 统计 + GC2145 P0/P1/P2 关键寄存器全部打到串口（`TARS_NET` 标签 `diag P0/P1/P2:`）；`HW test` 按钮（或命令 `hwtest`）会临时切换 GC2145 内部白/红/绿/品红测试图并打印各槽位 YUV 统计后恢复正常输出（`TARS_NET` 标签 `hwtest:`，注意它走的是 datasheet `P0:0x8C[0]` 的 after EEINTP 注入点，只验证数字输出链路）；`WB test` 按钮（或命令 `wbtest`）会对比 AWB 自动与手动 R/G/B 比例（1.0/1.5/2.0）下的 YUV 统计并恢复寄存器（`TARS_NET` 标签 `wbtest:`）；`ISP test` 按钮（或命令 `isptest`）按 GC2145 datasheet 依次验证：关闭 CC（`P0:0x80[5]`）、关闭 LSC（`P0:0x80[0]`）、关闭 AWB（`P0:0x82[1]`）、AWB 关闭时写 B3/B4/B5 增益、把 AWB 测量窗口改到当前 640x480 crop 区域，并在 after EEINTP / LSC / input 三个测试图注入点各输出白/红/绿/品红图案，全部结果和关键寄存器打印到串口（`TARS_NET` 标签 `isptest:`），用于判断偏色来自 ISP/CC/AWB、LSC 标定还是模拟/光学链路后自动恢复寄存器；`AWB track` 按钮（或命令 `awbtrack`）会关闭 AWB 把 B3/B4/B5 复位到 1.0 后手动扫 1.0~3.98 增益，再重开 AWB 每 500ms 采样 B3/B4/B5 与画面统计（`TARS_NET` 标签 `awbtrack:`），验证内部 AWB 是否闭环更新以及增益范围是否足够；已移除之前的软件灰度世界 AWB 方案；命令台所有命令输出同步打印到串口（`TARS_NET` 标签 `cmd out:`）

命令台 / 命令行支持：

```text
help                 显示命令帮助
status               摄像头 / SD 卡 / WiFi 状态
ls                   列出 SD 卡根目录文件
capture [name]       抓拍 640x480 BMP 保存到 1:/（默认 CAP_0001.BMP 递增）
layout [name]        查看/设置 YUV 字节序（auto/yuyv/yvyu/uyvy/vyuy/yyuv/uvyy）
diag                 抓帧并打印 YUV 统计 + GC2145 关键寄存器到串口
hwtest               输出 after-EEINTP 白/红/绿/品红测试图并打印 YUV 统计
wbtest               对比 AWB 自动与手动 R/G/B 比例（1.0/1.5/2.0）
isptest              CC/LSC/AWB 开关、AWB 窗口、三级测试图注入点诊断
awbtrack             关闭 AWB 扫 B3/B4/B5 增益，再重开 AWB 连续采样其增益变化
awbcfg               依次测试多组 AWB 参数候选并观察 B3/B4/B5 是否闭环变化
awbwin               依次测试 AWB 测量窗口坐标单位/取值范围候选
camreg <p> <r> [v]   读/写 GC2145 寄存器（page/reg/value）
reboot               重启开发板
```

HTTP API：

```text
GET  /                                    控制面板页面
GET  /api/status                          JSON 状态
GET  /api/snapshot.bmp?size=160|320|640   当前帧快照（默认 320）
GET  /api/files                           SD 卡根目录列表（文本）
GET|POST /api/cmd?cmd=...                 执行命令，例如：
     curl -X POST 'http://192.168.10.1/api/cmd?cmd=status'
     curl -X POST 'http://192.168.10.1/api/cmd?cmd=capture%20MUSEUM1.BMP'
     curl -X POST -d 'ls' 'http://192.168.10.1/api/cmd'
```

> 说明：快照在板端将摄像头 YUYV 实时转换为 24-bit BMP 后通过 HTTP 发送，
> 尚未接入 JPEG/MJPEG 硬件编码（JPEG 编码器与 DVP 共用 yuv_buf/JPEG 硬件，
> 后续可单独适配）。控制面板为局域网调试用途，当前 AP 仅使用固定密码，
> 不暴露到公网。

## 直接烧录

仓库已附带编译好的完整镜像：

```text
firmware/hello/all-app.bin
```

SHA256：

```text
3257e330a657bf172d3ae6c8f45825c191a8ce7fdeedd439273b00cf76158bb6
```

在线烧录工具中选择该 BIN，起始地址 `0x0`，点击烧录。烧录完成后串口会输出
GC2145/SDK DVP 初始化日志、`SD_TEST` TF 卡自检日志以及 `TARS_NET` SoftAP/HTTP
启动日志，OLED 显示黑白预览及底部状态行：

```text
（上半 56 行：GC2145 640x480 黑白预览）
192.168.10.1 20fps
```

若检测不到摄像头，OLED 显示 `CAM FAIL` 及 `SCL=P20 SDA=P21 / RST=P22 EN=P23`，
串口会打印 `gc2145` detect/`no dvp camera found` 等错误；随后固件会输出 I2C0
100kHz 地址扫描、0x3C/20kHz 探测、SCL/SDA 空闲电平等诊断日志，再拉低
`CAM_EN(P23)` 关闭摄像头电源，避免异常接线时摄像头持续发热。上电时序按
GC2145 要求调整为先上电、再输出 24MHz MCLK(P27)、最后释放 RESET(P22)。
正常探测版本：上电后按先供电、再输出 24MHz MCLK、最后释放 RESET 的顺序初始化，
以 50kHz 探测 GC2145；失败时输出 I2C0 地址扫描、0x3C/20kHz 探测和空闲电平诊断后
自动拉低 `CAM_EN(P23)` 断电。引脚测量用的常供电模式可通过 `CAM_DEBUG_POWER_HOLD` 打开。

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

- `ap/ap_main.c`：初始化 media_service、OLED、GC2145 摄像头与 TF 卡自检，启动控制面板，循环刷新 OLED 预览与底部 IP/fps 状态。
- `ap/control_panel.c` / `control_panel.h` / `control_panel_ui.h`：SoftAP 启动、lwIP 原生 socket HTTP 服务器（单线程顺序处理）、内嵌控制面板页面、状态/文件/快照/命令 API、YUYV→BMP 流式转换与抓拍/重启命令。
- `ap/oled_ssd1306.c` / `oled_ssd1306.h`：SSD1306 I2C 驱动（初始化、页模式刷新、
  5x7 字体文字绘制，自动探测 0x3C/0x3D）。
- `ap/font5x7.h`：Adafruit-GFX 经典 5x7 ASCII 字体（BSD License）。
- `ap/camera_test.c` / `camera_test.h`：GC2145 上电/复位、`bk_dvp_open` 初始化、
  帧缓冲池管理、YUYV 下采样黑白预览、帧率统计（静默）以及单帧抓拍缓存接口。
- `ap/sdcard_test.c` / `sdcard_test.h`：TF 卡 SDIO 4-bit 初始化（FATFS 挂载 `1:`）、SD_DET 检查、卡信息/容量/剩余空间、根目录枚举、`TARS_SD.TXT` 写读校验，并抓拍一帧保存为 `1:/TARS_CAP.BMP`，串口标签 `SD_TEST`。
- `ap/yuv_layout.c` / `yuv_layout.h`：YUV422（YUYV/YVYU/UYVY/VYUY/YYUV/UVYY）字节序解析与转换、亮度槽位自动检测、字节槽位统计（供 OLED/BMP/HTTP 快照共用）。
- `ap/mic_test.c` / `ap/speaker_test.c`：已实现的 PDM 双麦 5 s 录放回环（当前版本不启动，保留待集成）。
- `ap/tars_voice_pcm.c` / `.h`：早期内嵌测试语音，当前不参与编译。
- `ap/oled_ssd1306.c` / `oled_ssd1306.h`：新增 `oled_blit_pages()` 用于写入整屏预览页缓冲。
- `ap/config/bk7258_ap/usr_gpio_cfg.h`：
  - GPIO_0 / GPIO_1：I2C1_SCL / I2C1_SDA（OLED）
  - GPIO_5：SD_DET 输入上拉；GPIO_14~GPIO_19：SDIO_HOST_CLK/CMD/DATA0~DATA3（4-bit）
  - GPIO_2/3/4：原 SDIO 默认脚改为高阻未用
  - GPIO_20 / GPIO_21：I2C0_SCL / I2C0_SDA（摄像头 SCCB，上拉使能）
  - GPIO_22 / GPIO_23：CAM_RST / CAM_EN（高阻，运行时配置为输出）
  - GPIO_27 / P29~P39：JPEG MCLK/PCLK/HSYNC/VSYNC/PXDATA0~7（第二功能使能）
  - GPIO_24：PA_EN 输出（当前未使用）；GPIO_25：高阻下拉（LED2 熄灭）
- `ap/config/bk7258_ap/config`：开启 `CONFIG_YUV_BUF=y`、`CONFIG_DVP_CAMERA=y`、
  `CONFIG_DVP_CAMERA_I2C_ID=0`、`CONFIG_DVP_GC2145=y`，以及 SDK 链接所需的
  `CONFIG_JPEGENC_HW=y` / `CONFIG_H264=y`；TF 卡开启 `CONFIG_SDCARD_BUSWIDTH_4LINE=y`
  与 `CONFIG_SDIO_4LINES_EN=y`；网络使用 SDK 默认 `CONFIG_WIFI_SOFTAP=y`、
  `CONFIG_BK_NETIF=y`、`CONFIG_NETIF_LWIP=y`、`CONFIG_LWIP_V2_1=y`；
  `CONFIG_LOG_LEVEL=6`。
- `cp/cp_main.c`：最小 CP 入口，负责拉起 CP1 并初始化系统日志通道。
