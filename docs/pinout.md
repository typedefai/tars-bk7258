# BK7258_L 引脚分配（Pinout）

> 权威同步来源：本文件与 `AGENTS.md` §2/§3 保持一致。
> 任何引脚变更必须同时更新本文件与 `AGENTS.md`。

命名规则：必须写完整三元组 `模组焊盘号 / GPIO 名 / 功能`，禁止只写其一。

## 总览

| 外设 | 接口 | 引脚 |
|---|---|---|
| 下载/调试 | CH340K TTL UART0 | Pin36 / P10 / UART0_RX、Pin37 / P11 / UART0_TX |
| 备用下载 | H3 排针（4P） | DL_UART0_TX / DL_UART0_RX / GND / NC |
| TF 卡 | SDIO 4-bit | Pin28~33 / P14~P19；SD_DET Pin24 / P5 |
| 摄像头 | DVP 8-bit + SCCB | 见下表 |
| OLED 0.96" | I2C1 | Pin12 / P0 / I2C1_SCL、Pin11 / P1 / I2C1_SDA |
| PDM 麦克风 ×2 | DMIC | Pin14 / P8 / DMIC_CLK、Pin13 / P9 / DMIC_DAT |
| 备份模拟麦 MIC1 | 模拟差分 | Pin17 / MICP1、Pin18 / MICN1、Pin21 / MICBIAS |
| 音频功放 | 模拟差分 | AUDLP/AUDLN → NS4150B（VDD = +5V）；PA_EN → Pin8 / P24 |
| 备用排针 | H5（12P） | P13, P24, P25, P26, P40~P43 + 3V3 + 5V_IN + GND×2 |

## UART0 下载与调试

```text
CH340K TXD --100Ω(R4)--> 0Ω(R37) --> BK7258_L Pin36 / GPIO P10 / UART0_RX
CH340K RXD <-100Ω(R5)--- 0Ω(R38) <-- BK7258_L Pin37 / GPIO P11 / UART0_TX
备用下载 H3：H3.4 --100Ω(R36)--> DL_UART0_TX；H3.3 --100Ω(R39)--> DL_UART0_RX
```

- 模组 Pin73 / Pin74（USB_DP / USB_DN）当前不接。
- 下载波特率常用 115200 或 1500000。
- USB 链路：USB 差分 → CH340K → TTL UART → BK7258。
- H3 仅限 3.3V TTL；用 H3 烧录时移除 0Ω R37/R38 以隔离 CH340K。

## TF 卡（SDIO 4-bit）

| 信号 | 焊盘 / GPIO |
|---|---|
| SD_CLK | Pin28 / P14 |
| SD_CMD | Pin29 / P15 |
| SD_D0 | Pin30 / P16 |
| SD_D1 | Pin31 / P17 |
| SD_D2 | Pin32 / P18 |
| SD_D3 | Pin33 / P19 |
| SD_DET | Pin24 / P5 |

- SD_DET 低电平有卡；外置 10k 上拉到 `SD_VDD_3V3`，插入时卡座 CD 脚接地。
- CMD / DAT0~3 上拉 10k 到 `SD_VDD_3V3`。

## DVP 摄像头（GC2145）

| 信号 | 焊盘 / GPIO |
|---|---|
| DVP_MCLK | Pin51 / P27 |
| DVP_PCLK | Pin57 / P29 |
| DVP_HSYNC | Pin56 / P30 |
| DVP_VSYNC | Pin61 / P31 |
| DVP_D0 | Pin58 / P32 |
| DVP_D1 | Pin53 / P33 |
| DVP_D2 | Pin62 / P34 |
| DVP_D3 | Pin66 / P35 |
| DVP_D4 | Pin71 / P36 |
| DVP_D5 | Pin63 / P37 |
| DVP_D6 | Pin72 / P38 |
| DVP_D7 | Pin67 / P39 |

摄像头控制：

| 信号 | 焊盘 / GPIO |
|---|---|
| CAM_SCL（SCCB） | Pin4 / P20 / I2C0_SCL |
| CAM_SDA（SCCB） | Pin5 / P21 / I2C0_SDA |
| CAM_RST | Pin6 / P22（低有效，上拉到摄像头 IO 电源域） |
| CAM_EN | Pin7 / P23（控制 2.8V/1.8V LDO 的 CE，每路 10k 下拉） |
| PWDN | 10k 下拉 GND，不占 GPIO |

FPC 入口保护（16 线全覆盖）：

| 保护 | 覆盖 |
|---|---|
| ESD5344D D1 | CAM_SDA / CAM_SCL / CAM_RST / CAM_PWDN |
| ESD5344D D2 | CAM_MCLK / CAM_PCLK / CAM_HSYNC / CAM_VSYNC |
| ESD5344D D5 | CAM_D0~D3 |
| ESD5344D D6 | CAM_D4~D7 |
| 22Ω R50/R51（主控页，模组侧） | MCLK(P27) / PCLK(P29) |
| 22Ω R40~R49（外部连接页，FPC 侧） | D0~D7 + HSYNC + VSYNC |

## OLED（I2C1）

```text
OLED_SCL → BK7258_L Pin12 / GPIO P0 / I2C1_SCL
OLED_SDA → BK7258_L Pin11 / GPIO P1 / I2C1_SDA
```

## PDM 麦克风 ×2（LMD4030T261-OAS02）+ 备份模拟麦 MIC1

```text
PDM 双麦（主路）：
MIC_CLK → Pin14 / P8 / DMIC_CLK
MIC_DAT → Pin13 / P9 / DMIC_DAT
左麦 L/R → GND，右麦 L/R → 3V3，VDD → 3V3 + 100nF

备份模拟麦 MIC1（驻极体）：
MICBIAS(Pin21) → R33(100Ω) → R34(1.1K) → MIC1.+，C13(4.7uF) 滤波到 GND
MIC1.+ → C18(1uF) → MICP1(Pin17)
MIC1.− → C19(1uF) → MICN1(Pin18)，MIC1.− → R35(1.1K) → GND
```

- MICP2 / MICN2 不接。

## 音频功放（NS4150B）

```text
AUDLP → BK7258_L Pin16 / AUDLP → NS4150B INP
AUDLN → BK7258_L Pin15 / AUDLN → NS4150B INN
PA_EN → U10 pin1 CTRL → H5.2 / BK7258_L Pin8 / GPIO P24
```

- NS4150B CTRL 高电平使能、低电平 Shutdown；R12 10k 下拉到 GND。
- 固件在播放期间驱动 P24 高电平，播放结束拉低关断。

## 备用 / 空闲 GPIO

```text
H5 排针（12P）：P13, P24, P25, P26, P40, P41, P42, P43 + 3V3 + 5V_IN + GND×2
```

- `P24` 已用于 `PA_EN`（H5.2）。
- `P25` 已用于测试 LED2（H5.3）。
- 不接（NC 或测试点导出）：P2, P3, P4, P6, P7, P12, P28
