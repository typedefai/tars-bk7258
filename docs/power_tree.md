# 电源树（Power Tree）

> 电源网络变更必须同步更新本文件与 `AGENTS.md`。

## 已定案电源轨

| 电源轨 | 电压 | 来源 | 滤波/去耦 | 负载 |
|---|---|---|---|---|
| VBUS | 5V | USB Type-C | 保险丝 F2 + TVS（待补）+ 10uF/100nF | 5V 系统 |
| +5V | 5V | VBUS 保险丝下游 | — | NS4150B 功放 VDD（已定案）、H2/H5 排针 5V_IN |
| +3.3V | 3.3V | SY8089A1AAC 降压（R6=100K/R7=22.1K → 3.31V） | C3/C6/C7 + L1 1uH | 模组 3V3/VDDGPIO、CH340K、OLED、PDM 麦克风、摄像头 LDO 输入 |
| SD_VDD_3V3 | 3.3V | +3.3V → L2 磁珠 | C4/C16 | TF 卡供电与上拉（CMD/DAT0~3/DET 各 10k） |
| CAM_AVDD_2V8 | 2.8V | U13 LDO（ME6211C28），CE = CAM_EN | 磁珠 π 滤波降噪 | GC2145 AVDD |
| CAM_DVDD_1V8 | 1.8V | U16 LDO（ME6211C18），CE = CAM_EN | — | GC2145 DVDD |
| CAM_IOVDD_2V8 | 2.8V | U15 LDO（ME6211C28），CE = CAM_EN | — | GC2145 IOVDD（与 BK7258 IO 电平匹配） |
| VDDGPIO | 3.3V | BK7258_L Pin65（+3.3V） | 100nF（C1） | BK7258 GPIO 域 |
| MICBIAS | 模组内部 | BK7258_L Pin21 | C13 4.7uF | 备份模拟麦 MIC1 偏置（R33 100Ω + R34 1.1K） |

## 硬约束

- 摄像头三路电源的 LDO CE 由 `CAM_EN`（Pin7 / P23）经 0Ω（R19/R21/R23）直连控制 + 每路 10k 下拉（R20/R22/R24），仅拍摄瞬间上电，待机零功耗。
- 摄像头 IO 上拉禁止接常电，防断电倒灌。
- I²C 上拉放在常电侧。
- VDDGPIO（Pin65）禁止悬空；模组 GND（Pin40）禁止悬空。
- CH340K 以 3.3V TTL 电平连接 BK7258，禁止 5V TTL。
- PDM 麦克风 VDD = +3.3V + 100nF 去耦。
- 功放 NS4150B 必须由 +5V 供电（功率与噪声隔离），不得改回 3.3V。
