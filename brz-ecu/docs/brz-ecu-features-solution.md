# BRZ（26 款 ZD8）ECU 原厂功能方案书 —— rev hang / 降挡补油 / 油门响应

> 版本 v1.0 · 2026-12-04 · 调研口径截至 2026-12
> 定位：**只开原厂功能，不刷一阶动力**（动力/一阶留在 [brz-tune](../brz-tune/docs/brz-tune-solution.md) S4）。目标三件事：① 关 rev hang ② 降挡补油 ③ 油门响应曲线。
> 所有价格为行情参考，下单前以实时报价为准；凡「置信度」标注均来自社区一手贴，论坛反爬未取证的已注明。

---

## 1. 目标与边界

| 项 | 内容 |
|---|---|
| 要做 | 驾驶性/功能开关：rev hang 关闭、降挡补油、油门响应曲线 |
| 不做 | 一阶动力调校、头段/三元、任何排放相关改动（与 brz-tune 分工） |
| 硬约束 | **可逆优先**（能刷回原厂 ROM）；不拆三元；不长期依赖欺骗 ECU 的偏方 |
| 手段 | EcuTek ROM 定制 / 国产 OBD 刷写产品 / 自研单片机（仅油门响应可行） |

三件事的技术本质完全不同，别混为一谈：

| 功能 | 本质 | 谁能做 |
|---|---|---|
| rev hang 关闭 | **ECU 软件策略**（松油门节气门故意缓关 → 催化器加热） | 只有改 ROM |
| 降挡补油 | ZD8 原厂**没有**该功能，属新增 | EcuTek Downshift Auto Blip，或自研信号注入（门槛高） |
| 油门响应 | **踏板信号整形**（APPS 双路模拟量） | 外挂盒子（成品成熟）/ 自研 / EcuTek 曲线 |

---

## 2. 结论速览

| 功能 | 最省事路线 | 自研可行性 | 可逆性 |
|---|---|---|---|
| rev hang 关闭 | EcuTek ROM 定制（必须 Master Tuner） | ❌ 不可行（全世界无外挂方案） | 刷回原厂 ROM 即还原 |
| 降挡补油 | EcuTek Downshift Auto Blip（同一份 ROM 里加） | ⚠️ 理论可行、门槛高、风险最高 | 同上 |
| 油门响应 | Pedal Commander PC63（~$300） | ✅ 中-高（APPS 中间人） | OEM 对插，拔掉即回原厂 |

一句话：**rev hang 必须动 ROM；油门响应可以纯外挂；降挡补油放最后。**

---

## 3. rev hang（转速迟滞）

### 3.1 是什么
松油门后转速不干脆回落——原厂故意让节气门保持微开片刻，把未燃混合气送进三元继续氧化（催化器加热/降排放）。代价：降挡转速对不上、换挡粘、跟趾不顺。

- **不是** Flat-foot Shift（FFS）。FFS 是 EcuTek 另一个真实功能（全油门不松离合换挡、ECU 减扭矩控转速），与 rev hang 并存、互不相干。
- ZD8 全球车主公认槽点；2027 款 GR86 官方改款说明也含「优化油门与换挡手感」（车家号 2026 转述）——原厂自己在回应，属真实、可改的驾驶性项目。

### 3.2 为什么没有外挂方案
Revzone（EcuTek Master Tuner）原话：「nothing you replace will cure it / hardware can't fix a software decision」。多轮反证搜索：**没有任何外接盒子/信号拦截产品能关 rev hang**。轻量化飞轮只改善回落观感，不删策略；Pedal Commander 类只改「踩下」曲线，对 rev hang 无效。

### 3.3 三条路（按现实性排序）

1. **等国产 OBD 刷写产品**（最省事）：圈友反馈国产方案在开发测试中，若只开放 rev hang/补油/油门这类功能开关且价格低，优先选它。**价格/时间未知，待跟踪**。
2. **EcuTek（唯一成熟正解）**：
   - Gen2 BRZ/GR86（MY2022+）全系支持（含 PhoneFlash）。
   - **车主不能自刷自调**：ProECU Programming Kit 自刷白名单仅 MY2012–2021；Gen2 车主侧唯一硬件 = **ECU Connect 蓝牙接口**（从 Master Tuner 购，**无公开标价**）+ PhoneFlash，ROM 必须由 Master Tuner 定制，车主只负责刷入。
   - 参考价：Revzone（澳）Stage 1 含 rev hang 删除 **AU$1,895**；北美同类 **US$500–900**；COBB Flash Kit（官方 $725 / 经销商 $550）本质是 COBB 品牌的 EcuTek 调校服务，**同属此体系，绕不开调校师**。
   - 刷回原厂 = 车商收车也看不出（86/BRZ 车商原话），可逆性最好。
   - Kit 硬件是 EcuTek 自家 Vehicle Interface + License 加密狗，**不是** Tactrix Openport。
3. **免刷土办法（不建议长期）**：拔离合器位置传感器（蓝色插头）骗 ECU 常驻空挡 → 绕过 rev hang 与低速迟滞。代价 = 失定速巡航 + 挡位显示（Reddit r/GR86 社区验证，**中置信度**）；年检/故障码风险自担。

### 3.4 纯开源逆向=死路
EcuFlash / RomRaider / rusEFI 均不支持 2022+（仅老 SH705x 平台）；GitHub 穷举「ZD8/GR86/FA24 ecu / denso reverse」= 0 个可用仓库（仅 sparkcyf/subaru-denso-tools 3★ 雏形）。

### 3.5 动手前必须确认
- rev hang 在 ProECU BRZ 里的具体 map 项（节气门关闭速率 / 减速断油相关）与**安全改法**——问 Master Tuner，不要自己猜数值。
- 关闭后冷启动排放与怠速稳定性（催化器加热策略被削弱，需实车观察）。

---

## 4. 降挡补油（Downshift Blip）

### 4.1 原厂有没有
**ZD8 原厂 MT 没有自动补油**（toyota.com / subaru.com 2026 features 页均无 rev match / blip 字样；GR 系只有 GR Corolla / Yaris 的 iMT 有）。EcuTek **Downshift Auto Blip 是「新增」功能**，不是调整原厂已有项。

### 4.2 两条实现路
- **EcuTek 侧**：买 Downshift Auto Blip，可调强度/条件；与 rev hang 同一次 ROM 里做，增量成本主要是调校师工时。**推荐先问报价**。
- **自研侧（阶段 3，最后做）**：原理已验证——摩托 Translogic Blip Assist 串接 ride-by-wire 节气门信号注入，5 段调补油强度/时长；汽车界无民用成品（商业方案全走独立 ECU / 刷写）。
  - 触发源 CAN 只听即可拿：`0x241` 离合开关（B5 & 0x80）、`0x139` 车速、`0x040` 转速；齿比拟合已有 **128.6 / 77.5 / 54.5 / 42.9 / 35.3 rpm per km/h（1–5 挡）**。
  - 难点：离合踩下瞬间双路同步注入目标开度、接合前精确回落，任何超差即 **P2138 跛行**。简单放大器（Pedal Commander 类）做不了，需 comma pedal 级完整架构。
  - 参照（都是固件层，非外挂）：raph559/MS43X001_CUSTOM（BMW MS43 downshift blip 先例）、t556/s54_blip。
  - 结论：**实验性质，先封闭场地验证**，不进日常路线。

---

## 5. 油门响应（唯一能 DIY 的功能）

### 5.1 原理（高置信度）
市售电子油门加速器（Pedal Commander 有 ZD8 适配 SKU **PC63**、Windbooster、Sprint Booster 同类）全部 = **APPS 线束中间人**：OEM 公母对插、不剪线，拦截踏板双路模拟信号 → 曲线修形 → 回传 ECU。官方自认「不增加马力」；第三方实测收益 ≈ 踏板行程缩短 0.1s，「感受真、性能无」。**单片机完全可复制此原理**，这是唯一能 DIY 的对标物。

### 5.2 电气事实
- APPS = **双路独立模拟电压**（Main/Sub），0–5V 比例式。两路可经诊断 PID 实测标定：`GR86_MAIN_ACCEL_SENS` = 7E0.7E8.**221279**、`SUB` = **221278**（8bit ÷ 50 → V，满量程 5.1V）。
- 踏板开度 100Hz 广播于 CAN **0x040**（B4/2.55 = %）——可做独立交叉校验。
- 精确 mV 标定值未公开（维修手册被墙）：ELM327 读 221278/221279（怠速/全开/中间点各记一次）或万用表测踏板插头背针（点火 ON）。
- **各车型双路比例不同**（BMW E90 第二路≈0.5×、Tesla≈2×），必须实测，不能套别人数值。

### 5.3 开源谱系（均核实过 README/源码）
- **comma pedal 生态**（STM32F205，双 ADC→双 DAC，CAN 心跳+CRC+滚动计数控制接管/释放，量产装车数万台）：joeljacobs/Interceptor（2018 鼻祖）、jflorchi/micro_pedal（F303 复刻，无 CAN 命令时直通）、Deggory/Neo-Interceptor-Comma-Pedal-in-KiCad（硬件复刻）。
- **michiel249/VolvoPedalCommander**：Arduino Nano + MCP4725 复刻 Pedal Commander，曲线 `y=(x^i)/(255^(i-1))`，**已装车路试**。踩坑：踏板实际信号范围 **8–88%**（非 0–100%）；默认 Arduino PWM ECU 不认，需硬件定时器重配；引入 **~5ms 延迟**。
- **Wim426F/Pedal-interceptor**：STM32F205 三状态机（PASSTHROUGH / THROTTLEGATING / DRIVEBYWIRE）+ CAN CRC8(poly 0xD5) + 超时回退。金句：「0mV 输出看起来就像传感器故障」——输出必须保持在合理窗口内。

### 5.4 P2138 风险（高置信度）
双路电压必须按固定比例同步变化，不一致 → **CEL + Reduced Power 跛行**。Pedal Commander 官方 FAQ 自认：行驶中切模式、ECU 未休眠时安装都会亮灯。ZD8 判定窗口未知，需台架 + OBD 逐步验证。

### 5.5 fail-safe 设计（按优先级，缺一不可）
1. **常闭继电器上电默认物理直通**；MCU 断电/死机 = 自动回原厂信号（comma 同款架构）。
2. 输出**钳位**在实测 [松开电压, 满程电压] 窗口内。
3. 压摆率限制；双路差值持续校验。
4. 模式切换**仅松油门时**生效。
5. 可选 CAN 只听（ASC 口 + ESP32，与 brz-can 同架构）做闭环校验。
6. OEM 对插即插即拔，故障秒回原厂。

### 5.6 实施阶梯
ELM327 标定 → 面包板直通验证（零修改过车）→ 加映射曲线 → 继电器 fail-safe → 长期使用。**不建议无 fail-safe 直接长期道路使用。**

### 5.7 成本
ESP32-C3 / STM32F205 板 ¥30–80 + 双 ADC/DAC ¥10 + OEM 公母对插线束 ¥100 级 + 继电器 ¥10。比 Pedal Commander（~$300）便宜一半以上，但要多做标定与安全验证。

---

## 6. 与其它子项目的边界

| 子项目 | 关系 | 边界 |
|---|---|---|
| [brz-tune](../brz-tune/docs/brz-tune-solution.md) | S4 的 EcuTek 一阶是**动力**路线，本方案是**功能开关** | 同一份 ROM 可一次做完，但决策分开：一阶=灰区(排放实测/保险)、功能=可逆且不改排放特征 |
| [brz-can](../brz-can/README.md) | CAN 只听架构同源（ASC 口 50Hz 全帧） | brz-can 只记录不控制；油门板可复用它验证车速/转速 |
| [brz-auto-fold](../brz-auto-fold/docs/brz-auto-fold-solution.md) | **物理分板，不做深度联动** | 升窗触点=瞬时动作、失效后果轻；油门=高精度模拟中继、事关行车安全，必须独立板 + 常闭直通；仅共享取电/外壳/对插工艺 |

年检口径：rev hang 关闭、油门曲线不改排放特征，目视/排放检测看不出；**EcuTek 刷写本身属灰区**（同 brz-tune S4 口径），但可刷回原厂 ROM，复原成本 ≈ 一次工时。

---

## 7. 预算与采购

| 项 | 参考价 | 备注 |
|---|---|---|
| EcuTek ECU Connect 蓝牙接口 | 无公开标价（Master Tuner 购） | Gen2 车主侧唯一硬件 |
| Master Tuner ROM 定制（含 rev hang / Downshift Auto Blip） | AU$1,895 / US$500–900 | Revzone 澳价含 Stage 1 |
| COBB Flash Kit | $550–725 | 同属 EcuTek 体系，绕不开调校师 |
| Pedal Commander PC63 | ~$300 | 油门响应成品，OEM 对插 |
| 自研油门响应板 | ¥150–300（板+线束） | 需自标定 + fail-safe |
| ELM327 | ¥50–150 | 标定踏板双路必买 |

| 档 | 内容 | 合计 |
|---|---|---|
| A 只改油门响应 | 成品 PC63 或自研板 | ¥300 / ¥150–300 |
| B + rev hang | A + Master Tuner ROM | +¥4000–13000 → 累计 ~¥0.5–1.4 万 |
| C + 降挡补油 | B 的同一份 ROM 里加 Auto Blip；自研另算 | 增量以调校师报价为准 |

> 优先级建议：**先 A（立竿见影、可逆、便宜）→ 攒信息问 B 报价 → 降挡补油最后**。

---

## 8. 待验证清单

- [ ] rev hang 的 ProECU map 项与安全改法（问 Master Tuner，别猜）
- [ ] 国产 OBD 刷写产品价格/上市时间（最省事路线）
- [ ] 踏板双路实测电压范围（ELM327 221278/221279 或背针万用表）
- [ ] ZD8 的 P2138 判定窗口（台架 + OBD 监控）
- [ ] 降挡补油所需 CAN 帧在 ASC 口是否齐全（0x241 离合 B5 已确认可读）

---

## 9. 信息来源

- EcuTek：`ecutek.com/subaru-brz-gen-2-toyota-gr-86-support/`、`ecutek.com/proecu-programming-kit-supported-ecus/`
- Revzone（rev hang 为什么不能外挂）：`revzone.com.au/vehicles/gr86-brz/rev-hang/`
- Pedal Commander 双路/P2138：官方 FAQ、outbackjoe 分析、pedalcommander.cn ZD8 SKU
- Translogic Blip Assist（摩托补油原理）：`translogicusa.com/blip-assist.php`
- CAN/踏板帧与齿比：OBDb/Toyota-GR86 signalsets、Clamshell-Patty/gr86-brz-shift-analyzer
- 社区验证：Reddit r/GR86（拔离合传感器骗子法，中置信度）、gr86.org / ft86club 讨论帖（反爬未完全取证）
- 记忆页：`brz-obd-ecutek.md`（EcuTek 体系）、`brz-ecu-diy.md`（DIY 三路分级）

---

<p align="right"><em>v1.0 · 2026-12-04 · 随仓库更新；HTML 版：<code>brz-ecu/docs/brz-ecu-features-solution.html</code></em></p>
