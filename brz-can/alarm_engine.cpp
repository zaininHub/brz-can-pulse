/* alarm_engine.cpp — 报警判定纯逻辑核的实现（阈值状态机 + 回滞）。
 * 被两处复用：主板 alarm.cpp 的任务壳（真机）；test/host_test（Mac 单元测试）。
 * 本文件不 include 任何 Arduino/FreeRTOS 头，保持可在任何 C++17 环境编译。
 */
#include "alarm_engine.h"
#include "alarm_config.h"

using telemetry_proto::AlarmEventPayload;
using telemetry_proto::AlarmId;
using telemetry_proto::LEVEL_CRIT;
using telemetry_proto::LEVEL_NORMAL;
using telemetry_proto::LEVEL_WARN;

void AlarmEngine::begin(uint32_t nowMs) {
	bootMs_ = nowMs;
	water_ = Channel();
	oil_ = Channel();
	can_ = Channel();
	gps_ = Channel();
	// GPS 计时器从上电这一刻起跑：热身期内（ALARM_GPS_WARMUP_MS）不报「无定位」。
	gps_.noFixSinceMs = nowMs;
	gps_.noFixTimerOn = true;
}

// ---- 温度类通用步进（水温/机油温共用；规则见 alarm_engine.h 顶部注释）----
bool AlarmEngine::stepTempChannel(Channel& ch, int16_t valueC,
                                  int16_t warnC, int16_t critC,
                                  int16_t clearC, int16_t critClearC,
                                  AlarmId id, uint32_t /*nowMs*/,
                                  AlarmEventPayload& outEvent) {
	uint8_t newLevel = ch.level;
	switch (ch.level) {
		case LEVEL_NORMAL:
			if (valueC >= critC)      newLevel = LEVEL_CRIT;
			else if (valueC >= warnC) newLevel = LEVEL_WARN;
			break;
		case LEVEL_WARN:
			// 注意顺序：先判 CRIT（ WARN 中越过 CRIT 线必须升级），再判回滞解除。
			if (valueC >= critC)      newLevel = LEVEL_CRIT;
			else if (valueC <= clearC) newLevel = LEVEL_NORMAL;
			break;
		case LEVEL_CRIT:
			// 唯一出口：降到 CRIT-回滞线以下，且只能先退到 WARN（安全规则）。
			if (valueC <= critClearC) newLevel = LEVEL_WARN;
			break;
		default:
			newLevel = LEVEL_NORMAL;
			break;
	}
	if (newLevel == ch.level) return false; // 状态没变，不产生事件
	ch.level = newLevel;
	outEvent.alarmId = static_cast<uint8_t>(id);
	outEvent.level = newLevel;
	outEvent.value = valueC;
	return true;
}

bool AlarmEngine::feedWaterTemp(int16_t tempC, uint32_t nowMs, AlarmEventPayload& outEvent) {
	return stepTempChannel(water_, tempC,
	                       ALARM_WATER_TEMP_WARN_C, ALARM_WATER_TEMP_CRIT_C,
	                       ALARM_WATER_TEMP_CLEAR_C, ALARM_WATER_TEMP_CRIT_CLEAR_C,
	                       AlarmId::ALARM_WATER_TEMP, nowMs, outEvent);
}

bool AlarmEngine::feedOilTemp(int16_t tempC, uint32_t nowMs, AlarmEventPayload& outEvent) {
	return stepTempChannel(oil_, tempC,
	                       ALARM_OIL_TEMP_WARN_C, ALARM_OIL_TEMP_CRIT_C,
	                       ALARM_OIL_TEMP_CLEAR_C, ALARM_OIL_TEMP_CRIT_CLEAR_C,
	                       AlarmId::ALARM_OIL_TEMP, nowMs, outEvent);
}

// ---- CAN 链路年龄：值越大越糟；恢复要求连续 2 拍低于恢复线（防单帧毛刺）----
bool AlarmEngine::feedCanAge(uint16_t ageMs, uint32_t nowMs, AlarmEventPayload& outEvent) {
	uint8_t newLevel = can_.level;
	switch (can_.level) {
		case LEVEL_NORMAL:
			if (ageMs >= ALARM_CAN_AGE_CRIT_MS)      newLevel = LEVEL_CRIT;
			else if (ageMs >= ALARM_CAN_AGE_WARN_MS) newLevel = LEVEL_WARN;
			break;
		case LEVEL_WARN:
			if (ageMs >= ALARM_CAN_AGE_CRIT_MS) {
				newLevel = LEVEL_CRIT;
			} else if (ageMs <= ALARM_CAN_AGE_CLEAR_MS) {
				// 连续 2 拍恢复才退出（5Hz 采样 = 约 400ms 平稳恢复）。
				if (++can_.belowCount >= 2) newLevel = LEVEL_NORMAL;
			} else {
				can_.belowCount = 0;
			}
			break;
		case LEVEL_CRIT:
			if (ageMs <= ALARM_CAN_AGE_CLEAR_MS) {
				if (++can_.belowCount >= 2) newLevel = LEVEL_WARN; // 同样只退到 WARN
			} else {
				can_.belowCount = 0;
			}
			break;
		default:
			newLevel = LEVEL_NORMAL;
			break;
	}
	if (newLevel == can_.level) return false;
	can_.level = newLevel;
	can_.belowCount = 0; // 状态切换即清零：CRIT 期攒的恢复计数不许漏进 WARN 期
	outEvent.alarmId = static_cast<uint8_t>(AlarmId::ALARM_CAN_TIMEOUT);
	outEvent.level = newLevel;
	outEvent.value = static_cast<int16_t>(ageMs);
	return true;
}

// ---- GPS：上电热身期内不报；热身后「持续无定位」超过阈值才报 WARN；定位恢复即清 ----
bool AlarmEngine::feedGpsFix(bool hasFix, uint32_t nowMs, AlarmEventPayload& outEvent) {
	const uint8_t prev = gps_.level;
	if (hasFix) {
		gps_.noFixTimerOn = false;
		gps_.level = LEVEL_NORMAL;
	} else {
		// 仍在热身期：刷新计时起点（热身期从上电算，不从此刻算，见 begin()）。
		if (nowMs - bootMs_ < ALARM_GPS_WARMUP_MS) return false;
		if (!gps_.noFixTimerOn) {
			gps_.noFixSinceMs = nowMs;
			gps_.noFixTimerOn = true;
		}
		if (nowMs - gps_.noFixSinceMs >= ALARM_GPS_NOFIX_AFTER_MS) {
			gps_.level = LEVEL_WARN; // 无定位只到 WARN 级（不影响行车安全决策）
		}
	}
	if (gps_.level == prev) return false;
	outEvent.alarmId = static_cast<uint8_t>(AlarmId::ALARM_GPS_NO_FIX);
	outEvent.level = gps_.level;
	outEvent.value = hasFix ? 0 : static_cast<int16_t>(nowMs - gps_.noFixSinceMs);
	return true;
}

uint8_t AlarmEngine::levelOf(AlarmId id) const {
	switch (id) {
		case AlarmId::ALARM_WATER_TEMP:  return water_.level;
		case AlarmId::ALARM_OIL_TEMP:    return oil_.level;
		case AlarmId::ALARM_CAN_TIMEOUT: return can_.level;
		case AlarmId::ALARM_GPS_NO_FIX:  return gps_.level;
	}
	return LEVEL_NORMAL;
}
