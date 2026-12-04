/*
 * brz-can.ino — 程序入口（整个固件从这里开始运行）
 *
 * Arduino 固件固定有两个入口函数：
 *   setup() — 上电后执行【一次】，负责初始化硬件、启动各个后台"任务"（task，
 *             可以理解为同时运行的小程序；ESP32 上由 FreeRTOS 操作系统调度）。
 *   loop()  — setup() 结束后，loop() 被反复调用。本项目所有实际工作都交给
 *             后台任务做了，所以 loop() 空着即可。
 *
 * 整个系统的数据流（谁把数据交给谁）：
 *   车辆 CAN 总线 → can_bus（收帧）→ can_tasks（后台收）→ can_frame_cache（缓存）─┐
 *   GPS 模块 → gps（串口读写）→ gps_tasks（后台解析）→ gps_cache（缓存）        ├─→ rc_ble_tasks（定时取数打包）→ rc_ble（蓝牙发出）→ 手机 RaceChrono
 *   （可选）外接机油传感器 → oil_sensor（自动识别是否接入，没接则不上发）──┘
 *
 * 各文件分工一句话版：
 *   can_bus / gps / rc_ble   — 三个硬件接口的初始化
 *   can_tasks / gps_tasks    — 后台任务：持续采集 CAN 报文和 GPS 数据
 *   can_frame_cache / gps_cache — 中转仓库：采集线程写入、发送线程读取
 *   rc_ble_helper            — 把数据打包成 RaceChrono App 认识的二进制格式
 *   rc_ble_tasks             — 后台任务：定时取缓存、打包、经蓝牙推给手机
 *   oil_sensor               — 可选模块：外接机油压力/温度传感器（编译开启后运行时
 *                              自动识别是否接入，没接不影响其余功能）
 */
#include <Arduino.h>
#include "can_bus.h"      // CAN 总线初始化：接入车辆总线，只听不说（详见 can_bus.h）
#include "gps.h"          // GPS 模块初始化：配置 LC76G 五星座、10Hz 定位输出
#include "rc_ble.h"       // 蓝牙初始化：对外广播，等待手机 RaceChrono App 来连接
#include "oil_sensor.h" // 可选外接机油压力/温度传感器：编译开启后运行时自动识别是否接入
#include "can_tasks.h"    // 后台任务：持续接收 CAN 报文，存入 can_frame_cache
#include "gps_tasks.h"    // 后台任务：持续读取 GPS，解析后存入 gps_cache
#include "rc_ble_tasks.h" // 后台任务：定时取两个缓存的数据，打包经蓝牙发给手机
#include "alarm.h"        // 后台任务：报警判定（水温/油温/CAN超时/GPS），触发蜂鸣
#include "telemetry_link.h" // 后台任务：把遥测/报警/心跳经 UART 推给报警屏（display 子项目）

// 上电后只执行一次：先初始化三个硬件接口，再把各个后台任务跑起来。
// 注意顺序——必须先有"仓库"（初始化），后启动"搬运工"（任务）。
// ---- 日志路由（重要）----
// 固件里的 ESP_LOGx 在 arduino-esp32 里默认被 ets_printf 打到物理 UART0 引脚
// （板上没有接任何东西，日志会"消失"）。这里把 IDF 日志系统重定向到 USB CDC，
// 这样串口监视器（USB 线）就能看到所有日志。编译时需配合 -DUSE_ESP_IDF_LOG
// （tools/build.sh 已带上），让 ESP_LOGx 走 IDF 原生日志（可用 esp_log_set_vprintf
// 重定向，且不受 CORE_DEBUG_LEVEL 影响）。
#if ARDUINO_USB_CDC_ON_BOOT
#include <esp_log.h>
#include <stdarg.h>
static int cdc_log_vprintf(const char* fmt, va_list ap) {
	char buf[256];
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	if (n > 0) Serial.write((const uint8_t*)buf, n > (int)sizeof(buf) ? (int)sizeof(buf) : n);
	return n;
}
#endif

void setup() {
#if ARDUINO_USB_CDC_ON_BOOT
	Serial.begin(115200);            // USB CDC：串口监视器看日志（115200）
	esp_log_set_vprintf(cdc_log_vprintf);  // 日志 → USB CDC（上面函数）
	esp_log_level_set("*", ESP_LOG_DEBUG);  // 诊断期：放行 NimBLE host 的 DEBUG 日志（看 App 的 ATT 交互）；定位后改回 ESP_LOG_INFO
#endif
	initCanBus();         // 1. 启动 CAN 控制器（只收不发，绝不会干扰车辆总线，安全）
	initGps();            // 2. 配置 GPS 模块（五星座同收、每秒 10 次；模块没接则自动按仅 CAN 模式运行）
	initRaceChronoBle();  // 3. 启动蓝牙广播，设备名 "Jackies BRZ"（rc_ble.h 的 kDeviceName），等手机来连

	startCanTasks(0);     // 4. 启动 CAN 收帧任务，跑在 CPU 核心 0（参数是核心编号）
	startGpsTasks(1);     // 5. 启动 GPS 解析任务，跑在 CPU 核心 1（双核各干各的，互不抢）
#if ENABLE_OIL_SENSOR   // 6. （可选）机油传感器任务——编译开关为 0 时完全不存在；
	startOilSensorTasks(); //   为 1 时自动识别传感器是否接入，没接就不注入数据（见 oil_sensor.h）
#endif
	startRaceChronoTasks(); // 7. 启动蓝牙发送任务：定时打包缓存数据推给手机
	startAlarmTasks(1);         // 8. 报警判定 + 蜂鸣（含 MAX98357 报警音任务，见 alarm_config.h）
	startTelemetryLinkTasks(1); // 9. UART 遥测链路 → 报警屏（TX=GPIO17，见 brz-can/display/）
}

// 空转：所有工作都在后台任务里，这里无事可做（保留空函数是 Arduino 固件惯例）。
void loop() {
// 心跳日志：每秒一条，直接走 Serial（USB CDC）。
// 作用①调试期证明固件活着；作用②区分"串口通道问题"和"日志路由问题"——
// 心跳出得来而 ESP_LOG 出不来，就说明 esp_log 重定向没生效（反之亦然）。
// 车上长期用可以删掉或把间隔调大。
#if ARDUINO_USB_CDC_ON_BOOT
	static uint32_t s_lastBeatMs = 0;
	uint32_t now = millis();
	if (now - s_lastBeatMs >= 1000) {
		s_lastBeatMs = now;
		Serial.printf("[alive] uptime=%lus\n", (unsigned long)(now / 1000));
		ESP_LOGI("alive", "esplog uptime=%lus", (unsigned long)(now / 1000)); // 对照组：验证 esp_log 重定向链
	}
#endif
}
