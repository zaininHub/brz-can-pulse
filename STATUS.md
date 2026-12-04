# 进度总表（STATUS）

> 全仓唯一的"现在到底到哪一步"的地方。每次有进展就更新这张表，别让状态散落在各个 README 里。
> 更新日期：**2026-12-04**

## 一、子项目状态

| 子项目 | 阶段 | 状态 | 卡点 / 下一步 |
|---|---|---|---|
| **brz-can**（CAN+GPS→RaceChrono） | 固件 | ✅ 完成 | 无。658KB/30%，esp32 3.3.12 全量编译通过 |
| | BLE 连通 | ✅ 完成 | RaceChrono 三能力（GPS/CAN bus/Monitor）全勾连接稳定，0 断开 |
| | GPS 硬件 | ⏳ 差 4 根线 | **缺公对公杜邦线**（2.54 排针形态）→ 到手后按 README §5.1 接线锁星 |
| | ASC 取电取 CAN | ⏳ 待压接 | T 桥胶壳+端子**已到货**（¥21）；线材规格已定；按 README §2.3 六步做 |
| | 上车实测 | ⏳ 待前两项 | 之后跑 M3：全 PID 验证 + 圈速闭环 |
| **brz-can/display**（报警头小屏） | 方案 | ✅ 定案 v1.2 | 15 章方案书 + 固件 5 文件已就绪 |
| | 硬件 | ⏳ 未下单 | 微雪 ESP32-S3-Touch-LCD-1.46B ¥149.48 |
| **brz-auto-fold**（锁车收镜+升窗） | 方案 | ✅ 定稿 M0 | 待打样，独立 ESP32-C3 小板 |
| **brz-audio-soundproof**（隔音+音响） | 方案 | ✅ v1.3 | 待实车核验（中音位/门板尺寸） |
| **brz-tune**（整车改装总案） | 方案 | ✅ v1.0 | 待确认实车版本（STI Sport 与否）决定 S2 优先级 |

## 二、手上零件的状态

| 零件 | 状态 | 备注 |
|---|---|---|
| 微雪 ESP32-S3-RS485-CAN 主板 | 📦 已到 | 台架已点亮、已烧录 |
| 微雪 LC76G GPS 模块 | 📦 已到 | 8P SH1.0 母座，**不能直插主板 4P 座** |
| 公对公杜邦线（4 根） | ❌ **缺** | 2.54 排针形态，淘宝几块钱一板；到手即可锁星 |
| TE 1376106-1 公胶壳 + 1376109-1 公端子 | 📦 已到 | ¥21 那单 |
| TE 1318386-1 母胶壳 + 1123343-1 母端子 | 📦 已到 | 同上 |
| 22AWG 17/0.12TS 0.2mm² 外径 1.6mm 线 | 📦 已到 | 压接时**铜丝对折填满压线筒** |
| 热缩管 2:1 双壁带胶 φ2.4/φ3.2 | 📦 待买 | 压接必需件，几块钱 |
| 布基绒布胶带 + 尼龙扎带 | 📦 待买 | 车内走线固定 |
| 机油压力/温度传感器（可选） | ❌ 未买 | 装时把 `ENABLE_OIL_SENSOR` 改回 1 |
| 微雪 1.46B 屏（display） | ❌ 未买 | ¥149.48 |

## 三、文档索引

| 文档 | 内容 | 版本 |
|---|---|---|
| [brz-can/README.md](brz-can/README.md) | 保姆级全流程：硬件/接线/T 桥教程/材料/烧录/台架/上车/排错/踩坑 12 条 | 持续更新 |
| [brz-can/docs/brz-can-solution.html](brz-can/docs/brz-can-solution.html) | 方案书：总览/架构/改动对照/测试/风险/路线图 | v2.4 |
| [brz-can/display/brz-can-display-solution.html](brz-can/display/brz-can-display-solution.html) | 报警屏方案（15 章） | v1.2 |
| [brz-auto-fold/docs/](brz-auto-fold/docs/) | 自动收镜升窗 | M0 |
| [brz-audio-soundproof/docs/](brz-audio-soundproof/docs/) | 隔音 + 音响三阶段 | v1.3 |
| [brz-tune/docs/](brz-tune/docs/) | 整车改装总案 + 年检合规 | v1.0 |
| [index.html](index.html) | 浏览器主入口（卡片式导航） | — |

## 四、最近的三个关键结论（省得再踩）

1. **RaceChrono "连上 1 秒就断"** = 建 DIY 设备时勾选的能力，App 会逐项校验固件有没有对应特征值；缺一个就静默断开、连 0x0001 都不读。本版 0x0001–0x0006 已补全。
2. **GRZ 的 ASC 口要保声浪，必须 16 芯全部直通**，只跳 4 根等于剪断 ASC 音频线。
3. **`LOG_LOCAL_LEVEL=0` 不是 DEBUG 而是 NONE**（IDF 里 0=NONE/5=VERBOSE），会把整份草图的自定义日志编掉，表现为"回调根本没触发"的假象。
