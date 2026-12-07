# 电源树（Power Tree）

> 电源网络变更必须同步更新本文件与 `AGENTS.md`。

## 已定案电源轨

| 电源轨 | 电压 | 来源 | 滤波/去耦 | 负载 |
|---|---|---|---|---|
| VBUS | 5V | USB Type-C | 保险丝 + TVS + 10uF/100nF | 5V 系统 |
| 5V_SYS | 5V | VBUS 保险丝下游 | — | NS4150B 功放 VDD |
| 3V3 | 3.3V | 待补（主 LDO/DCDC） | — | CH340K、OLED、PDM 麦克风、VDDGPIO |
| SD_VDD_3V3 | 3.3V | 待补 | — | TF 卡供电与上拉 |
| CAM_AVDD_2V8 | 2.8V | LDO，CE = CAM_EN | 磁珠 π 滤波降噪 | GC2145 AVDD |
| CAM_DVDD_1V8 | 1.8V | LDO，CE = CAM_EN | — | GC2145 DVDD |
| CAM_IOVDD_2V8 | 2.8V | LDO | — | GC2145 IOVDD（与 BK7258 IO 电平匹配） |
| VDDGPIO | 3.3V | BK7258_L Pin65 | 100nF | BK7258 GPIO 域 |

## 硬约束

- 摄像头三路电源的 LDO CE 由 `CAM_EN`（Pin7 / P23）直连控制 + 每路 10k 下拉，仅拍摄瞬间上电，待机零功耗。
- 摄像头 IO 上拉禁止接常电，防断电倒灌。
- I²C 上拉放在常电侧。
- VDDGPIO（Pin65）禁止悬空；模组 GND（Pin40）禁止悬空。
- CH340K 以 3.3V TTL 电平连接 BK7258，禁止 5V TTL。
- PDM 麦克风 VDD = 3V3 + 100nF 去耦。
