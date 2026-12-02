/* alarm.cpp — 报警系统主板侧任务壳的实现（胶水层，判定逻辑在 alarm_engine.cpp）。
 *
 * 数据流：5Hz 循环读 CAN 缓存（水温/油温 0x345、CAN 年龄 0x40）与 GPS 缓存
 * （是否有定位），喂给 AlarmEngine；任何一路状态跳变就「广播」一次：
 *   → telemetry_link 发报警事件帧给报警屏（ENABLE_DISPLAY_LINK 时）
 *   → alarm_sound 鸣叫（ENABLE_ALARM_SOUND 时，仅 WARN/CRIT 响）
 */
#include <Arduino.h>
#include "alarm.h"
#include "alarm_config.h"

#if ENABLE_ALARM

#include "alarm_engine.h"
#include "alarm_sound.h"
#include "can_decode.h"
#include "can_frame_cache.h"
#include "gps.h" // gpsModuleConnected()：GPS 模块接入检测（见 gps.h）
#include "gps_cache.h"
#include "telemetry_link.h"
#include "telemetry_proto.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

AlarmEngine s_engine; // 全机唯一判定器（单任务访问，无需加锁）

// 状态跳变广播：报警屏 + 蜂鸣器两个出口，各自受编译开关控制。
void dispatchEvent(const AlarmEventPayload& ev) {
#if ENABLE_DISPLAY_LINK
	telemetryLinkSendAlarmEvent(ev);
#endif
#if ENABLE_ALARM_SOUND
	// NORMAL（解除）不发声——解除靠屏板横幅消失提示即可。
	if (ev.level != telemetry_proto::LEVEL_NORMAL) {
		alarmSoundTrigger(ev.level);
	}
#endif
}

void alarmTask(void* /*pvParameters*/) {
	s_engine.begin(millis());

	// vTaskDelayUntil 保证严格 5Hz（200ms 一拍），不受单拍处理耗时抖动影响。
	TickType_t lastWake = xTaskGetTickCount();
	const TickType_t period = pdMS_TO_TICKS(200);

	for (;;) {
		vTaskDelayUntil(&lastWake, period);
		const uint32_t now = millis();
		AlarmEventPayload ev;
		CanFrameCacheEntry e;

		// ---- 水温 / 机油温度（0x345 @10Hz）----
		if (peekCanFrameByIdentifier(0x345, false, e) && e.valid) {
			if (s_engine.feedWaterTemp(decodeWaterTempC(e.data), now, ev)) dispatchEvent(ev);
			if (s_engine.feedOilTemp(decodeOilTempC(e.data), now, ev)) dispatchEvent(ev);
		}
		// 没收到过 0x345 不误报温度（可能只是还没拧电门），但 CAN 链路本身有超时监控兜底。

		// ---- CAN 链路年龄（用最快的 0x40 @100Hz 当「总线心跳」）----
		// peek 失败（从没收到过这帧）按超大年龄喂——电门已拧却无 CAN 就该报。
		uint32_t canAge = 0xFFFF;
		if (peekCanFrameByIdentifier(0x40, false, e) && e.valid) {
			const uint32_t age = now - e.lastUpdatedMs;
			canAge = (age > 0xFFFF) ? 0xFFFF : age;
		}
		if (s_engine.feedCanAge(static_cast<uint16_t>(canAge), now, ev)) dispatchEvent(ev);

		// ---- GPS 定位状态 ----
		// 模块接入门禁：「没接 GPS」≠「有 GPS 但没定位」，两者不该同样报警。
		// gpsModuleConnected()（见 gps.h）= 开机以来 GPS 串口收到过 NMEA 字节：
		//   - 未接入 → 干脆不喂引擎。AlarmEngine 从 begin() 起保持 NORMAL，
		//     永不触发 GPS_NOFIX 报警；将来模块一插上（热插拔也行）字节一到，
		//     门禁自动放行，正常的定位超时监控即刻生效。
		//   - 已接入 → 照常喂：定位失败（隧道、冷启动超时）仍按原逻辑报警。
		if (gpsModuleConnected()) {
			// 注意：get() 只在 GPS 任务刚存了新数据时才覆盖拷贝（pendingNotify 门），
			// 没有新数据时 s_gpsSnap 原样不动。所以必须持有「最近一次快照」——
			// 用局部变量会在 GPS 短暂无更新时读到未初始化的栈垃圾。
			static GpsCache s_gpsSnap = {}; // 零初始化 = locationValid=false：还没数据按无定位处理
			int8_t syncBits = 0;
			g_gpsCacheStore.get(s_gpsSnap, syncBits); // 返回值只表示「这次有新数据」，快照两种情况都可用
			if (s_engine.feedGpsFix(s_gpsSnap.locationValid, now, ev)) dispatchEvent(ev);
		}
	}
}

} // namespace

// 启动报警任务（brz-can.ino 的 setup() 调用；建议钉核 1，与 GPS 任务同核）。
// 蜂鸣任务也在这里一并启动（发声与判定同体：线断了蜂鸣照样响）。
void startAlarmTasks(int xCoreID) {
#if ENABLE_ALARM_SOUND
	startAlarmSoundTask(xCoreID);
#endif
	xTaskCreatePinnedToCore(alarmTask, "Alarm", 4096, nullptr, PRIO_ALARM_TASK, nullptr, xCoreID);
}

#else // !ENABLE_ALARM：整模块编译为空，ino 里的调用无需条件编译

void startAlarmTasks(int /*xCoreID*/) {}

#endif // ENABLE_ALARM
