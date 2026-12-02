/* telemetry_link.cpp — 主板 → 报警屏 UART 链路的实现。
 *
 * 发送三种帧（协议见 telemetry_proto.h）：
 *   - FRAME_TELEMETRY：15Hz。从 CAN 缓存取转速/水温/油温/挡位/制动/油门/CAN年龄，
 *     车速优先用 GPS（CAN 车速通道 128.5km/h 封顶，见 can_decode.h ⚠）；
 *   - FRAME_ALARM_EVENT：报警跳变时由 alarm.cpp 调 telemetryLinkSendAlarmEvent()；
 *   - FRAME_HEARTBEAT：1Hz，屏板 3 秒收不到任何帧就显示 LINK LOST。
 * 通道没数据时发哨兵值（0xFFFF/0x7FFF/0xFF），屏板显示「--」。
 */
#include <Arduino.h>
#include "telemetry_link.h"
#include "telemetry_proto.h"
#include "alarm_config.h"

#if ENABLE_DISPLAY_LINK

#include "can_decode.h"
#include "can_frame_cache.h"
#include "gps_cache.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace {

// UART2：TX=GPIO17 → 屏板 RX6；RX=GPIO18（协议预留，当前只发不收）。
HardwareSerial& s_link = Serial2;
SemaphoreHandle_t s_txMutex = nullptr; // 周期遥测与事件帧可能并发写串口，加锁串行化

// 带锁写串口（短帧 + 460800 波特，20ms 内必完成）。
void writeFrame(const uint8_t* buf, size_t len) {
	if (s_txMutex == nullptr || buf == nullptr) return;
	if (xSemaphoreTake(s_txMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
		s_link.write(buf, len);
		xSemaphoreGive(s_txMutex);
	}
}

void telemetryTask(void* /*pvParameters*/) {
	uint32_t lastHeartbeatMs = 0;

	TickType_t lastWake = xTaskGetTickCount();
	const TickType_t period = pdMS_TO_TICKS(TELEMETRY_LINK_PERIOD_MS);

	for (;;) {
		vTaskDelayUntil(&lastWake, period);
		const uint32_t now = millis();

		// ---- 组装遥测快照：无数据的通道保持哨兵值 ----
		telemetry_proto::TelemetryPayload t{};
		t.rpm = 0;
		t.speedKmh = 0xFFFF;
		t.waterTempC = 0x7FFF;
		t.oilTempC = 0x7FFF;
		t.gear = 0xFF;
		t.throttlePct = 0xFF;
		t.brakeKpa = 0xFFFF;
		t.canAgeMs = 0xFFFF;

		CanFrameCacheEntry e;
		if (peekCanFrameByIdentifier(0x40, false, e) && e.valid) {
			t.rpm = decodeRpm(e.data);
			t.throttlePct = decodeThrottlePct(e.data);
			const uint32_t age = now - e.lastUpdatedMs;
			t.canAgeMs = (age > 0xFFFF) ? 0xFFFF : static_cast<uint16_t>(age);
		}
		if (peekCanFrameByIdentifier(0x345, false, e) && e.valid) {
			t.waterTempC = decodeWaterTempC(e.data);
			t.oilTempC = decodeOilTempC(e.data);
		}
		if (peekCanFrameByIdentifier(0x139, false, e) && e.valid) {
			t.brakeKpa = decodeBrakeKpa(e.data);
		}
		if (peekCanFrameByIdentifier(0x241, false, e) && e.valid) {
			t.gear = decodeGear(e.data);
		}

		// 车速：GPS 优先（无上限、赛道精度高），GPS 没解算时用 CAN 车速兜底。
		// 同 alarm.cpp：持有最近一次快照——get() 只在有新数据时覆盖拷贝，
		// 局部变量会在 GPS 短暂无更新时读到未初始化的栈垃圾。
		static GpsCache s_gpsSnap = {};
		int8_t syncBits = 0;
		g_gpsCacheStore.get(s_gpsSnap, syncBits);
		if (s_gpsSnap.speedValid) {
			t.speedKmh = static_cast<uint16_t>(s_gpsSnap.speedKmh + 0.5);
		} else if (peekCanFrameByIdentifier(0x139, false, e) && e.valid) {
			t.speedKmh = decodeSpeedKmh(e.data);
		}

		uint8_t frame[telemetry_proto::kMaxFrameLen];
		size_t n = telemetry_proto::packTelemetry(t, frame, sizeof(frame));
		if (n != 0) writeFrame(frame, n);

		// ---- 1Hz 心跳 ----
		if (now - lastHeartbeatMs >= TELEMETRY_HEARTBEAT_PERIOD_MS) {
			lastHeartbeatMs = now;
			telemetry_proto::HeartbeatPayload hb;
			hb.uptimeMs = now;
			size_t m = telemetry_proto::packHeartbeat(hb, frame, sizeof(frame));
			if (m != 0) writeFrame(frame, m);
		}
	}
}

} // namespace

// 初始化 UART2 并启动遥测任务（brz-can.ino 的 setup() 调用；建议钉核 1）。
void startTelemetryLinkTasks(int xCoreID) {
	s_txMutex = xSemaphoreCreateMutex();
	// HardwareSerial::begin(baud, 配置, RX脚, TX脚)
	s_link.begin(TELEMETRY_LINK_BAUD, SERIAL_8N1, TELEMETRY_LINK_RX_PIN, TELEMETRY_LINK_TX_PIN);
	xTaskCreatePinnedToCore(telemetryTask, "Tele_Link", 4096, nullptr, PRIO_TELEMETRY_TASK, nullptr, xCoreID);
}

// 报警跳变时由 alarm.cpp 调用（与周期帧共用同一把串口锁）。
void telemetryLinkSendAlarmEvent(const telemetry_proto::AlarmEventPayload& event) {
	uint8_t frame[telemetry_proto::kMaxFrameLen];
	size_t n = telemetry_proto::packAlarmEvent(event, frame, sizeof(frame));
	if (n != 0) writeFrame(frame, n);
}

#else // !ENABLE_DISPLAY_LINK：整模块编译为空

void startTelemetryLinkTasks(int /*xCoreID*/) {}
void telemetryLinkSendAlarmEvent(const telemetry_proto::AlarmEventPayload& /*event*/) {}

#endif // ENABLE_DISPLAY_LINK
