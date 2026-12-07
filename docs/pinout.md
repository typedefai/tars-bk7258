# BK7258_L 引脚分配（Pinout）

> 权威同步来源：本文件与 `AGENTS.md` §2/§3 保持一致。
> 任何引脚变更必须同时更新本文件与 `AGENTS.md`。

命名规则：必须写完整三元组 `模组焊盘号 / GPIO 名 / 功能`，禁止只写其一。

## 总览

| 外设 | 接口 | 引脚 |
|---|---|---|
| 下载/调试 | CH340K TTL UART0 | Pin36 / P10 / UART0_RX、Pin37 / P11 / UART0_TX |
| TF 卡 | SDIO 4-bit | Pin28~33 / P14~P19；SD_DET Pin24 / P5 |
| 摄像头 | DVP 8-bit + SCCB | 见下表 |
| OLED 0.96" | I2C1 | Pin12 / P0 / I2C1_SCL、Pin11 / P1 / I2C1_SDA |
| PDM 麦克风 ×2 | DMIC | Pin14 / P8 / DMIC_CLK、Pin13 / P9 / DMIC_DAT |
| 音频功放 | 模拟差分 | AUDLP/AUDLN → NS4150B |

## UART0 下载与调试

```text
CH340K TXD --100Ω--> BK7258_L Pin36 / GPIO P10 / UART0_RX
CH340K RXD <-100Ω--- BK7258_L Pin37 / GPIO P11 / UART0_TX
```

- 模组 Pin73 / Pin74（USB_DP / USB_DN）当前不接。
- 下载波特率常用 115200 或 1500000。
- USB 链路：USB 差分 → CH340K → TTL UART → BK7258。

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

## OLED（I2C1）

```text
OLED_SCL → BK7258_L Pin12 / GPIO P0 / I2C1_SCL
OLED_SDA → BK7258_L Pin11 / GPIO P1 / I2C1_SDA
```

## PDM 麦克风 ×2（LMD4030T261-OAS02）

```text
MIC_CLK → Pin14 / P8 / DMIC_CLK
MIC_DAT → Pin13 / P9 / DMIC_DAT
左麦 L/R → GND，右麦 L/R → 3V3，VDD → 3V3 + 100nF
```

## 备用 / 空闲 GPIO

```text
备用候选：P13, P25, P26, P40, P41, P42, P43
```

不接（NC 或测试点导出）：P2, P3, P4, P6, P7, P12, P28
