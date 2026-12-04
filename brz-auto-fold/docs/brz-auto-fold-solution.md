# BRZ Auto Fold 方案书 — 锁车自动收后视镜 + 自动升窗（独立小板）

> 版本 v1.0 · 2026-12-02 调研定稿 · 状态：M0 方案阶段
> 适用车型：2026 款 Subaru BRZ（ZD8 二代，自带电动收后视镜 + 全车一键升窗 + 防夹）
> 与 `brz-can/` 电路完全独立：单独一块 ESP32-C3 板，装驾驶门板内，不共用、不影响现有 CAN+GPS 项目。
> 但**施工窗口重叠**：门板要拆，`brz-audio-soundproof` 四门隔音、`brz-can/display` 屏线（A 柱/门框胶条）也走同一扇门——建议一次拆装排窗口。

---

## 0. TL;DR

| 项 | 结论 |
|---|---|
| 做不做 | 可行，且有大量商业成品验证过同一路线 |
| 技术路线 | **不走 CAN**。模拟取线：监听门锁插头 LOCK/UNLOCK 脉冲 → 继电器脉冲模拟后视镜"折叠"按键和车窗"一键升"按键 |
| 硬件成本 | ~¥40（ESP32-C3 SuperMini + 4路继电器 + 光耦 + DCDC） |
| 安装 | 驾驶门板内，全部并连/压接，**不剪任何原厂线**，完全可逆 |
| 核心风险 | 二档(auto)触点必须找对——只触发一档会绕过原厂防夹（见 §5.3，安全关键） |
| 备选 | 淘宝专车模块 ¥200–400（原理完全相同，想省事直接买） |

---

## 1. 背景与目标

26 款 BRZ 有电动收后视镜和全车一键升窗，但锁车时不会自动收镜/关窗。JDM 原厂有 "DOOR MIRROR AUTO SYSTEM" 选装件（件号 H2717CC000，约 ¥15K，且需门铰链 JDM 粉色插头），不值。

**目标：**
- 锁车 → 自动折叠后视镜 + 关闭所有未关车窗
- 解锁 → 自动展开后视镜（可配置关闭）
- 独立小板，与 brz-can 物理隔离（用户明确接受再买一块板）
- 完全可逆安装，休眠电流 <5mA，冬季防冻保护

**非目标：**
- 不做 CAN 注入、不逆向车身协议（理由见 §2.2）
- 不改原厂功能逻辑（原厂开关一切照常）

---

## 2. 可行性调研结论（2026-12-02，证据已核实）

### 2.1 一代(ZC6) / 二代(ZD8) 对比：本任务触点完全通用

| 维度 | 一代 ZC6 | 二代 ZD8（26款） | 影响 |
|---|---|---|---|
| 取锁车信号 | 门锁插头 3 线（常电+LOCK+UNLOCK） | 相同（22款BRZ加装帖实证） | ✅ |
| 折叠镜触发 | 割入镜开关连接器 | 相同（Trac ZD8 PnP 装门内） | ✅ |
| 升窗 | BRZ 全车一键+防夹（丰田86才只有主驾） | 26款 BRZ 同样全车一键+防夹 | ✅ |
| 常电 | 驾驶座下 OP 连接器 | 门板内取电，不行就走门铰链波纹管引舱内常电 | 位置微调 |
| OBD-II CAN 广播 | 有（pin 6/14 直读，门开 ID 0x374/0x375 已解码） | **无**（静默，须走 ASC/DCM 口） | ❌ |
| CAN ID | 0x140/0xD1/0x374-375… | 0x40/0x139…，body 0x328-0x33B 全未解码 | ❌ |
| 门锁 CAN ID | 无人解出 | 无人解出 | 两代都得自己抓 |

### 2.2 为什么不走 CAN（决定性理由）

1. 二代 OBD-II 口不再广播 CAN，接总线必须走 ASC/DCM 口（ft86 gen2.md 实证）
2. **两代都无人公开解码门锁/车窗/后视镜 CAN ID**（OBDb 信号库 2026 款全是动力/底盘信号，无 body 条目；ft86 wiki body ID 全未解码）
3. 最有说服力：**连 CAN 最容易读的一代，社区做自动收镜也全都选模拟三线**——Rakuten df_brz.pdf 配线图（3 根线：常电+锁+解锁）、gt86ownersclub 2025 年帖、二代淘宝/Trac/Hachi 模块，全是同一套路
4. 模拟方案不需要 CAN 收发器，BOM 更便宜，且不碰总线零协议风险

### 2.3 商业佐证（原理即本方案）

- [Trac Electronics ZD8 模块](https://tracelectronics.com.au/shop/auto-folding-mirror-module-suits-subaru-brz-zd8/)（澳）：100% PnP 免剪线，装门板内
- [Hachi Electronics 套件](https://hachielectronics.com/products/2022-gr86-brz-pnp-auto-folding-side-mirrors)（$1,100）：收镜+升窗一体；**贵在换 JDM 后视镜**——26款BRZ 本身有电动收镜，我们只需要控制逻辑。"USDM window switch can be reused" 侧面确认二代升窗=模拟开关按键
- [Rakuten df_brz.pdf](https://www.rakuten.ne.jp/gold/vs1/pdf/autmir/df_brz.pdf)（一代配线图，可直接"抄思路"）：镜开关连接器割入 + 门锁/解锁信号 + OP 常电；ACC 下 15 秒内按 5 次解锁键 = 功能开关（防冻）
- JDM 原厂件讨论：[gr86.org thread 12859](https://www.gr86.org/threads/japanese-factory-option-door-mirror-auto-system.12859/)

---

## 3. 系统架构

```
                     ┌──────────────────────────┐
 门锁插头 LOCK 脉冲 ──┤光耦①      ESP32-C3      ├─继电器①── 并连镜开关 [FOLD] 触点
 门锁插头 UNLOCK脉冲 ─┤光耦②    (深度睡眠,      ├─继电器②── 并连镜开关 [UNFOLD] 触点
 门内常电(+12V) ──┬───┤分压保护    事件驱动)     ├─继电器③── 并连左窗开关 [UP 二档] 触点
                 DCDC│                          ├─继电器④── 并连右窗开关 [UP 二档] 触点
 门内 GND ─────────┴──┤(可选)DS18B20 温度         │
                     └──────────────────────────┘
```

- **输入**：LOCK / UNLOCK 脉冲（光耦隔离，反极性正好天然区分两个事件）、常电、（可选）车外温度
- **输出**：4 路继电器触点，全部**并连**在原厂开关触点上，与原厂开关共存互不干扰
- **供电**：门内常电（探线确认）；找不到就从舱内 OP 连接器/保险丝盒经门铰链波纹管引入（df_brz 一代同款做法），**必须加 1A 保险丝**
- 全程**不向车辆总线/ECU 写任何东西**，原厂开关照常工作

---

## 4. 硬件清单（BOM ~¥40）

| 物品 | 数量 | 参考价 | 备注 |
|---|---|---|---|
| ESP32-C3 SuperMini | 1 | ¥10 | 自带 TWAI（留以后玩 CAN）；USB-C 烧录 |
| 4路继电器模块（**高电平触发**型，光耦隔离） | 1 | ¥12 | 触点无极性顾虑；高触发型防上电误动作 |
| PC817 光耦 ×2 + 限流电阻 4.7kΩ×2 | 1 组 | ¥3 | 输入侧 12V→光耦 LED（~2mA） |
| MINI560 / MINI360 12V→5V DCDC | 1 | ¥3 | 输入端加 1A 保险丝 + TVS（SMAJ15A） |
| DS18B20 温度传感器（可选） | 1 | ¥3 | 冬季自动禁用折叠 |
| 压接端子/热缩管/AWG22 散线/防水胶壳 | 若干 | ¥10 | **禁用电刺**（df_brz 原文警告） |
| 魔术贴（固定模块用） | 1 | — | Trac 模块同款固定方式 |

输出脚位规划（C3 SuperMini，避开 strapping 脚 GPIO2/8/9）：

| GPIO | 方向 | 用途 |
|---|---|---|
| 3 / 4 / 5 / 10 | 输出 | 继电器①镜FOLD / ②镜UNFOLD / ③左窗UP / ④右窗UP |
| 6 / 7 | 输入(中断) | 光耦 LOCK / UNLOCK |
| 0 | 输入 | DS18B20（可选） |
| 20 / 21 | UART | 调试日志 |

> 每个输出脚加 10k 下拉，确保 Boot 瞬间继电器不误吸。继电器模块选**高电平触发**：睡眠时 GPIO 低 = 全部断开，上电/Deep sleep 期间天然安全。

---

## 5. 取信号详解（探线指南）⚠️ 安全关键

### 5.1 门锁插头（触发源）

- 丰田系锁电机组件由车身 ECU 内的 LOCK/UNLOCK 双继电器驱动（一代电路图佐证：Main Body ECU → DR LOCK/SET + DR UNLOCK relay → Door Lock Motor Assembly LH/RH），锁/解锁时在电机线上出现**极性相反的 +12V 脉冲**（各约 0.5–1s）
- 两只光耦**反向并联**分别抓两个方向：光耦①导通=LOCK，光耦②导通=UNLOCK，天然去歧义
- 光耦输入侧串 4.7kΩ（12V → LED ~2mA，不增加原厂驱动负担）

### 5.2 后视镜开关连接器

- 拆镜开关面板，按 FOLD / UNFOLD 键，万用表找导通触点对
- 继电器触点**并连**该触点对（拔下插头做对插，或压接）

### 5.3 车窗开关 UP 线 ⚠️ 本方案最重要的安全细节

丰田窗开关是两档行程：
- **一档**（轻按）= 手动点动升降，**没有防夹**
- **二档**（按到底）= 触发原厂 auto 一键升降，**带防夹**

所以：
1. 探线时区分两个行程的导通对，**继电器必须并"二档独有的导通对"**——脉冲触发的是原厂 auto-up，防夹全程有效
2. ⚠️ 如果并错成一档触点，脉冲再长也只是手动模式，窗遇障碍**不会回弹**——绝对不可接受
3. 探线方法：静止状态记录全针脚通断 → 轻按一档再记录 → 按到底二档再记录，对比差集即二档独有触点
4. 脉宽默认 600ms（确保越过 auto 触发阈值后释放）；不要长按到全程（绕过 auto 逻辑同样危险）

### 5.4 常电与地

1. 首选：门内线束找常电（万用表，钥匙拔出仍有 +12V）
2. 找不到：舱内 OP 连接器（一代 df_brz 同款位置）或保险丝盒 add-a-circuit，经门铰链波纹管穿入门内，**串 1A 保险丝**
3. 地：门内就近搭铁点或线束地线

### 5.5 探线记录纪律

- 拆门板前**断开电瓶负极**
- 每根线拍照 + 记录（线色 / 连接器号 / 针脚号 / 万用表读数），回填到 `brz-auto-fold/wiring.md`（模板见 §9.1）
- 只用压接/焊接，**禁用电刺（scotch lock）**

---

## 6. 固件设计

### 6.1 目录规划

```
brz-diy/
├─ brz-can/                    # 现有 CAN+GPS→RaceChrono 项目，不动
├─ brz-auto-fold/              # 本项目（M1 时创建固件）
│  ├─ docs/
│  │  └─ brz-auto-fold-solution.md  # 本方案书
│  ├─ brz-auto-fold.ino        # 主逻辑（M1 时创建）
│  ├─ config.h                 # 可调参数（下表）
│  └─ wiring.md                # 探线记录（装车后回填）
└─ tools/                      # 共享工具（ESP32 core 离线安装脚本等）
```

### 6.2 参数表（存 NVS，config.h 给默认值）

| 参数 | 默认 | 说明 |
|---|---|---|
| `FOLD_ON_LOCK_COUNT` | 1 | 锁几次触发折叠（1=立即；2=双击确认，冬季友好） |
| `LOCK_SETTLE_MS` | 1000 | 锁车后延时，等门锁电机动作完成 |
| `DOUBLE_LOCK_CANCEL_MS` | 3000 | 此窗口内第二次 LOCK = 取消意图（若已折叠则展开恢复） |
| `MIRROR_FOLD_PULSE_MS` | 300 | 折叠脉宽 |
| `MIRROR_UNFOLD_PULSE_MS` | 300 | 展开脉宽 |
| `WIN_UP_PULSE_MS` | 600 | 升窗脉宽（须 > auto 触发阈值；只触发二档） |
| `WIN_ENABLE` | true | 升窗总开关 |
| `UNFOLD_ON_UNLOCK` | true | 解锁自动展开镜 |
| `MIN_TEMP_C` | -2 | 低于此温度自动禁用折叠（防冻，可选传感器） |
| `AWAKE_AFTER_EVENT_MS` | 5000 | 最后一个事件后保持清醒时间（等二次锁车），到点回深睡 |

### 6.3 状态机（事件驱动，事务式，深睡丢失状态无影响）

```
DEEP_SLEEP (5µA, EXT1: LOCK|UNLOCK 任一变高唤醒)
   │ LOCK 中断
   ▼
COUNT_LOCKS ──达到 FOLD_ON_LOCK_COUNT──► SETTLE(1s) ──无二次LOCK──► ACT_FOLD
   │ 3s 内第二次 LOCK                                   │ 镜FOLD 300ms
   ▼                                                    │ 间隔 200ms
CANCEL (若已动作→UNFOLD恢复) ◄──────────────────────────►│ 窗L 600ms
                                                        │ 间隔 200ms
UNLOCK 中断（任意时刻）──► ACT_UNFOLD（镜UNFOLD 300ms）◄────┘ 窗R 600ms
   │
   ▼ 距最后事件 5s
回 DEEP_SLEEP
```

要点：
- **Deep sleep 唤醒**：光耦输出接 GPIO，EXT1 任一变高唤醒（C3 ~5µA；整机睡眠 <5mA 达标，继电器高触发型睡眠时全断）
- 脉冲时长数百 ms，唤醒延迟几 ms，不会漏事件
- 锁/解锁去抖 50ms；动作中若收到 UNLOCK，先中止当前序列再展开
- 行驶中不会锁车（遥控锁车必然在车外/停车状态），不做车速判断；保险起见 LOCK 后若 60s 内 UNLOCK，视为误动作自动恢复（可配）
- 日志走 USB-CDC，调试开关宏控制，量产关闭

### 6.4 主循环骨架（M1 实现参考）

```cpp
// brz-auto-fold.ino 骨架 —— M1 台架版
#include "config.h"

constexpr gpio_num_t PIN_LOCK   = GPIO_NUM_6;   // 光耦① OUT
constexpr gpio_num_t PIN_UNLOCK = GPIO_NUM_7;   // 光耦② OUT
constexpr gpio_num_t PIN_MIRROR_FOLD   = GPIO_NUM_3;
constexpr gpio_num_t PIN_MIRROR_UNFOLD = GPIO_NUM_4;
constexpr gpio_num_t PIN_WIN_L = GPIO_NUM_5;
constexpr gpio_num_t PIN_WIN_R = GPIO_NUM_10;

volatile uint32_t s_lastLockMs = 0, s_lastUnlockMs = 0;
volatile uint32_t s_lockCount = 0;

void IRAM_ATTR onLockPulse()   { /* 记时间戳 + 唤醒标志，去抖 50ms */ }
void IRAM_ATTR onUnlockPulse() { /* 同上 */ }

void pulse(gpio_num_t pin, uint32_t ms) {
  digitalWrite(pin, HIGH);
  delay(ms);                       // 事务式逻辑，阻塞无妨
  digitalWrite(pin, LOW);
}

void setup() {
  // 输出默认 LOW + 内部下拉（10k 外部兜底），高触发继电器全断
  // EXT1 唤醒掩码：PIN_LOCK | PIN_UNLOCK，任一变高
  // 读 NVS 配置 → 覆盖 config.h 默认值
}

void loop() {
  // 1. 收集事件窗口内的 LOCK/UNLOCK 序列
  // 2. 按 §6.3 状态机决策（含二次锁车取消、温度禁用）
  // 3. 执行脉冲序列：FOLD → WIN_L → WIN_R（或 UNFOLD）
  // 4. AWAKE_AFTER_EVENT_MS 无新事件 → esp_deep_sleep_start()
}
```

（M1 台架版先跑通时序与休眠电流，装车版再加 DS18B20 与 NVS 参数化。）

---

## 7. 台架测试（M1，不上车）

| # | 测试项 | 方法 | 通过标准 |
|---|---|---|---|
| 1 | 时序 | 按钮模拟 LOCK 光耦信号，逻辑分析仪/万用表看 4 路输出 | 脉宽/间隔符合 §6.2 |
| 2 | 二次锁车取消 | 3s 内两次 LOCK | 不动作；先动作后二次锁 → UNFOLD 恢复 |
| 3 | 动作中解锁打断 | WIN_L 执行中给 UNLOCK | 中止序列，立即 UNFOLD |
| 4 | 休眠电流 | USB 电流表 | 整机 <5mA，继电器全断 |
| 5 | 唤醒可靠性 | 连续 50 次随机 LOCK/UNLOCK | 0 漏检 |
| 6 | 上电安全 | 反复上电 | 无继电器误吸 |

## 8. 上车安装（M3）

1. 断电瓶负极 → 拆驾驶门板（卡扣，先拍照卡扣位置）
2. 按 §5 探线，回填 `wiring.md`
3. **分步上线**：先只接继电器①（镜FOLD）验证锁车收镜 → 再接③④（升窗）→ 最后接②（解锁展开）
4. 模块魔术贴固定门板内侧防水区（Trac 同位置）
5. 验证清单：锁车→镜折+双窗升 ✓；解锁→镜开 ✓；3s 双锁→不折 ✓；原厂开关一切照常 ✓；过夜电瓶压降可忽略 ✓
6. 装回门板，长期观察一周电瓶电压

---

## 9. 风险与对策

| 风险 | 对策 |
|---|---|
| 一档/二档触点接错 → 绕过防夹 | §5.3 探线差集法 + 分步上线先验证 + 脉宽 600ms 只触发 auto |
| 冬季冻镜强折坏电机 | `MIN_TEMP_C` 自动禁用 + 双击锁车手动取消（商业模块同款逻辑） |
| 门内无常电 | 舱内 OP/保险丝盒引线（df_brz 同款）+ 1A 保险丝 |
| 锁车在车内误触发 | 罕见场景；UNLOCK 兜底恢复；可升级为 FOLD_ON_LOCK_COUNT=2 |
| 破线/电刺锈蚀 | 全程压接/焊接 + 防水胶壳，完全可逆 |
| 板子挂了影响原厂 | 所有输出都是并连触点的继电器，拔掉模块=恢复原厂 |

## 10. 里程碑

- **M0** 方案定稿（本文档）✅ 2026-12-02
- **M1** 台架原型：C3+继电器板+按钮模拟，验证时序/休眠/唤醒（对应 §7）
- **M2** 探线：拆门板记录线色/针脚，回填 `wiring.md`，拍照存档
- **M3** 装车：分步上线（§8）
- **M4** 打磨：DS18B20、NVS 参数化、3D 打印外壳、一周电瓶观察

## 11. 参考资料

- [timurrrr/ft86 · can_bus/gen1.md](https://github.com/timurrrr/ft86) — 一代 OBD 广播、0x374/0x375 门开 ID、车身 ECU 锁继电器电路
- [timurrrr/ft86 · can_bus/gen2.md](https://github.com/timurrrr/ft86) — 二代 OBD 静默、ASC/DCM 接入点
- [Rakuten df_brz.pdf](https://www.rakuten.ne.jp/gold/vs1/pdf/autmir/df_brz.pdf) — 一代专用模块配线图（本方案直接原型）
- [Trac Electronics ZD8 模块](https://tracelectronics.com.au/shop/auto-folding-mirror-module-suits-subaru-brz-zd8/) / [Hachi Electronics 套件](https://hachielectronics.com/products/2022-gr86-brz-pnp-auto-folding-side-mirrors) — 二代商业成品（功能规格=本方案）
- [gr86.org · JDM Factory Option Door Mirror Auto System](https://www.gr86.org/threads/japanese-factory-option-door-mirror-auto-system.12859/) — 原厂件/粉色插头
- [gt86ownersclub · Folding Mirror kit](https://www.gt86ownersclub.co.uk/threads/folding-mirror-kit.21402/) — 一代 3 线制实证（2025）
- [zol 参数页](https://auto.zol.com.cn/1083/10837556_param.html) — BRZ 全车一键升降+防夹佐证
