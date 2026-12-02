/* alarm_engine.h — 报警判定「纯逻辑核」：阈值 + 回滞状态机，不含任何硬件依赖。
 *
 * 数据流角色：主板 alarm.cpp 的后台任务每秒 5 次把最新传感器值喂给 AlarmEngine；
 * 引擎内部对每路报警维护一个状态（正常/注意/严重），状态跳变时吐出一个
 * AlarmEventPayload，由调用方转发给蜂鸣器和报警屏。
 *
 * 为什么拆成纯逻辑：这一层是整个报警系统最值得单元测试的部分（阈值边界、
 * 回滞、降级路径），拆出来就能在 Mac 上跑 host_test 反复验证，不碰车不碰硬件。
 *
 * 回滞（迟滞）规则，详见方案书 §4.2：
 *   NORMAL → WARN：值 ≥ WARN 阈值；        WARN → NORMAL：值 ≤ WARN 阈值 - 回滞量
 *   WARN → CRIT：值 ≥ CRIT 阈值；          CRIT → WARN：值 ≤ CRIT 阈值 - 回滞量
 *   关键安全规则：CRIT 不允许直接跳回 NORMAL，必须先经过 WARN——
 *   防止「水温瞬间掉读数（传感器抽风）被误判成降温」。
 * 超时类通道（CAN 年龄）规则类似，只是「值越大越糟」，恢复无回滞但要求
 * 连续 2 拍低于恢复线（防单帧毛刺反复触发）。
 */
#pragma once
#include <stdint.h>
#include <limits.h>
#include "telemetry_proto.h"
#include "alarm_config.h" // 阈值宏（回滞规则与这些数值绑死，随头一起给出；纯宏定义，host 测试也能编）

using telemetry_proto::AlarmEventPayload;
using telemetry_proto::AlarmId;
using telemetry_proto::AlarmLevel;

class AlarmEngine {
public:
	// 上电初始化；nowMs=当前毫秒（GPS 热身期从这一刻起算）。
	void begin(uint32_t nowMs);

	// ---- 喂样本接口：每路一个。返回 true 表示该路状态发生跳变，outEvent 已填好 ----
	bool feedWaterTemp(int16_t tempC, uint32_t nowMs, AlarmEventPayload& outEvent);
	bool feedOilTemp(int16_t tempC, uint32_t nowMs, AlarmEventPayload& outEvent);
	bool feedCanAge(uint16_t ageMs, uint32_t nowMs, AlarmEventPayload& outEvent);
	bool feedGpsFix(bool hasFix,   uint32_t nowMs, AlarmEventPayload& outEvent);

	// 查询某路当前状态（屏板重连时补发当前状态用）。
	uint8_t levelOf(AlarmId id) const;

private:
	// 每路报警的运行状态。
	struct Channel {
		uint8_t level = static_cast<uint8_t>(telemetry_proto::LEVEL_NORMAL);
		uint16_t belowCount = 0;   // 超时类：连续低于恢复线的拍数
		uint32_t noFixSinceMs = 0; // GPS：首次「无定位」出现的时刻
		bool noFixTimerOn = false;
	};

	// 温度类通道的通用步进（水温/机油温共用一套回滞逻辑）。
	// 参数：warnC/critC/clearC/critClearC 来自 alarm_config.h。
	static bool stepTempChannel(Channel& ch, int16_t valueC,
	                            int16_t warnC, int16_t critC,
	                            int16_t clearC, int16_t critClearC,
	                            AlarmId id, uint32_t nowMs, AlarmEventPayload& outEvent);

	Channel water_, oil_, can_, gps_;
	uint32_t bootMs_ = 0;
};
