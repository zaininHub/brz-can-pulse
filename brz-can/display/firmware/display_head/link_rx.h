/* link_rx.h — 屏板侧 UART 链路接收（主板 → 报警屏，单向）。
 *
 * 数据流：硬件串口 → linkRxTask（解析字节流 + 断链看门狗）→ 带锁快照
 *         → loop() 里的 gaugeUiRefresh() 取走刷 UI。
 *
 * 为什么不直接在任务里刷 LVGL：LVGL 不是线程安全的（官方 demo 的用法是
 * 只在 loop()/loopTask 里跑 Lvgl_Loop）。所以本模块只维护一份互斥锁保护的
 * 快照结构，UI 侧轮询取走——两个世界互不越界。
 */
#pragma once
#include <stdint.h>

#include "../../../telemetry_proto.h" // 两端共享的帧协议（唯一权威副本，勿另改）
#include "../../../alarm_config.h"    // 波特率/超时/阈值宏与主板共用一份（纯宏定义）

// 屏板 UART 引脚（微雪 1.46 官方引脚表：GPIO6/7 空闲可用；官方 demo 的
// SD_MMC 用 14/16/17，I2S 用 47/48/38，互不冲突）
#define DISPLAY_UART_RX_PIN 6
#define DISPLAY_UART_TX_PIN 7 // v1 单向链路（主板只发不收），TX 预留

// 一份「当前状态」快照：UI 侧拿走的是拷贝，改它不影响接收任务。
struct LinkSnapshot {
	telemetry_proto::TelemetryPayload tel;  // 最新遥测（仪表数值）
	bool     linkUp = false;                // true = SCREEN_LINK_TIMEOUT_MS 内收到过主板任何帧
	bool     alarmActive = false;           // true = 最近一次报警事件不是 NORMAL（显示横幅）
	uint8_t  alarmLevel = telemetry_proto::LEVEL_NORMAL; // AlarmLevel
	uint8_t  alarmId    = 0;                // AlarmId
	int16_t  alarmValue = 0;                // 事件触发值（温度 ℃ / 年龄 ms）
	uint32_t seq = 0;                       // 快照变更序号：UI 靠「序号没变就跳过」省重绘
};

// 启动接收任务（display_head.ino 的 setup() 调用，LVGL 初始化之后）。
void startLinkRxTasks(int xCoreID);

// 取当前快照（拷贝出锁，随便用）。loop() 里高频调用，代价是一次小结构体拷贝。
LinkSnapshot linkRxGetSnapshot();
