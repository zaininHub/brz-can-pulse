/* link_rx.cpp — 屏板 UART 接收任务实现。
 *
 * 职责只有三件：
 *   1. 从串口读字节 → telemetry_proto::Parser 解析出完整帧；
 *   2. 按帧类型更新快照（遥测 / 报警事件 / 心跳）；
 *   3. 看门狗：SCREEN_LINK_TIMEOUT_MS 内没有任何帧 → linkUp=false（UI 显示 LINK LOST）。
 */
#include <Arduino.h>
#include "link_rx.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"

using namespace telemetry_proto;

static const char* TAG = "link_rx";

static HardwareSerial s_linkSerial(TELEMETRY_LINK_UART_NUM); // 与主板同一外设编号无妨：这是两块芯片
static Parser s_parser;                 // 字节流解析器：只有 rx 任务触碰，无需加锁
static SemaphoreHandle_t s_mutex;       // 保护下方快照
static LinkSnapshot s_snap;
static uint32_t s_lastFrameMs = 0;      // 最近一次收到任何帧的时刻（锁内读写）

// ---- 把一帧解出的数据落进快照（三个分支都是：锁内改字段 + seq++）----
static void takeFrame(const DecodedFrame& f) {
	if (f.type == FRAME_TELEMETRY) {
		TelemetryPayload t{};
		if (!decodeTelemetry(f, t)) return;
		if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(5)) != pdTRUE) return;
		s_snap.tel = t;
		if (!s_snap.linkUp) s_snap.linkUp = true; // 首帧即上线
		s_lastFrameMs = millis();
		s_snap.seq++;
		xSemaphoreGive(s_mutex);
	} else if (f.type == FRAME_ALARM_EVENT) {
		AlarmEventPayload e{};
		if (!decodeAlarmEvent(f, e)) return;
		if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(5)) != pdTRUE) return;
		s_snap.alarmActive = (e.level != LEVEL_NORMAL); // NORMAL 事件=解除，横幅收起
		s_snap.alarmLevel = e.level;
		s_snap.alarmId    = e.alarmId;
		s_snap.alarmValue = e.value;
		if (!s_snap.linkUp) s_snap.linkUp = true;
		s_lastFrameMs = millis();
		s_snap.seq++;
		xSemaphoreGive(s_mutex);
		ESP_LOGI(TAG, "alarm event: id=%u level=%u value=%d", e.alarmId, e.level, e.value);
	} else if (f.type == FRAME_HEARTBEAT) {
		// 心跳只证明主板活着：刷新时间戳即可，不 bump seq（免得 UI 白刷 1Hz）
		if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(5)) != pdTRUE) return;
		if (!s_snap.linkUp) s_snap.linkUp = true;
		s_lastFrameMs = millis();
		xSemaphoreGive(s_mutex);
	}
}

// ---- 接收任务本体：10ms 一轮「读串口 → 解析 → 看门狗」----
static void linkRxTask(void* /*arg*/) {
	static uint8_t buf[64]; // 460800 波特 10ms 最多来 ~460 字节，64 字节只是单次搬运量
	for (;;) {
		int n = s_linkSerial.read(buf, sizeof(buf));
		if (n > 0) {
			s_parser.feed(buf, static_cast<size_t>(n));
			DecodedFrame f;
			while (s_parser.nextFrame(f)) takeFrame(f);
		}

		// 断链看门狗：超过 SCREEN_LINK_TIMEOUT_MS 没有任何帧 → 判掉线
		if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
			if (s_snap.linkUp && (millis() - s_lastFrameMs) > SCREEN_LINK_TIMEOUT_MS) {
				s_snap.linkUp = false;
				s_snap.alarmActive = false; // 数据已不可信，横幅让位给 LINK LOST
				s_snap.seq++;
				s_parser.reset(); // 丢掉半截帧：重连后从 0xAA55 重新对齐，不猜边界
				ESP_LOGW(TAG, "link lost (no frame for %u ms)", SCREEN_LINK_TIMEOUT_MS);
			}
			xSemaphoreGive(s_mutex);
		}
		vTaskDelay(pdMS_TO_TICKS(10));
	}
}

void startLinkRxTasks(int xCoreID) {
	s_mutex = xSemaphoreCreateMutex();
	s_linkSerial.begin(TELEMETRY_LINK_BAUD, SERIAL_8N1,
	                   DISPLAY_UART_RX_PIN, DISPLAY_UART_TX_PIN);
	xTaskCreatePinnedToCore(linkRxTask, "LinkRx", 4096, nullptr,
	                        PRIO_TELEMETRY_TASK, nullptr, xCoreID);
	ESP_LOGI(TAG, "link rx on RX%d/TX%d @%d baud", DISPLAY_UART_RX_PIN,
	         DISPLAY_UART_TX_PIN, TELEMETRY_LINK_BAUD);
}

LinkSnapshot linkRxGetSnapshot() {
	LinkSnapshot out;
	if (xSemaphoreTake(s_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
		out = s_snap;
		xSemaphoreGive(s_mutex);
	}
	return out; // 拿锁失败也返回默认值：UI 显示「没数据」比卡死好
}
