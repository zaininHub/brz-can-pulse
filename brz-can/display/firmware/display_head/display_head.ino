/* display_head.ino — 报警屏（微雪 ESP32-S3-Touch-LCD-1.46B）主程序。
 *
 * 角色：brz-can 报警头的「显示端」。主板（../.. 的 brz-can 固件）负责
 * CAN/GPS 解码和报警判定，通过 UART 把遥测/报警事件/心跳单向推过来；
 * 本程序只做三件事：点亮屏幕、跑仪表 UI、收帧刷新。
 *
 * 编译前置（一次性，详见同目录 README.md）：
 *   1) 从官方 demo 包拷贝 12 个驱动文件进本目录（微雪版权文件，不入仓库）；
 *   2) Arduino 板包 esp32 3.0.x + lvgl 8.3.10；
 *   3) 板型 ESP32S3 Dev Module / Flash 16MB / OPI PSRAM。
 *
 * 接线（与主板 brz-can 的 4 芯线，详见 display 方案书 §6）：
 *   主板 TX17 → 屏 RX(GPIO6)，主板 5V/GND → 屏供电，共地。
 */
#include <Arduino.h>
#include "I2C_Driver.h"     // 官方驱动：I2C 总线（触摸/IO 扩展/RTC 都挂在上面）
#include "TCA9554PWR.h"     // 官方驱动：IO 扩展芯片（屏复位脚由它控制）
#include "Display_SPD2010.h" // 官方驱动：SPD2010 圆屏 + 背光
#include "LVGL_Driver.h"    // 官方驱动：LVGL 移植层（显存刷新 + 触摸）

#include "gauge_ui.h"       // 自研：仪表界面
#include "link_rx.h"        // 自研：UART 收帧 + 断链看门狗

void setup() {
	Serial.begin(115200);

	// 官方 demo 的初始化顺序，勿乱：I2C → IO 扩展 → 背光 → 屏 → LVGL
	I2C_Init();
	TCA9554PWR_Init(0x00);
	Backlight_Init();
	Set_Backlight(80); // 0~100：白天赛道 80 够亮；夜赛可调低防眩目
	LCD_Init();
	Lvgl_Init();

	gaugeUiInit();       // 构建 UI（必须在 Lvgl_Init 之后）

	startLinkRxTasks(0); // UART 接收任务钉核 0；LVGL 主循环跑在 loopTask（核 1）
}

void loop() {
	Lvgl_Loop();      // 官方驱动：LVGL 任务调度 + 触摸读取
	gaugeUiRefresh(); // 取最新快照刷 UI（内部有变更检测，数据没变零重绘）
	vTaskDelay(pdMS_TO_TICKS(5));
}
