# display_head — 报警屏固件（微雪 ESP32-S3-Touch-LCD-1.46B）

主板 brz-can 通过 UART 单向推送遥测/报警/心跳（协议见 [`../../../telemetry_proto.h`](../../../telemetry_proto.h)），
本草图在 1.46B 圆屏上画出仪表并弹出报警横幅。**自研代码只有 5 个文件**（本目录除官方驱动外全部）。

## 一次性准备

### 1. Arduino 环境板包与库

| 项 | 版本 | 说明 |
|---|---|---|
| esp32 板包 | **3.0.x**（wiki 要求 3.0.2–3.1.1 区间） | 板型 `ESP32S3 Dev Module`，Flash 16MB，PSRAM `OPI PSRAM` |
| lvgl | **8.3.10**（勿用 9.x） | wiki 提供离线包；国内加速装板包直接用仓库内脚本 `tools/esp32-3.3.12-offline.sh`（CN 镜像，Apple Silicon 实测可用） |

### 2. 拷贝官方驱动文件（12 个，不入仓库）

从官方 demo 包 `ESP32-S3-Touch-LCD-1.46-Demo.zip`（wiki 下载页）
的 `Arduino/examples/LVGL_Arduino/` 里，把以下文件拷到**本目录**：

```
Display_SPD2010.h  Display_SPD2010.cpp    # 圆屏 + 背光
Touch_SPD2010.h    Touch_SPD2010.cpp      # 触摸
TCA9554PWR.h       TCA9554PWR.cpp         # IO 扩展（屏复位）
I2C_Driver.h       I2C_Driver.cpp         # I2C 总线
LVGL_Driver.h      LVGL_Driver.cpp        # LVGL 移植层
esp_lcd_spd2010.h  esp_lcd_spd2010.c      # SPD2010 底层 QSPI 驱动
```

> 不要拷贝的：`LVGL_Example*`、`LVGL_Music*`、`Audio_PCM5101*`、`SD_Card*`、
> `RTC_*`、`Gyro_*`、`MIC_*`、`BAT_*`、`PWR_Key*`、`Wireless*`——本固件用不到。
>
> 版权说明：这 12 个文件是微雪的驱动代码，**刻意不提交进本仓库**（本仓 GPL），
> 每台开发机从官方 demo 包自行拷贝，版本以官方 wiki 当前发布为准。

### 3. 开大字号（可选但强烈建议）

`libraries/lvgl/src/lv_conf.h` 里把 `LV_FONT_MONTSERRAT_20 / 24 / 36 / 48`
的 `0` 改 `1`（约 367–384 行）。不改也能编译——代码里做了软回退，
只是全程 14 号小字，赛道上读不清。

## 编译与烧录

Arduino IDE 直接打开 `display_head.ino`（目录里有官方驱动 + 本 README 之外共 5 个自研文件）。
串口监视器 115200 可看 `link_rx` 日志。

## 验证清单（硬件到手后 10 分钟走完）

1. 上电 → 圆屏显示 `LINK --`、全部 `--`（主板还没接）；
2. 接上主板 4 芯线（主板 TX **GPIO17**（候选，装前先量一下 17 没被板上 RS485 占用）→ 屏 RX **GPIO6**、5V、GND）→ `LINK OK`、仪表出数；
3. 拔掉信号线等 3 秒 → `LINK LOST` 红横幅 + 数值变 `--`；重新插回 → 恢复；
4. 短接主板水温模拟（或等夏天）验证 WARN 橙条 / CRIT 红条（也可先用 host 测试过的
   `alarm_engine` 阈值对照表人工造帧）。

## 文件职责

| 文件 | 职责 |
|---|---|
| `display_head.ino` | 初始化（官方顺序 I2C→IO→背光→屏→LVGL）+ 主循环 |
| `gauge_ui.h/.cpp` | LVGL 仪表布局与刷新（只在 loopTask 线程碰 LVGL） |
| `link_rx.h/.cpp` | UART 收帧 + 断链看门狗 + 带锁快照 |
| `../../../telemetry_proto.h` | 帧协议（两端共享，相对路径直引；若把草图移出仓库，把它拷到草图目录并改 include） |
| `../../../alarm_config.h` | 波特率/超时/阈值宏（同上） |
