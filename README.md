# brz-diy — Subaru BRZ（ZD8）改装/自制项目集

一个子项目一个文件夹，**代码与方案各自独立**；跨项目共用的东西放 `tools/`。

> 注意「独立」指**不共享代码/CAN 联动**，不是「施工互不相干」：拆门板会把 `brz-audio-soundproof`（四门隔音/喇叭）和 `brz-auto-fold`（门内走线/取电）撞在一起，`brz-can/display` 的屏线又走 A 柱/门框胶条——**一次拆装把三件事排进同一个窗口**，别拆两遍。

> **现在到哪一步了 → [STATUS.md](STATUS.md)**（全仓唯一进度总表：子项目状态 / 手上零件 / 卡点）
>
> 浏览器主入口：**[index.html](index.html)** —— 主页=简介+路由卡片；点卡片进各子项目的「方案与进度」页，完整方案书在各自 `docs/`（file:// 直接打开即可）。

| 子项目 | 内容 | 状态 | 入口 |
|---|---|---|---|
| [brz-can/](brz-can/) | CAN + GPS → RaceChrono 圈速遥测（微雪 ESP32-S3-RS485-CAN + LC76G，只听模式固件）；赛道视频叠加=RaceChrono Pro，见方案书 §9；车内可视化/报警头子项目 [display/](brz-can/display/)（微雪 1.46B，UART 有线分板，方案定案） | 固件全部就绪（BLE/GPS/Monitor 已通），GPS 与 ASC 接插件已到货，待压线装车 | [方案书 HTML](brz-can/docs/brz-can-solution.html) · [display 方案书](brz-can/display/brz-can-display-solution.html) |
| [brz-auto-fold/](brz-auto-fold/) | 锁车自动收后视镜 + 自动升窗（独立 ESP32-C3 小板，模拟按键触点，一二代通用，不走 CAN） | 方案定稿（M0），待打样 | [方案书 HTML](brz-auto-fold/docs/brz-auto-fold-solution.html) |
| [brz-audio-soundproof/](brz-audio-soundproof/) | 隔音升级 + 音响三阶段（① 补装原厂仪表台中音 → ② 换门喇叭+四门隔音 → ③ DSP；地板隔音必要性评估） | 方案 v1.3，待实车核验 | [方案书 HTML](brz-audio-soundproof/docs/brz-audio-soundproof-solution.html) |
| [brz-tune/](brz-tune/) | 整车改装总方案：走街为主+赛道按年计（轮胎→刹车→避震→底盘→动力全路线选件、年检合规对照、赛道日手册、预算三档；灰区方案单列备注区） | 方案书 v1.0 | [方案书 HTML](brz-tune/docs/brz-tune-solution.html) |
| [brz-ecu/](brz-ecu/) | ECU 原厂功能：**只开功能不刷动力**——rev hang 关闭 / 降挡补油 / 油门响应（EcuTek 体系 vs 自研 APPS 中间人，可逆优先） | 方案 v1.0 | [方案书 HTML](brz-ecu/docs/brz-ecu-features-solution.html) |
| [tools/](tools/) | 共享工具：ESP32 Arduino core 离线安装脚本（CN 镜像加速，Apple Silicon） | 可用 | — |

## 目录约定

- `brz-<name>/` — 子项目。Arduino 固件子项目的 `.ino` 与文件夹同名（Arduino 硬性要求）。
- `brz-<name>/docs/` — 该项目的方案书/配置文件；项目自己的 README 放项目文件夹内。
- `tools/` — 多个子项目共用的脚本、工具。
- 根 `LICENSE`（GPL-3.0）：`brz-can` 固件继承上游 [can-pulse](https://github.com/DinoLeung/can-pulse)，整仓遵循。
