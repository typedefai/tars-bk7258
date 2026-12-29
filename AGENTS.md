# AGENTS.md

本文件约束本仓库的 AI 编程助手、硬件协作者与后续维护者。

项目：**TARS·博物之眼** — 基于立创开发板 **BK7258_L** 模组的离线 AI 博物馆讲解设备（GC2145 DVP 摄像头识别 + 本地 AI + TARS 人格语音讲解 + OLED 字幕 + 离线 TF 卡知识库）。开源协议 Apache 2.0。硬件与软件同仓：硬件工程（原理图/PCB/BOM）+ BK7258 SDK 固件均在本仓库维护。

---

## 1. 项目范围

- 硬件设计：原理图、PCB、封装、BOM、DRC、Gerber 导出。
- 软件配合：BK7258 SDK 外设初始化、引脚复用、摄像头/麦克风/音频/显示/存储驱动。
- 工程协作：Git 版本管理、提交规范、变更记录。

本仓库不是通用模板，所有建议必须服从本文已定案的硬件连接。

---

## 2. 最高优先级原则

### 2.1 引脚编号必须以模组焊盘号为准

BK7258_L 有两层命名，极易混淆：

- **模组焊盘号**：原理图/PCB 上实际焊接的模组 Pin 号，例如 Pin28、Pin33、Pin36。
- **GPIO 名**：模组内部 GPIO 名称，例如 P14、P19、P10。

凡涉及连接，文档、原理图注释、代码注释、提交说明必须优先写完整三元组：

```text
BK7258_L Pin28 / GPIO P14 / SD_CLK
```

不要只写 `P14` 或只写 `Pin28`。

| 易混点 | 正确理解 |
|---|---|
| TF 卡 | 接模组 **Pin28~33**，对应 GPIO **P14~P19** |
| DVP_MCLK | 接模组 **Pin51 / GPIO P27** |
| I2S_MCLK | 模组 **Pin10 / GPIO P28**，不是 DVP_MCLK |
| UART0 下载 | 模组 **Pin36 / GPIO P10**、**Pin37 / GPIO P11** |
| PDM 麦克风 | 模组 **Pin14 / GPIO P8 = DMIC_CLK**、**Pin13 / GPIO P9 = DMIC_DAT** |

### 2.2 已定案外设不得随意改脚

除非用户明确要求重新分配，或发现硬件冲突，否则不得修改以下分配。

---

## 3. 当前硬件连接定案

### 3.1 USB 下载与调试

```text
USB Type-C
  ├─ CC1 / CC2：各 5.1k 下拉到 GND
  ├─ D+ / D-：经 RCLAMP0521T-ES 保护（U2=USB_D+，U7=USB_D-）
  └─ VBUS：保险丝 + TVS（待补）+ 10uF/100nF 后给 5V 系统

CH340K
  ├─ UD+ / UD-：接 USB D+ / D-（经 0Ω R27/R28）
  ├─ TXD：100Ω 串阻(R4) → 0Ω(R37) → BK7258_L Pin36 / GPIO P10 / UART0_RX
  ├─ RXD：100Ω 串阻(R5) → 0Ω(R38) ← BK7258_L Pin37 / GPIO P11 / UART0_TX
  └─ 供电：3V3，VCC 与 V3 按 3.3V 模式连接

备用下载排针 H3（4P，外部 CH343P 等 USB-TTL 烧录用）
  ├─ H3.1 → GND
  ├─ H3.2 → NC
  ├─ H3.3 → 100Ω(R39) → DL_UART0_RX（模组 UART0_TX 侧）
  └─ H3.4 → 100Ω(R36) → DL_UART0_TX（模组 UART0_RX 侧）
```

约束：

- CH340K 下载/日志使用 UART0。
- 下载波特率不得超过 CH340K 能力，常用 115200 或 1500000。
- BK7258_L 模组 Pin73 / Pin74（USB_DP / USB_DN）当前不接。
- 不要再讨论“USB D+/D- 直接接 UART TX/RX”，实际链路是 USB 差分到 CH340K，再由 CH340K TTL UART 接 BK7258。
- H3 电平必须 3.3V TTL，禁止接 5V 电平的 USB-TTL。
- 使用 H3 烧录时建议移除 0Ω R37/R38 以隔离 CH340K（否则 CH340K TXD 与外部 TXD 双推挽对顶），至少断开 USB-C。
- H3 为内部非热插拔接口，不要求 ESD。

### 3.2 TF 卡 SDIO 4-bit

```text
TF 卡座
  ├─ CLK → BK7258_L Pin28 / GPIO P14 / SD_CLK
  ├─ CMD → BK7258_L Pin29 / GPIO P15 / SD_CMD
  ├─ D0  → BK7258_L Pin30 / GPIO P16 / SD_D0
  ├─ D1  → BK7258_L Pin31 / GPIO P17 / SD_D1
  ├─ D2  → BK7258_L Pin32 / GPIO P18 / SD_D2
  ├─ D3  → BK7258_L Pin33 / GPIO P19 / SD_D3
  └─ CD/DET → BK7258_L Pin24 / GPIO P5
```

约束：

- SD_DET 低电平表示有卡，高电平表示无卡。
- SD_DET 外置 10k 上拉到 `SD_VDD_3V3`，卡座 CD 脚插入时接地。
- `CMD / DAT0~DAT3` 上拉到 `SD_VDD_3V3`，常用 10k。
- 不要把模组 Pin24~27 的 P5/P4/P3/P2 这组拿去凑 SDIO，它们缺 D2/D3，并且会与 Pin28~33 方案语义冲突。

### 3.3 DVP 摄像头 GC2145 / LMD 相关摄像头

```text
DVP_MCLK  → BK7258_L Pin51 / GPIO P27
DVP_PCLK  → BK7258_L Pin57 / GPIO P29
DVP_HSYNC → BK7258_L Pin56 / GPIO P30
DVP_VSYNC → BK7258_L Pin61 / GPIO P31
DVP_D0    → BK7258_L Pin58 / GPIO P32
DVP_D1    → BK7258_L Pin53 / GPIO P33
DVP_D2    → BK7258_L Pin62 / GPIO P34
DVP_D3    → BK7258_L Pin66 / GPIO P35
DVP_D4    → BK7258_L Pin71 / GPIO P36
DVP_D5    → BK7258_L Pin63 / GPIO P37
DVP_D6    → BK7258_L Pin72 / GPIO P38
DVP_D7    → BK7258_L Pin67 / GPIO P39
```

摄像头控制：

```text
CAM_SCL / SCCB → BK7258_L Pin4 / GPIO P20 / I2C0_SCL
CAM_SDA / SCCB → BK7258_L Pin5 / GPIO P21 / I2C0_SDA
CAM_RST        → BK7258_L Pin6 / GPIO P22
CAM_EN         → BK7258_L Pin7 / GPIO P23
PWDN           → 10k 下拉到 GND，当前不占 GPIO
```

约束：

- I2C0 给摄像头 SCCB，不要被 OLED 占用。
- PWDN 当前硬拉低，因为三路摄像头电源均由 `CAM_EN` 控制。
- `CAM_RST` 低有效，上拉到摄像头 IO 电源域。
- `CAM_EN` 控制摄像头 2.8V / 1.8V LDO 的 CE，每路 CE 必须有 10k 下拉。

FPC 入口保护（16 条信号线全覆盖）：

```text
ESD5344D ×4：
  D1 → CAM_SDA / CAM_SCL / CAM_RST / CAM_PWDN
  D2 → CAM_MCLK / CAM_PCLK / CAM_HSYNC / CAM_VSYNC
  D5 → CAM_D0~D3
  D6 → CAM_D4~D7

22Ω 串阻 ×12：
  主控页 R50/R51 → MCLK(P27) / PCLK(P29)，模组侧源端
  外部连接页 R40~R49 → D0~D7 + HSYNC + VSYNC，FPC 入口侧
```

### 3.4 0.96 寸 I2C OLED

```text
OLED_SCL → BK7258_L Pin12 / GPIO P0 / I2C1_SCL
OLED_SDA → BK7258_L Pin11 / GPIO P1 / I2C1_SDA
OLED_VCC → 3V3
OLED_GND → GND
```

约束：

- OLED 使用 I2C1，不能接 I2C0。
- 若使用裸屏需要外置 4.7k 上拉到 3V3；若使用成品模块且已有上拉，避免重复上拉。

### 3.5 双 PDM 麦克风 LMD4030T261-OAS02 + 备份模拟麦

PDM 双麦（主麦）：

```text
MIC_CLK → BK7258_L Pin14 / GPIO P8 / DMIC_CLK
MIC_DAT → BK7258_L Pin13 / GPIO P9 / DMIC_DAT

左麦 L/R → GND
右麦 L/R → 3V3
两颗 VDD → 3V3 + 100nF
两颗 GND → GND
```

备份模拟麦 MIC1（驻极体，接模组模拟麦输入）：

```text
MICBIAS(Pin21) → R33(100Ω) → R34(1.1K) → MIC1.+，C13(4.7uF) 滤波到 GND
MIC1.+ → C18(1uF) → MICP1(Pin17)
MIC1.− → C19(1uF) → MICN1(Pin18)，MIC1.− → R35(1.1K) → GND
```

约束：

- PDM 双麦为主路，模拟麦 MIC1 为备份冗余，两条拾音链路并存。
- PDM 是数字麦，不是模拟麦；模拟麦走 MICP1 / MICN1 / MICBIAS。
- MICP2 / MICN2 不接。
- 使用 P8/P9 后，不再外接 32.768kHz 晶振，RTC 使用内部 32K 或另择方案。

### 3.6 NS4150B 功放与喇叭

```text
AUDLP → NS4150B INP
AUDLN → NS4150B INN
PA_EN (CTRL) → BK7258_L Pin8 / GPIO P24（H5.2，高电平使能）
OUTP/OUTN → 4Ω 喇叭（8Ω 1W 可用于测试，需限制音量）
VDD → 5V 系统电源，建议来自 VBUS 保险丝下游
```

约束：

- NS4150B 输出不加 LC 滤波。
- 输入耦合电容和增益电阻按 BOM 设计，不随意改。
- 功放电源、GND、喇叭走线按大电流处理。

### 3.7 RGB / 测试 LED / 备用

- 测试 LED 使用空闲 GPIO 经 220Ω 串阻驱动。
- RGB 使用已分配的 RGB 引脚或专用驱动方案，不得与 TF 卡、DVP、UART0、I2C、PDM、功放冲突。
- 未使用但可以预留的 GPIO，建议用测试点或排针导出，不要画无意义排针。

备用排针 **H5（12P）** 已定案导出：

```text
GPIO P13, P24, P25, P26, P40, P41, P42, P43 + 3V3 + 5V_IN + GND×2
```

注意：

- Pin24 / GPIO P5 已用于 SD_DET，不再列为备用（注意区分：GPIO P24 是模组 Pin8，仍是空闲脚，已在 H5 上导出）。
- GPIO P14~P19 已用于 TF 卡，不再列为备用。
- GPIO P38/P39 已用于 DVP_D6/DVP_D7，不得放进备用排针（已从 H5 移除）。
- GPIO P44~P55 多为 RGB / ENET 专用复用脚，当前不接，优先放 NC，不建议放进备用排针。

---

## 4. 当前允许不接的引脚

以下引脚当前版本可以不接，但必须删除单端短线并放 NC，或使用备用测试点方式处理：

```text
GPIO P2, P3, P4, P6, P7, P12, P28
```

对应说明：

- P2/P3/P4：正面 SD/SPI1 组，但当前 TF 卡已使用 Pin28~33。
- P6/P7：I2S0/QSPI1 组，当前音频不用 I2S。
- P12：UART0_RTS，当前不使用硬件自动下载 RTS/CTS。
- P28：I2S_MCLK，当前不接，且不是 DVP_MCLK。

---

## 5. 电源与复位必须检查

这些不是普通警告，导出前必须确认：

```text
VDDGPIO（BK7258_L Pin65） → 3V3 + 100nF
GND（BK7258_L Pin40）     → GND
RST（BK7258_L Pin3）      → 按官方要求处理，不重复加错误上拉
```

禁止行为：

- 禁止让 VDDGPIO 悬空。
- 禁止让模组 GND 脚悬空。
- 禁止把摄像头 IO 上拉接到常电，导致断电倒灌。
- 禁止让 CH340K 以 5V TTL 电平连接 BK7258 IO。

---

## 6. DRC 与导出规则

### 6.1 DRC 可接受状态

- 致命错误：必须为 0。
- 错误：必须为 0。
- 警告：尽量为 0。
- 信息：可接受，但应解释来源。

单网络警告不是致命错误，但正式提交前应尽量清理。

### 6.2 单网络处理方式

- 真不使用：删除短引线，放 NC。
- 留作扩展：用测试点符号或 1pin 封装，网络名用 `EXP_*`。
- 不建议：拉一根线悬空、挂无意义排针、保留孤立网络标签。

### 6.3 导出前检查清单

导出 Gerber / BOM / SMT 前必须确认：

1. VDDGPIO 已接电并去耦。
2. 所有 GND 已接入地网络。
3. TF 卡 SD_DET 已接 Pin24 / P5。
4. P14~P19 不再报单网络。
5. P2/P3/P4/P6/P7/P12/P28 已 NC 或导出为备用。
6. CH340K TXD/RXD 交叉连接正确。
7. DVP_MCLK 是 Pin51 / P27，不是 Pin10 / P28。
8. 摄像头 PWDN 已 10k 下拉 GND。
9. NS4150B 输出未加 LC 滤波，VDD 接 +5V。
10. 模拟备份麦偏置在位：MICBIAS→100Ω/1.1K，MICP1/MICN1 有 1uF 隔直。

---

## 7. 命名规范

### 7.1 网络名

| 类别 | 命名 |
|---|---|
| TF 卡 | `SD_CLK`, `SD_CMD`, `SD_D0~SD_D3`, `SD_DET`, `SD_VDD_3V3` |
| 摄像头 | `CAM_RST`, `CAM_EN`, `CAM_AVDD_2V8`, `CAM_DVDD_1V8`, `CAM_IOVDD_2V8`, `CAM_MCLK/PCLK/HSYNC/VSYNC/D0~D7` |
| 调试串口 | `DL_UART0_TX`, `DL_UART0_RX`, `P10/RXD`, `P11/TXD`, `USB_D+`, `USB_D-` |
| OLED | `OLED_SCL`, `OLED_SDA` |
| PDM 麦克风 | `MIC_CLK`, `MIC_DAT`, `MIC_LSEL`, `MIC_RSEL` |
| 模拟备份麦 | `MICP1`, `MICN1`, `MICBIAS` |
| 音频功放 | `AUDLP`, `AUDLN`, `PA_EN`, `SPK_P`, `SPK_N` |
| 备用扩展 | `EXP_*` |
| 测试点 | `TP20` 起编号 |

### 7.2 元件位号（按当前原理图实际位号）

| 模块 | 位号 |
|---|---|
| BK7258_L 模组 | U1 |
| CH340K | U3 |
| 摄像头 FPC | FPC2 |
| TF 卡座 | U11 |
| OLED 接口 | H1 |
| PDM 麦克风 ×2 | U8 / U9 |
| 模拟备份麦 | MIC1 |
| 功放 | U10 |
| 喇叭 | CN1 |
| 备用下载排针 | H3 |
| 备用排针 | H5 |
| 测试点 | TP20 起 |

---

## 8. 仓库结构与 Git 规范

### 8.1 仓库原则

- 默认分支为 `master`（远程已同步），所有提交直接推送到 master。
- 原理图、PCB、BOM、生产文件、SDK 配置可以进 Git。
- 不要把临时导出垃圾、锁文件、备份文件、日志缓存提交进 Git（EDA 的 `*.lck`、`*.~`、`export_tmp/`、`build/`、`dist/` 等）。
- 二进制文件允许提交，但每次提交说明必须写清楚变更内容。
- 每次硬件功能定案后打 tag，方便回退。

### 8.2 推荐目录结构

```text
.
├─ AGENTS.md / README.md / LICENSE
├─ hardware/        # sch/ pcb/ bom/ gerber/ pdf/
├─ firmware/        # drivers/ config/ app/
├─ docs/            # pinout.md power_tree.md dvr_checklist.md
└─ assets/
```

若工程由嘉立创 EDA 管理，可保留原目录，但至少应拆出 `hardware/`、`docs/`、`firmware/`。

### 8.3 提交信息格式

```text
<type>: <short summary>
```

| type | 用途 |
|---|---|
| `hw` | 原理图或 PCB 修改 |
| `bom` | BOM 或器件选型修改 |
| `pin` | 引脚分配修改 |
| `fw` | 固件代码修改 |
| `docs` | 文档修改 |
| `fix` | 修复问题 |
| `chore` | 工程维护 |

示例：

```text
pin: assign SD_DET to BK7258_L Pin24 P5
hw: connect GC2145 DVP interface to BK7258_L
fix: remove unused SPI1 SD signals from DRC
```

### 8.4 提交纪律

- 不要在一次提交里同时大改原理图、PCB、BOM 和 SDK，除非这是同一次功能定案。
- 引脚变更必须同步更新 `docs/pinout.md`。
- 电源网络变更必须同步更新 `docs/power_tree.md`。
- Gerber 导出提交必须放在 `hardware/gerber/` 并写清楚版本号。
- 不要提交“测试一下”的乱码改动；临时实验应在本地完成。

---

## 9. 与 AI 协作规则

AI 助手在本仓库中必须遵守：

1. 先查本文，再给出接线建议。
2. 涉及 BK7258_L 引脚时，必须区分模组焊盘号和 GPIO 名。
3. 不得沿用早期错误映射：
   - TF 卡不是 GPIO P28~P33，而是模组 Pin28~33 / GPIO P14~P19。
   - DVP_MCLK 不是 P28，而是 Pin51 / P27。
   - P22 不接 DVP，P22 用于 CAM_RST。
4. 修改硬件连接前，必须检查是否与 TF 卡、UART0、DVP、I2C、PDM、功放冲突。
5. 对 DRC 警告，不要只说“可以导出”，要说明每个网络为什么可以空、是否需要 NC、是否需要补电源或地。
6. 对用户未明确要求的器件替换、引脚改分配、电源结构调整，先说明风险，再执行。
