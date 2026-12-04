# BRZ CAN 可视化 / 报警头（display）

brz-can 的车内可视化子项目：一块独立圆屏仪表 + 声光报警，数据来自主板 brz-can 的 CAN/GPS 解码结果。

## 架构（已定案）

```
车辆 CAN(ASC) ── Pin11 +12V ACC ──┬── [主板 brz-can] 端子 V+ / V−
                                  └── [DC-DC 9–36V→5V/3A] ──┐
                                                          │
            [主板 brz-can] ---UART 4芯(5V/GND/TX/RX)------>[屏板 微雪1.46B]
                    └ 报警决策在此，屏板只渲染+发声

注：主板只有 V+/V−/H/L 与 USB-C，**没有 5V 输出**；屏的 5V 由 DC-DC 在 12V 节点就地产生，
与 UART 一起走同一根 4 芯线（详见方案书 §5「供电」。
```

- **有线分板**（UART 主从，460800+）：两块 ESP32 无共享内存总线，屏板死机只丢显示，遥测/RaceChrono 照常跑
- **屏选型**：微雪 ESP32-S3-Touch-LCD-1.46B ¥149.48（板载喇叭/MicroSD/PWM 调光/触摸全中）；备选 1.28 Touch（省 ¥30 但需自焊蜂鸣器、无 MicroSD）；更大字 1.85C-BOX
- **报警**：水温/油温超限、CAN/GPS 掉线，阈值状态机带回滞，跑主板 `alarm` 模块；声音主通道（板载喇叭 + MAX98357 3W 外放）

## 文件

| 文件 | 说明 |
|---|---|
| [brz-can-display-solution.html](brz-can-display-solution.html) | 完整方案书 v1.3（架构/选型/报警/供电/走线/安装/外壳/耐温/声音/BOM/路线 + §15 自定义边界，共 15 章；v1.3 收口供电拓扑与 GPIO 引脚事实） |

## 状态

方案定案 + **两端固件初版完成**（2026-12-02）：主板侧在 brz-can 根（`alarm_*`、`telemetry_link.*`、`telemetry_proto.h`、`can_decode.h`），屏板侧在 [firmware/display_head/](firmware/display_head/README.md)（含编译准备步骤）；协议与报警状态机有 Mac 单元测试（117+82 全绿）。硬件未采购，烧录/联调待到手。车内走线设计已自主方案书 §10 迁入本子项目方案书 §6。**自定义/扩展想法统一沉淀在方案书 §15（能做什么/不能做什么）**，做到哪条再展开哪条。
