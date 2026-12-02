# BRZ CAN Pulse — Waveshare ESP32-S3 移植版

通过 BLE（低功耗蓝牙）把 2022+ Toyota GR86 / Subaru BRZ（ZN8/ZD8）车身 CAN 总线数据和 10 Hz GPS 数据实时推送给 [RaceChrono](https://racechrono.com)，用于圈速/数据分析。

- 本项目是 [can-pulse](https://github.com/DinoLeung/can-pulse)（GPL-3.0）向 **微雪 Waveshare ESP32-S3-RS485-CAN + LC76G GPS 模块** 的移植版。
- 完整方案书（硬件/软件全流程 + 改动对照）：[docs/brz-can-pulse-solution.html](docs/brz-can-pulse-solution.html)
- RaceChrono PID 配置文件（ZD8 导出，原作提供）：[docs/ZD8.rcz](docs/ZD8.rcz)

---

## 一、硬件清单

| 物品 | 数量 | 说明 | 参考价 |
|---|---|---|---|
| [微雪 ESP32-S3-RS485-CAN 开发板](https://www.waveshare.net/wiki/ESP32-S3-RS485-CAN)（WiFi/BLE 版） | 1 | 主控，板载隔离 CAN 收发器 + USB-C | ¥119 |
| [微雪 LC76G GPS 模块](https://www.waveshare.net/wiki/LC76G_GPS_Module) | 1 | SH1.0-4P 直插主板，无需接线 | ¥86 |
| ASC 延长线（GR86/BRZ 16P JST 对插线） | 1 | 你已备好（带香蕉插头那条即可） | — |
| USB-C 数据线 | 1 | 烧录/台架供电 | — |
| 杜邦线或散线 4 根 | 4 | 延长线香蕉头 → 板上螺丝端子 | — |

> GPS 模块直接插到主板 SH1.0 母座上（板对板直插，TX/RX 已配对，插反插不进）。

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
4. **Library Manager** 搜索 `TinyGPSPlus`，安装 **TinyGPSPlus by Mikal Hart**。
5. 用 Arduino IDE 打开 `brz-can-pulse/brz-can-pulse.ino`（本仓库根目录下的 `brz-can-pulse` 文件夹就是 Arduino 草图）。

### 板子参数（Tools 菜单，逐项照抄）

| 选项 | 值 |
|---|---|
| Board | **ESP32S3 Dev Module** |
| USB CDC On Boot | **Enabled** |
| CPU Frequency | 240MHz |
| Flash Mode | **QIO 80MHz** |
| Flash Size | **16MB (128Mb)** |
| Partition Scheme | 16M Flash (3MB APP/9.9MB FATFS) |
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

1. **BLE**：手机装 [nRF Connect](https://www.nordicsemi.com/Products/Development-tools/nRF-Connect-for-Mobile)，扫描应见 **BRZ CAN Pulse**。
2. **RaceChrono 连接**：RaceChrono → 设置 → 其他设备 → 添加其他设备 → `RaceChrono DIY` → `Bluetooth LE` → 选 `BRZ CAN Pulse`。
3. **GPS**：GPS 模块放窗边，连接后在 RaceChrono 里看 GPS 状态从"无信号"→"定位"（冷启动约 30 秒–2 分钟，室内无定位是正常的）。
4. **CAN**（可选，需车在旁边）：把 4 根线按第二节接到 ASC 延长线，钥匙 ON，RaceChrono 添加遥测频道选 `RaceChrono DIY` 下的 PID，应看到实时数值。
5. 详细逐项验收与预期输出见 [方案书·台架测试](docs/brz-can-pulse-solution.html)。

## 六、上车

1. ASC 延长线对插 ASC 接头（方向盘下方，OBD 左侧；四根线在第三节已接好端子侧）。
2. 12V 走 A 柱/门缝隐藏到副驾手套箱区域，板子+GPS 模块用魔术贴固定。
3. 钥匙 ON → RaceChrono 自动重连 → 开始记录。

## 七、排错速查

| 症状 | 原因 | 处置 |
|---|---|---|
| 串口无输出 | USB CDC 没开 | Tools → USB CDC On Boot = Enabled，重烧 |
| 上传失败 / 连不上端口 | 串口被占用 | 关掉所有串口监视器再传；按住 RST 再点上传 |
| 烧录后 WiFi 蓝牙初始化失败 | 分区表不对 | Partition Scheme 选 16MB 方案重烧 |
| nRF Connect 搜不到设备 | 固件没跑起来 | 看串口日志；确认 `RaceChrono BLE ready` |
| RaceChrono 连上但 GPS 无效 | 室内无卫星 | 移到窗边/室外；冷启动最多 2 分钟 |
| GPS 一直无定位 | 天线朝下/被金属挡 | 天线面朝天空，勿贴金属件 |
| RaceChrono 有 GPS 无 CAN | CAN 线接反/没插好 | H/L 对调试试；确认钥匙 ON |
| 整板无电 | 12V 端子极性 | V+=ACC 黄/红，V-=GND 棕/黑，万用表量过再接 |

## 八、全车 CAN 数据清单（这台 26 BRZ 能读到什么）

固件是**全量透传**：ASC 口上出现的每一帧都会进 BLE。能读出什么信号，取决于总线 + RaceChrono 里的 PID 配置。下表整理自 gen2 权威逆向文档 [timurrrr/ft86 · can_db/ft86_gen2.md](https://github.com/timurrrr/RaceChronoDiyBleDevice/blob/master/can_db/ft86_gen2.md)（RaceChrono 公式字节 A..H 对应帧内 raw[0..7]，小端）。

### 8.1 已解码、可直接用的信号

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

> ⚠️ **ASC 口限制**：轮速帧 **0x13A**（四轮独立轮速）只在 DCM 口（车机背后）有，ASC 口没有。车速用 0x139 完全够（RaceChrono 主要吃 GPS+轮速做平滑，GPS 精度才是大头）。若以后想要轮速，得改接 DCM 口线束（参见 timurrrr 文档的接线节）。

### 8.2 RaceChrono 里怎么加“手动加”的通道

RaceChrono → 设置 → 其他设备 → `BRZ CAN Pulse`（RaceChrono DIY / Bluetooth LE）→ 编辑 PID → 新增：填 CAN ID（十六进制转十进制）、起止字节、单位，把上表公式里的表达式填进 Value 公式即可。公式语法与 [RaceChrono DIY BLE 文档](https://racechrono.nl/support/faq/107-racechrono-diy-bluetooth-le-devices) 一致。

### 8.3 机油压力 —— CAN 上没有

26 BRZ 原厂**只有机油压力开关**（零件号 25240KA041，接近零压才亮警告灯），总线上不存在连续压力值；机油**温度**有（见上表 0x345）。要压力曲线只能外接传感器——固件已备好可选模块，见下节。

## 九、可选：外接机油压力 / 温度传感器（现在装不装都行）

固件保留了上游 can-pulse 的机油传感器代码，移植为 `brz-can-pulse/oil_sensor.h/.cpp`（来源 DinoLeung/can-pulse，GPL-3.0，标定参数原样保留）。**默认编译关闭**，不装传感器对现有功能零影响。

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

### 9.3 开启固件

`brz-can-pulse/oil_sensor.h` 里改一行后重新编译烧录：

```cpp
#define ENABLE_OIL_SENSOR 1
```

固件会以 40Hz 采样、20Hz 把结果打包成 CAN 帧 **0x7E0（十进制 2016，标准帧）** 注入本地缓存，与车辆数据一起走 BLE。注意：这是**设备内部虚拟帧，不会发到车辆总线**（固件仍是只听模式）。

### 9.4 RaceChrono 通道配置（开启固件后加两个 PID）

| 通道 | CAN ID | 公式 | 单位 |
|---|---|---|---|
| Oil pressure | 2016 (0x7E0) | `bytesToUIntLe(raw,0,16)*0.1` | psi（×0.0689476 可改 bar） |
| Oil temp (external) | 2016 (0x7E0) | `bytesToIntLe(raw,2,16)*0.1` | ℃ |

- 未接传感器/断线时固件上报 **3276.7**（哨兵值），RaceChrono 图上会一眼看出异常，而不是一条假的 0 值线。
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
| 6 | GPS 硬件连接 | ASL 扩展板跳线 | SH1.0 板对板直插，零焊接 |
| 7 | 工具链 | PlatformIO | **Arduino IDE**（本机已装） |
| 8 | 删除 | MCP2515 CAN2 转发、机油压力/温度传感器任务 | 本板无 CAN2，未移植转发；**机油传感器改为可选模块** `oil_sensor.*`（默认关闭，见第九节） |

## 十一、和 AI 协作的分工

**AI（我）负责**：改代码、写文档、逐条解答；你的 Mac 连着板子时，我可以直接帮你编译、烧录、读串口日志。

**你负责**：买硬件、插线、按教程点按钮、手机端操作，然后把**现象 + 截图/串口日志**发回来。

**协作回路**：每个阶段结束，把串口输出（或手机截图）发我 → 我判断下一步。任何一步卡住，直接把串口报错原文贴给我，不要自己猜。

建议节奏：
1. 先只买主板 → 台架点亮 + 烧录成功（阶段 1）
2. 加 GPS 模块 → RaceChrono 看到 GPS（阶段 2）
3. 接 ASC 线上车 → CAN 数据出现（阶段 3）

## 许可

固件继承上游 [can-pulse](https://github.com/DinoLeung/can-pulse) 的 GPL-3.0 许可。
