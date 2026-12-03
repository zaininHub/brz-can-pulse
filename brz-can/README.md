# BRZ CAN Pulse — Waveshare ESP32-S3 移植版

通过 BLE（低功耗蓝牙）把 2022+ Toyota GR86 / Subaru BRZ（ZN8/ZD8）车身 CAN 总线数据和 10 Hz GPS 数据实时推送给 [RaceChrono](https://racechrono.com)，用于圈速/数据分析。

- 本项目是 [can-pulse](https://github.com/DinoLeung/can-pulse)（GPL-3.0）向 **微雪 Waveshare ESP32-S3-RS485-CAN + LC76G GPS 模块** 的移植版。
- 完整方案书（硬件/软件全流程 + 改动对照）：[docs/brz-can-solution.html](docs/brz-can-solution.html)
- 车内可视化 / 报警头子项目（微雪 1.46B 圆屏，UART 有线分板）：[display/](display/) · [方案书](display/brz-can-display-solution.html)
- 新项目方案书（锁车自动收后视镜 + 自动升窗，独立 ESP32-C3 小板）：[../brz-auto-fold/docs/brz-auto-fold-solution.md](../brz-auto-fold/docs/brz-auto-fold-solution.md)
- RaceChrono PID 配置文件（ZD8 导出，原作提供）：[docs/ZD8.rcz](docs/ZD8.rcz)

**当前进度（2026-12-03）**：

| 阶段 | 状态 |
|---|---|
| 阶段 1：台架点亮 + 烧录 | ✅ 完成 |
| BLE → RaceChrono 连接（GPS/CAN bus/Monitor 三能力全勾） | ✅ 完成（踩坑 #1，见十二节） |
| LC76G GPS 模块 | 📦 已到货（12-03），买公对公杜邦线后按 5.1 接线锁星 |
| 阶段 3：ASC 线上车读 CAN | ⏳ 待做 |
| 机油传感器（可选） | ⏳ 待买，装时开 `ENABLE_OIL_SENSOR` |
| 报警头小屏（display/ 子项目） | ⏳ 固件已就绪待硬件 |

---

## 一、硬件清单

| 物品 | 数量 | 说明 | 参考价 |
|---|---|---|---|
| [微雪 ESP32-S3-RS485-CAN 开发板](https://www.waveshare.net/wiki/ESP32-S3-RS485-CAN)（WiFi/BLE 版） | 1 | 主控，板载隔离 CAN 收发器 + USB-C | ¥119 |
| [微雪 LC76G GPS 模块](https://www.waveshare.net/wiki/LC76G_GPS_Module) | 1 | GNSS 五星座，板载 IPEX 座（MHF I 代）+ 贴片天线。**已到货** | ¥86 |
| 公对公杜邦线 | 4 | 连接主板 4P 线与 GPS 8P 线（两头都是母头，需公针桥接） | ¥3 |
| IPEX 1 代有源 GPS 天线（3-5 米） | 1（可选） | 车装用，贴后视镜/前挡玻璃内侧；台架用贴片天线即可 | ¥10-15 |
| ASC 延长线（GR86/BRZ 16P JST 对插线） | 1 | 你已备好（带香蕉插头那条即可） | — |
| USB-C 数据线 | 1 | 烧录/台架供电 | — |
| 杜邦线或散线 4 根 | 4 | 延长线香蕉头 → 板上螺丝端子 | — |

> GPS 模块板边是 **SH1.0 8Pin 白色插座**（不是 4Pin，也不是排针），主板侧是 **SH1.0 4Pin 白色插座**——两头各自插好配线后，自由端都是母头（孔），需要 4 根公对公杜邦线桥接。详见 **5.1**。主板 SH1.0-4P 座丝印 **GND/3V3/GPIO2/GPIO1**（官方 docs 核对）；注意板上还有一颗 **RTC 电池座（2P）也是 SH1.0**，别插错。

## 二、接线（上车才用，台架不用）

ASC 接口（16P JST，对插公头侧的线序）：

| ASC Pin | 信号 | 接到主板上 | 线色参考 |
|---|---|---|---|
| 4 | CAN_H | CAN 端子 **H** | — |
| 12 | CAN_L | CAN 端子 **L** | — |
| 11 | +12V ACC | DC 电源端子 **V+**（7–36V） | — |
| 1 或 9 | GND | DC 电源端子 **V-** | — |

- 总线 500 kbit/s；固件工作在**只听模式**，不会向车辆总线发任何东西。
- 板上 120Ω 终端电阻默认不焊——**保持不焊**，车身总线两端已有终端电阻。
- ⚠️ 不要同时接 USB-C 和 12V 端子供电。台架/烧录用 USB，上车只用 12V。
- GPS 模块尽量装在车内靠挡风玻璃处（原装延长线够长）。

## 三、软件准备（Arduino IDE）

1. 打开已装的 **Arduino IDE 2.x**。
2. `Arduino IDE → Settings…`（Windows 是 File → Preferences），在 **Additional boards manager URLs** 填：
   ```
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```
   > 如果下载不动（网络原因），挂代理后重试，或用镜像：`https://espressif.cn.github.io/arduino-esp32/package_esp32_index.json`
3. **Boards Manager** 搜索 `esp32`，安装 **esp32 by Espressif Systems**（3.x）。
4. 用 Arduino IDE 打开 `brz-can.ino`（本文件夹就是 Arduino 草图）。
   > **GPS 解析库无需装**：TinyGPSPlus **v1.1.0 已内嵌在草图根目录**（`TinyGPS++.h/.cpp`、`TinyGPSPlus.h`，LGPL-2.1，取自官方 master）。它会自动优先于你本机可能装过的旧版库（1.0.3 的 API 缺 `FixQuality()`，内嵌就是为了让编译不挑环境）。
   > **BLE 库要装**：Library Manager 搜 **NimBLE-Arduino**，装 **2.x**（esp32 板包自带的 BLE 库实测不行，见踩坑 #1）。

### 板子参数（Tools 菜单，逐项照抄）

| 选项 | 值 |
|---|---|
| Board | **ESP32S3 Dev Module** |
| USB CDC On Boot | **Enabled** |
| CPU Frequency | 240MHz |
| Flash Mode | **QIO 80MHz** |
| Flash Size | **16MB (128Mb)** |
| Partition Scheme | **16M Flash (2MB APP/12.5MB FATFS)** |
| PSRAM | **OPI PSRAM** |
| Upload Speed | 921600 |
| USB Mode | Hardware CDC and JTAG |
| Port | 插上开发板后出现的 `/dev/cu.usbmodem…`（Mac）或 `COMx`（Win） |

## 四、编译与烧录

1. 点左上角 **✓**（Verify）编译。首次会慢（拉库）。
2. USB-C 连板子，点 **→**（Upload）烧录。
3. 打开 **串口监视器**，波特率 **115200**，按板上 **RST** 复位。应看到：
   ```
   I (xxx) can_bus: CAN ready (listen-only, 500 kbit/s, TX=15 RX=16)
   I (xxx) gps: LC76G GPS ready (115200 baud, 10 Hz)
   I (xxx) rc_ble: RaceChrono BLE ready
   I (xxx) can_task: Start reading CAN bus
   I (xxx) gps_task: Start reading GPS
   ```

## 五、台架测试（不上车，5 分钟）

1. **BLE**：手机装 [nRF Connect](https://www.nordicsemi.com/Products/Development-tools/nRF-Connect-for-Mobile)，扫描应见 **Jackies BRZ**。
2. **RaceChrono 连接**：RaceChrono → 设置 → 其他设备 → 添加其他设备 → `RaceChrono DIY` → `Bluetooth LE` → 选 `Jackies BRZ`。**GPS / CAN bus / Monitor 三个能力全勾**（固件已补齐全部特征值，勾了才不会缺数据）。
3. **自动识别自检**（不上车就能验）：只插主板不插 GPS → 串口 10 秒后出现一条 `gps: GPS module not detected ... running CAN-only`，固件照常跑；插上 GPS 复位 → 出现 `gps: GPS module detected (NMEA data received)`。
4. **GPS**：见下方 5.1（模块已到货）。
5. **CAN**（可选，需车在旁边）：把 4 根线按第二节接到 ASC 延长线，钥匙 ON，RaceChrono 添加遥测频道选 `RaceChrono DIY` 下的 PID，应看到实时数值。
6. 详细逐项验收与预期输出见 [方案书·台架测试](docs/brz-can-solution.html)。

### 5.1 GPS 模块连接与验证（已到货，10 分钟）

#### 电气对照表（唯一真理，固件已按此写死）

| LC76G 模块 | 主板 | 说明 |
|---|---|---|
| VCC | **3V3** | 模块支持 3.3~5V；主板 SH1.0 座只有 3V3，够用 |
| GND | **GND** | 共地 |
| TX | **GPIO2** | 模块发 → 主板收（固件 Serial1 RX=2） |
| RX | **GPIO1** | 主板发 → 模块收（固件 Serial1 TX=1） |
| PPS / RST / SDA / SCL | 不接 | 我们用不到 |

> 微雪 wiki 例程表（VCC→5V、TX→P16、RX→P17）是**通用开发板示例**的接法，别照抄——我们固件的引脚固定为 GPIO1/2。

#### 物理连接（实物形态已确认）

GPS 模块板边是 **SH1.0 8Pin 白色插座**（8 个信号：VCC/GND/TX/RX/PPS/RST/SDA/SCL），主板板边是 **SH1.0 4Pin 白色插座**（GND/3V3/GPIO2/GPIO1）。两块板各配一根线，插好各自的白色座后，**两根线的自由端都是母头（带孔）**，没法直接对插——需要 4 根**公对公杜邦线**当桥：

```
主板 SH1.0-4P ←4P线→ 母头(孔)          母头(孔) ←8P线→ GPS模块 SH1.0-8P
                      ↘ ══ 公对公桥 ══ ↙
                         （只用 4 根：VCC/GND/TX/RX，PPS/RST/SDA/SCL 空着）
```

**接线步骤**：

1. **主板侧**：4P 线的白色插头插主板 SH1.0 座（丝印 GND/3V3/GPIO2/GPIO1，有防反插键）。线色从 GND 那头数起 = **黑红橙黄** = GND/3V3/GPIO2/GPIO1。
2. **GPS 侧**：8P 线的白色插头插 GPS 模块 SH1.0 座（8Pin，有防反插键）。8 根线只用前 4 根（VCC/GND/TX/RX），后 4 根（PPS/RST/SDA/SCL）空着不管。
3. **桥接**：用 4 根公对公杜邦线，把两侧母头对接。**必须逐根对齐**（错位一格 = 全部接错，电源接反会烧模块）：

| 主板 4P 线（颜色） | ←公对公桥→ | GPS 8P 线（信号） |
|---|---|---|
| ⚫ 黑 | 桥 | **GND** |
| 🔴 红 | 桥 | **VCC** |
| 🟠 橙 | 桥 | **TX** |
| 🟡 黄 | 桥 | **RX** |

> ⚠️ **GPS 8P 线的颜色不一定按固定顺序**——以 8P 插头在 GPS 座上的物理位置对应模块引脚顺序（VCC/GND/TX/RX/PPS/RST/SDA/SCL）为准。线到手后拍张照片发我，我标给你哪根是哪根。
>
> ⚠️ **先对准再压**：公对公线两头都要插进母头孔里，确认每根针都插到底（没插到位 = 接触不良）。电源两根（红/黑）接反会烧模块，务必确认后再上电。

#### 验证

断电插好 → USB 上电 → 串口 115200 应出现 `gps: GPS module detected (NMEA data received)`（固件支持热插拔自动识别，开机后插上也会报）。若 10 秒后报 `not detected ... running CAN-only` → 断电重插，重点查 TX/RX 是否接反（接反不烧板，就是没数据）。

#### 锁星

室内锁不上卫星是物理规律，不是故障。拿到窗外/阳台/楼下空旷处，天线面朝天（**有字的一面朝下**，接收面在无字那面），**冷启动约 26–35 秒**出首次定位，之后热启动 1–2 秒（模块带 MS621FE 备份电池，星历掉电不丢）。锁上后 RaceChrono 的 GPS 通道立刻有速度/位置。

#### 车装：IPEX 有源天线（可选，装车时买）

LC76G 板载 **IPEX MHF I（1 代）座**（原理图标号 GPS1，R7=0Ω 已焊 = IPEX 路径出厂就通，**不用拆焊任何电阻**）。台架用自带贴片天线即可；装车时买根有源天线信号更好：

| 参数 | 要求 |
|---|---|
| 接口 | **IPEX MHF I（1 代）**= U.FL，金色 2mm 小圆口 |
| 工作频率 | 1575.42 MHz（GPS L1）+ 1561.098 MHz（北斗 B1） |
| LNA 增益 | 25~28 dB |
| 天线增益 | 3~5 dBi |
| 工作电压 | 2.7~5V（LC76G VCC_RF 通过 R5=10Ω 直供 3.3V） |
| 线缆 | 1.13mm 同轴线，3 米或 5 米按走线距离选 |
| 贴片尺寸 | 35×35mm 推荐（25×25mm 也行） |
| 工作温度 | -40°C ~ +85°C |
| 淘宝搜索词 | **`IPEX 1代 有源GPS天线 3米`** |

天线贴片贴后视镜底座玻璃内侧或前挡下沿，同轴线沿 A 柱/胶条藏线到主板位。**GPS 板子不挪窝**（跟主板并排放），只拉天线——UART 线超过 1 米会吃噪声干扰，别换长线。

> ⚠️ ESP32 主板上也有一个 IPEX 座，那个是 **WiFi/蓝牙天线**，跟 GPS 无关，别碰。主板 BLE 已用板载贴片天线跑通（RaceChrono 连接正常），不需要外接。

## 六、上车

1. ASC 延长线对插 ASC 接头（方向盘下方，OBD 左侧；四根线在第三节已接好端子侧）。
2. 板子+GPS 模块用魔术贴固定在手套箱后区域；车内走线布置统一见 [display/ 方案书 §6](display/brz-can-display-solution.html)。
3. 钥匙 ON → RaceChrono 自动重连 → 开始记录。

## 七、排错速查

| 症状 | 原因 | 处置 |
|---|---|---|
| 串口无输出 | USB CDC 没开 | Tools → USB CDC On Boot = Enabled，重烧 |
| 上传失败 / 连不上端口 | 串口被占用 | 关掉所有串口监视器再传；按住 RST 再点上传 |
| 烧录后 WiFi 蓝牙初始化失败 | 分区表不对 | Partition Scheme 选 16MB 方案重烧 |
| nRF Connect 搜不到设备 | 固件没跑起来 | 看串口日志；确认 `RaceChrono BLE ready` |
| RaceChrono 连上但 GPS 无效 | 室内无卫星 | 移到窗边/室外；冷启动最多 2 分钟 |
| GPS 一直无定位 | 天线朝下/被金属挡 | 天线面朝天空，勿贴金属件；室内锁不上是正常的，去室外 |
| 串口 10 秒报 GPS not detected | 模块没插好/插错座 | 断电重插 SH1.0 座（GPIO1/2 丝印那颗），按到底 |
| RaceChrono 连上 1 秒就断、反复循环 | 设备勾选的能力固件没有对应特征值 | 本版已补齐全三能力；排查法见踩坑 #1 |
| 串口看不到草图自己的日志（只剩库日志） | `LOG_LOCAL_LEVEL` 编号踩坑 | 见踩坑 #2，检查 tools/build.sh |
| RaceChrono 有 GPS 无 CAN | CAN 线接反/没插好 | H/L 对调试试；确认钥匙 ON |
| 整板无电 | 12V 端子极性 | V+=ACC 黄/红，V-=GND 棕/黑，万用表量过再接 |

## 八、车辆信息可读性清单（现在能读什么 / 读不到什么、为什么）

**怎么判断"能不能读"——三道闸门**：

1. **物理口**：这帧有没有在 ASC 口广播（固件全量透传，口上有帧就一定进 RaceChrono）；
2. **解码公式**：有没有人逆向出这帧字节的含义；
3. **架构**：固件是**纯监听**（LISTEN_ONLY），只收"广播"、不能主动"问"——OBD-II 请求-应答式数据拿不到。

下表整理自 gen2 权威逆向文档 [timurrrr/ft86 · can_db/ft86_gen2.md](https://github.com/timurrrr/RaceChronoDiyBleDevice/blob/master/can_db/ft86_gen2.md)（RaceChrono 公式字节 A..H 对应帧内 raw[0..7]，小端）。

### 8.1 ✅ 现在就能读（ASC 口有 + 公式已解）

| CAN ID | 频率 | 信号 | RaceChrono 公式 | ZD8.rcz | 说明 |
|---|---|---|---|---|---|
| 0x40 (64) | 100 Hz | 发动机转速 | `bitsToUIntLe(raw,16,14)` | ✅ | |
| 0x40 (64) | 100 Hz | 空挡开关 | `(D & 0x80)` | 手动加 | |
| 0x40 (64) | 100 Hz | 油门开度 % | `E/2.55` | ✅ (0x146 同款) | |
| 0x138 (312) | 50 Hz | 转向角度 ° | `bytesToIntLe(raw,2,2)*-0.1` | ✅ | |
| 0x138 (312) | 50 Hz | 横摆角速度 | `bytesToIntLe(raw,4,2)*-0.2725` | 手动加 | °/s |
| 0x139 (313) | 50 Hz | 车速 | `bitsToUIntLe(raw,16,13)*0.015694` | ✅ | |
| 0x139 (313) | 50 Hz | 制动压力 | `F*128` | ✅ | |
| 0x139 (313) | 50 Hz | 制动踏板位置 % | `min(F/0.7,100)` | 手动加 | |
| 0x139 (313) | 50 Hz | 刹车灯 | `(E & 0x4)` | 手动加 | |
| 0x13B (315) | 50 Hz | 横向 G | `bytesToIntLe(raw,6,1)*0.2` | ✅ | |
| 0x13B (315) | 50 Hz | 纵向 G | `bytesToIntLe(raw,7,1)*-0.1` | ✅ | |
| 0x143 (323) | 50 Hz | 车速（第 2 源） | `bitsToUIntLe(raw,24,14)*0.015694` | 手动加 | |
| 0x228 (552) | 33 Hz | 倒挡 | `(C & 0x01)` | 手动加 | |
| 0x241 (577) | 20 Hz | 挡位（1-6，0=空挡） | `bitsToUIntLe(raw,35,3)` | ✅ | 手动挡有效 |
| 0x241 (577) | 20 Hz | 离合踏板位置 % | `(F & 0x80)/1.28` | 手动加 | |
| **0x345 (837)** | 10 Hz | **机油温度 ℃** | `D-40` | ✅ | **CAN 原生就有，无需外接传感器** |
| **0x345 (837)** | 10 Hz | 水温 ℃ | `E-40` | ✅ | |
| 0x390 (912) | 10 Hz | 气温 ℃ | `E/2-40` | ✅ | |
| 0x393 (915) | 10 Hz | 油量 % | `100-(bitsToUIntLe(raw,32,10)/10.23)` | 手动加 | 数值有抖动 |
| 0x6E2 (1762) | 1 Hz | 四轮胎压 kPa | `lowPass(D>>1,126)*10/2`（FL=D, FR=E, RL=F, RR=G） | 手动加 | **中国版即此公式**；美规再 ×6.8948 |

> 另：设备自带的 LC76G GPS 与 CAN 无关，直接给 RaceChrono 提供经纬度 / GPS 车速 / 高度 / 航向 / 卫星数 / HDOP / VDOP——圈速主力是它。

### 8.2 🟡 车里有数据、帧也进了设备，但**还没人解码**（等公式，来了就能用）

这些帧已经在往 RaceChrono 流（原始字节都看得到），只是字节含义未逆向。车上的进气压力/空气流量、电瓶电压、灯光状态、雨感等，理论上都可能藏在这些帧里。社区一旦解出（[timurrrr/ft86](https://github.com/timurrrr/ft86) 的 can_db 持续更新中），照 8.1 的方式加个 PID 公式即可，**固件一行不用改**。频率按 gen2 文档 10 秒采样计数换算（约值）：

| CAN ID | 频率(约) | 备注 |
|---|---|---|
| 0x118 (280) / 0x13C (316) | 50 Hz | 发动机域高频帧，最有逆向价值 |
| 0x146 (326) | 50 Hz | 部分解码：ZD8 作者经验式用 `E/2.55` 当油门开度（官方文档未收录） |
| 0x2D2 (722) | 33 Hz | |
| 0x328 / 0x32B / 0x3A7 / 0x3AC (808/811/935/940) | 10 Hz | |
| 0x330 / 0x332 / 0x33A / 0x33B (816/818/826/827) | 8 Hz | |
| 0x345 相邻域：0x39A (922) | 5 Hz | |
| 0x3D9 (985) | 5 Hz | |
| 0x500 / 0x506 / 0x509 / 0x50B / 0x517 (1280-1303) | 2 Hz | 0x500 系疑似车身/电源状态 |
| 0x640 / 0x651 / 0x652 / 0x654 (1600-1620) | 0.8 Hz | 车机（OTA 后新增？） |
| 0x660 (1632) / 0x663 (1635) | 2 / 1 Hz | 车机 |
| 0x68C / 0x68D (1676/1677) | 0.8 Hz | |
| 0x6B1 (1713) / 0x6CF (1743) / 0x6DF (1759) | 0.8 Hz | |
| 0x6E1 (1761) | 1 Hz | 与胎压帧 0x6E2 相邻，疑似同组（胎温/ID？未证实） |

### 8.3 🔴 车里有传感器，但帧**不在 ASC 口**（只在 DCM 口）——换接线可解

| CAN ID | 频率(约) | 内容 |
|---|---|---|
| **0x13A (314)** | 50 Hz | **四轮独立轮速**（ABS 轮速传感器，车里实打实有）——唯一已解码的 ASC 缺失帧 |
| 0x513 (1299) / 0x515 (1301) | 2 Hz | 未解码 |
| 0x658 (1624) | 1 Hz | 未解码 |
| 0x6BB (1723) | 0.8 Hz | 未解码 |
| 0x6FB (1787) | 1 Hz | 未解码 |
| 0x6FC (1788) | 10 Hz | 未解码 |

解锁路线：这些帧在 **DCM 口**（车机/中控主机背后）广播，timurrrr 文档有 DCM 接线说明。固件零改动（依旧全量透传），要动的只有接线 + RaceChrono 配置。注意：本板只有一个 CAN 收发器，**同时**监听 ASC + DCM 需要第二块板；只换成 DCM 口也不完美（DCM 缺 0x143/0x2D2/0x33B/0x3A7/0x3D9/0x506/0x509/0x50B/0x517/0x6DF）。当前方案（ASC 口）的正确取舍：**轮速对 RaceChrono 是锦上添花，GPS 精度才是圈速大头**，不值得为此迁移。

### 8.4 🔴 ECU 有传感器、但要"主动问"（OBD 请求式）——纯监听架构拿不到

进气压力 MAP、空气流量 MAF、点火提前角、短期/长期燃油修正（STFT/LTFT）、Lambda/空燃比、燃油轨压、爆震计数、故障码 DTC 等：**传感器车里都有、数据在 ECU 里**，但只在收到 OBD-II 模式 01 请求时才应答，平时广播帧里没有公开解码值（部分可能藏在 8.2 的未解码帧中）。本固件 LISTEN_ONLY 从电气上就不可能发请求，这是刻意的安全设计（见第十节）。

解锁路线：

- **ELM327 方案（推荐，可与本项目并存）**：RaceChrono 原生支持蓝牙 / WiFi OBD 适配器，插 OBD 口即用；CAN 通道与 OBD 通道在 RaceChrono 里并轨显示，互不冲突。
- **逆向方案**：等/参与社区解 8.2 的帧——解出来就只是"加一条公式"的事。

### 8.5 ⚫ 原厂根本没装的传感器

- **机油压力**：26 BRZ 原厂只有压力开关（零件号 25240KA041，接近零压才亮警告灯），CAN 上永远不会有连续压力值 → 唯一值得后装的常见数据，外接传感器方案见第九节（固件模块已备好）。
- **变速箱油温**：手动挡无独立油温传感器；AT 车型的 0x48 帧组目前也只有挡位被解码。
- **刹车盘温度、轮胎内部温度**：原厂无传感器，CAN 上不存在，只能后装红外/贴片测温设备。

### 8.6 速查总表

| 想要 | 状态 | 解锁代价 |
|---|---|---|
| 转速 / 车速 / GPS 轨迹 / G 力 / 转向角 / 横摆 / 挡位 / 离合 / 水温 / **机油温度** / 油门 / 制动压力 / 胎压 / 油量 / 气温 | ✅ 现在就能读 | 导 ZD8.rcz + 手动加几条公式 |
| 未解码帧里的量（进气、电压、灯光…） | 🟡 已透传、等解码 | 社区出公式 → 加 PID，固件不动 |
| 四轮轮速 | 🔴 ASC 口没有 | 换/加 DCM 口接线 |
| MAP / 空燃比 / 点火角 / 燃油修正等 OBD 参数 | 🔴 要主动请求 | 加 ELM327 适配器（与本项目并存） |
| 机油压力 | ⚫ 车上没装 | 外接传感器（模块已备，第九节） |

### 8.7 RaceChrono 里怎么加"手动加"的通道

RaceChrono → 设置 → 其他设备 → `BRZ CAN Pulse`（RaceChrono DIY / Bluetooth LE）→ 编辑 PID → 新增：填 CAN ID（十六进制转十进制）、起止字节、单位，把上表公式里的表达式填进 Value 公式即可。公式语法与 [RaceChrono DIY BLE 文档](https://racechrono.nl/support/faq/107-racechrono-diy-bluetooth-le-devices) 一致。

## 九、可选：外接机油压力 / 温度传感器（现在装不装都行）

固件保留了上游 can-pulse 的机油传感器代码，移植为 `oil_sensor.h/.cpp`（来源 DinoLeung/can-pulse，GPL-3.0，标定参数原样保留）。**当前默认编译关闭**（`oil_sensor.h` 里 `ENABLE_OIL_SENSOR 0`）：裸板阶段 GPIO8/9 悬空——分压/上拉电阻在传感器接线上、不在板上，悬空引脚 ADC 读数随机，自动识别会误判「已接入」并注入垃圾 0x7E0 帧（RaceChrono 里出现莫名其妙的「未知通道 2.0」就是这个，2026-12-03 实测）。**装传感器时**把分压/上拉电阻接好，再将 `ENABLE_OIL_SENSOR` 改 `1` 重编译即可：运行时自动识别有没有接——没接不影响正常使用（不发 0x7E0），接上约 0.1 秒自动上线，拔掉 5 秒自动下线，装不装都不用改逻辑。

### 9.1 硬件（以后加装时买）

| 物件 | 说明 |
|---|---|
| 机油压力/温度一体传感器 | 原方案 Bosch PST-F1（0-10 bar + NTC）；国产替代：0-10bar 0.5-4.5V 输出压力传感器 + M14/M16 转接底座，注意选 NTC 阻值曲线接近的（或后面改标定系数） |
| 分压电阻 | 压力通道：5.6kΩ（上）+ 10kΩ（下）；温度通道：6.8kΩ 上拉至 3.3V |
| 3 通/三通底座 | 拧进原机油压力开关位（缸体上），开关继续保留接报警灯 |

### 9.2 接线（概念图，装的时候我帮你核对原理图引脚）

```
传感器压力信号 ── 220Ω ──┬── GPIO8 (ADC)
                        5.6kΩ
                         │
                        10kΩ
                         │
                        GND          （板上 ADC 见 0.32–2.88V）

传感器温度信号(NTC下端) ──┬── GPIO9 (ADC)
                        NTC│
                       6.8kΩ（上拉到 3.3V）
                         │
                       3.3V

传感器供电 5V（或按传感器规格），GND 共地
```

> ⚠️ GPIO33-37 被 OPI PSRAM 占用不可用；GPIO1/2 被 GPS 占用。默认用 **GPIO8/9**（ADC1），装之前对照板上排针丝印确认。

### 9.3 自动识别逻辑（装传感器、开 ENABLE_OIL_SENSOR 后生效，无需改代码）

固件会以 40Hz 采样、20Hz 把结果打包成 CAN 帧 **0x7E0（十进制 2016，标准帧）** 注入本地缓存，与车辆数据一起走 BLE。注意：这是**设备内部虚拟帧，不会发到车辆总线**（固件仍是只听模式）。

每一路（压力/温度）独立做迟滞判断，识别依据是物理特性：**没接的压力通道被下拉电阻拉到 0V，没接的温度通道被 6.8kΩ 上拉顶到 3.3V**——两种状态读回来的 ADC 值都超出有效量程，固件判为「未接入」：

| 事件 | 判定 | 串口日志（一次性） |
|---|---|---|
| 连续 5 次采样有效（约 125ms） | 该通道**已接入** | `oil: 压力通道已接入` / `温度通道已接入` |
| 连接中偶发 1~2 次无效 | 毛刺，**不断线** | 无 |
| 连续 200 次无效（5 秒） | 该通道**已断开** | `oil: 压力通道已断开` 等 |

- 两路都没接：**0x7E0 完全不上发**，RaceChrono 里这两个通道只是「没有数据」，不会出现假曲线。
- 只接了一路：另一路按哨兵值 3276.7 上报（见 9.4）。
- GPS 同理自动识别：上电 10 秒内没收到 LC76G 的任何 NMEA 字节 → 判定未接入，打一条 `gps: GPS module not detected (no NMEA for 10s) - running CAN-only` 后闭嘴，固件按「仅 CAN」模式跑；报警逻辑也不会再因「无 GPS 定位」误报（只有确认模块接上了才会触发 GPS 报警）。

### 9.4 RaceChrono 通道配置（开启固件后加两个 PID）

| 通道 | CAN ID | 公式 | 单位 |
|---|---|---|---|
| Oil pressure | 2016 (0x7E0) | `bytesToUIntLe(raw,0,16)*0.1` | psi（×0.0689476 可改 bar） |
| Oil temp (external) | 2016 (0x7E0) | `bytesToIntLe(raw,2,16)*0.1` | ℃ |

- 某一路接入后中途断线/信号越界时，该路上报 **3276.7**（哨兵值），RaceChrono 图上会一眼看出异常，而不是一条假的 0 值线；两路都没接则整帧 0x7E0 停发，通道显示「无数据」。
- 机油**温度**（CAN 原生，0x345 `D-40`）不需要装任何东西，现在就能用；这个外接温度通道仅供想要更高采样率/精度时选用。

## 十、与上游 can-pulse 的差异

上游为 Autosport Labs ESP32-CAN-X2 + SkyTraq GPS 硬件。本移植版差异（详见方案书）：

| # | 项 | 上游 / 旧方案 | 本版 |
|---|---|---|---|
| 1 | CAN 引脚 | TWAI TX=GPIO15 RX=GPIO16（正确） | 同左，直接沿用 |
| 2 | GPS 接口 | UART 9600→115200 两段切换（SkyTraq 二进制协议） | LC76G 原生 115200 NMEA，`$PAIR050,100` 10Hz + `$PAIR066` 全星座 |
| 3 | GPS 更新率 | 50 Hz（SkyTraq） | 10 Hz（LC76G 上限，RaceChrono 足够） |
| 4 | VDOP 解析句型 | GPGSA | **GNGSA**（全星座输出用 GN 前缀） |
| 5 | CAN 工作模式 | LISTEN_ONLY（旧方案误改 NORMAL） | **保持 LISTEN_ONLY**，绝对不干扰总线 |
| 6 | GPS 硬件连接 | ASL 扩展板跳线 | 主板 SH1.0-4P + GPS 模块 SH1.0-8P，4 根公对公杜邦线桥接（VCC/GND/TX/RX），IPEX 有源天线可选 |
| 7 | 工具链 | PlatformIO | **Arduino IDE**（本机已装） |
| 8 | 删除 | MCP2515 CAN2 转发、机油压力/温度传感器任务 | 本板无 CAN2，未移植转发；**机油传感器保留为可选模块** `oil_sensor.*`（默认开启 + **自动识别是否接入**，见第九节；GPS 同样自动识别） |
| 9 | BLE 库 | esp32 core 内置 BLE | **NimBLE-Arduino 2.x**（更小、社区活跃。注：当时换库试图修秒断，后证实真凶是 Monitor 校验缺失、与库无关，见踩坑 #1——但换库无坏处，保留了） |
| 10 | Monitor 特征值 | 仅有 0x0001~0x0004 | **补齐 0x0005/0x0006**：RaceChrono 建设备勾选 Monitor 能力时校验特征值，缺失即连接 1 秒静默断开（2026-12-03 实测确诊）；当前为占位实现（空配置），**后期计划**：订阅 App 算出的圈速/delta 接车内小屏显示 |
| 11 | 调试可读性 | 特征值无名称 | 全部 6 个特征值挂 **0x2901 用户描述符**（蓝牙标准唯一的特征值命名机制；nRF Connect 里展开特征值、读 0x2901 描述符可见。注：列表标题仍显示 Unknown——标题名来自 App 内置联盟 UUID 库，固件改不了，见踩坑 #7） |

## 十一、和 AI 协作的分工

**AI（我）负责**：改代码、写文档、逐条解答；你的 Mac 连着板子时，我可以直接帮你编译、烧录、读串口日志。

**你负责**：买硬件、插线、按教程点按钮、手机端操作，然后把**现象 + 截图/串口日志**发回来。

**协作回路**：每个阶段结束，把串口输出（或手机截图）发我 → 我判断下一步。任何一步卡住，直接把串口报错原文贴给我，不要自己猜。

建议节奏：
1. 先只买主板 → 台架点亮 + 烧录成功（阶段 1）
2. 加 GPS 模块 → RaceChrono 看到 GPS（阶段 2）
3. 接 ASC 线上车 → CAN 数据出现（阶段 3）

## 十二、踩坑实录（调试了三天换来的，转载请注明出处）

### #1 RaceChrono「连上 1 秒就断」悬案 ⭐ 最典型

- **现象**：RaceChrono（安卓）连接成功 → 1.6 秒后断开（`reason=0x213 REMOTE USER TERMINATED`），无限重连；期间**零 GATT 交互**（无 read/subscribe/write）。
- **弯路**（都无效，勿重复）：换 BLE 库（内置 → NimBLE-Arduino 2.6，两套独立栈同症状）、清手机蓝牙缓存、重启手机、逐行比对参考实现 GATT 表（完全一致）。
- **确诊**：用 nRF Connect 连同一个固件——一切正常（读、订阅、写、长连接全绿）→ 嫌疑收敛到 **App 侧**。RaceChrono 设备设置里去掉 Monitor 勾选后立刻握手成功 → **根因：RaceChrono 建设备时勾选的能力（GPS/CAN bus/Monitor）会逐项校验固件 GATT 特征值，缺任何一个 → 整个连接放弃**。当时固件只有 0x0001~0x0004，缺 Monitor 的 0x0005/0x0006。
- **修复**：补齐 0x0005/0x0006（占位实现）+ 0x2901 描述符（commit 6a598ea）。三能力全勾连接稳定，0 断开。
- **教训**：① DIY 协议的「能力勾选」= 特征值存在性校验，与硬件有没有装无关——**服务/特征值要无条件注册**，数据来不来是运行时的事（无数据=显示无信号，不报错不断线）；② 换库救不了协议层问题——两套栈同症状就是「问题不在栈」的证据；③ nRF Connect 全绿 + App 全红 = 先查 App 配置，别再钻固件。

### #2 LOG_LOCAL_LEVEL 编号陷阱（日志"消失"假象）

- **现象**：加了 `-DLOG_LOCAL_LEVEL=0` 想看 DEBUG 日志（以为 0=DEBUG），结果草图里**所有** ESP_LOGx 全部消失，NimBLE 库日志还在——假象「我们的回调没被触发」。
- **根因**：IDF 的级别编号是 **0=NONE / 1=ERROR / 2=WARN / 3=INFO / 4=DEBUG / 5=VERBOSE**，0 把所有日志编译没了；NimBLE 库文件用自己的级别宏所以幸存，制造了「只有库在说话」的迷惑现场。
- **解法**：`tools/build.sh` 里 LOGFLAG 已修正为 `-DLOG_LOCAL_LEVEL=5 -DCONFIG_BT_NIMBLE_CPP_LOG_LEVEL=4`（IDF 全开 + NimBLE DEBUG），注释里写明了编号陷阱。
- **验证手段**：`strings *.elf | grep 关键日志串`——查「日志到底编进固件没有」一查一个准。

### #3 arduino-cli --build-property 改了不重编

- `--build-property` 改动**不会**使编译缓存失效，改完重编可能还是旧旗标。`tools/build.sh` 用 `.build_stamp` 文件记录上次的 LOGFLAG，变化时自动 `rm -rf ~/Library/Caches/arduino/sketches/*` 全量重编。手工跑 arduino-cli 的人注意这个坑。

### #4 串口抓取脚本把芯片踢进 DOWNLOAD 模式

- `serial_watch.py` 这类串口脚本 open 端口时会**舞动 DTR/RTS**，正好是 ESP32 进 boot 的组合键——板子卡在 `rst:0x15 boot:0x0 waiting for download`，烧录也失败。
- **纪律**：烧录前 `pkill -f serial_watch.py`；只开一个抓取实例（多开会互相抢端口）；救砖用 `esptool read_mac` 或按住 BOOT 再插 USB。

### #5 裸板机油传感器「未知通道 2.0」

- **现象**：RaceChrono 里冒出莫名其妙的「未知通道 2.0」。**根因**：裸板 GPIO8/9 悬空（分压/上拉电阻在传感器接线上、板上没有），浮空引脚 ADC 读数随机，自动识别误判「已接入」，垃圾值 ÷10 ≈ 2.0 被「放行全部 PID」推给 App。**解法**：`ENABLE_OIL_SENSOR=0`（现默认），装传感器接好电阻后再开（见第九节）。

### #6 NimBLEUUID 构造歧义

- `NimBLEUUID(0x2901)` 编译报歧义（字面量 int 可匹配多个构造函数），必须写 `NimBLEUUID((uint16_t)0x2901)`。16 位 UUID 全部照此办理。

### #7 蓝牙「改名」的三层真相

1. **广播名**（扫描列表里的 `Jackies BRZ`）：固件 `setName()`，随便改 ✅
2. **服务/特征值的标题名**（Generic Access / Unknown Service / Unknown characteristic）：来自 **App 内置的蓝牙联盟 UUID 数据库**，自定义 UUID 一律 Unknown，固件端无解 ❌
3. **0x2901 用户描述符**：蓝牙标准里唯一的特征值命名机制，nRF 里展开特征值、读 0x2901 描述符可见我们写的中文名 ✅（已全部挂上）

### #8 微雪 wiki 页面会清空/改版

ESP32-S3-RS485-CAN 的 wiki 页后来被清成空壳（只剩骨架），英文站同样。**关键引脚表已存档进本 README**（CAN=GPIO15/16、SH1.0 座=GPIO1/2、ASC 线序），别依赖在线 wiki 活着。

### #9 GPS 认知速记

- 室内锁不上卫星是**物理规律**不是故障；测试定位去室外/窗边，天线**有字面朝下**（接收面无字）。
- LC76G：冷启动 26–35s，热启动 1–2s；板载 MS621FE 备份电池，星历掉电不丢；默认 115200bps、上限 10Hz（固件已设 `$PAIR050,100`）。
- 掉电不保存配置：`$PAIR066/$PAIR050` 是每次开机由固件重发的，模块换波特率/星座不用手工配。

### #10 热插拔分级

USB 天生热插拔（引脚等长设计+ESD 保护）随便插；**SH1.0/杜邦等裸插头断电插**——插入瞬间引脚不同时接触，VCC 先到 GND 悬空时电流从信号线倒灌，有 latch-up 烧片风险（概率低但真实）；**车上 12V 接线必须断电**（点火关闭），车规瞬态浪涌比 3.3V 板间恶劣一个数量级。

## 许可

固件继承上游 [can-pulse](https://github.com/DinoLeung/can-pulse) 的 GPL-3.0 许可。
