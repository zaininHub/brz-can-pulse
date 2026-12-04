// Host-side unit tests for the telemetry/alarm link layer.
//
// What runs on the PC: telemetry_proto.cpp (frame codec) + alarm_engine.cpp
// (threshold state machine). No hardware, no FreeRTOS, no Arduino.
//
// Build & run (from repo root):
//   clang++ -std=c++17 -Wall -I brz-can \
//     brz-can/test/host_test/test_telemetry_link.cpp \
//     brz-can/telemetry_proto.cpp brz-can/alarm_engine.cpp \
//     -o /tmp/test_telemetry_link && /tmp/test_telemetry_link
//
// Expected output: "ALL N TESTS PASSED", exit code 0.

#include <cstdio>
#include <cstring>

#include "telemetry_proto.h"
#include "alarm_engine.h"

static int g_failed = 0;
static int g_total = 0;

#define CHECK(cond)                                                          \
	do {                                                                     \
		++g_total;                                                           \
		if (!(cond)) {                                                       \
			++g_failed;                                                      \
			std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
		}                                                                    \
	} while (0)

#define CHECK_EQ_U32(actual, expected)                                       \
	do {                                                                     \
		++g_total;                                                           \
		uint32_t a_ = static_cast<uint32_t>(actual);                         \
		uint32_t e_ = static_cast<uint32_t>(expected);                       \
		if (a_ != e_) {                                                      \
			++g_failed;                                                      \
			std::printf("FAIL %s:%d  %s = 0x%08X, expected 0x%08X\n",        \
				__FILE__, __LINE__, #actual, a_, e_);                        \
		}                                                                    \
	} while (0)

using namespace telemetry_proto;

// ---------------------------------------------------------------------------
// CRC-8: the standard check value for CRC-8/ATM (poly 0x07) over "123456789"
// is 0xF4. If this fails the CRC implementation is wrong, full stop.
// ---------------------------------------------------------------------------
static void testCrc8KnownVector() {
	const uint8_t vec[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
	CHECK_EQ_U32(crc8(vec, sizeof(vec)), 0xF4);
	uint8_t empty = 0;
	CHECK_EQ_U32(crc8(&empty, 0), 0x00); // CRC of nothing = init value
}

// ---------------------------------------------------------------------------
// Frame pack -> parse round-trip for all three frame types.
// ---------------------------------------------------------------------------
static void testRoundTrip() {
	uint8_t buf[64];

	TelemetryPayload t{};
	t.rpm = 7250; t.speedKmh = 128; t.waterTempC = 112; t.oilTempC = 138;
	t.gear = 3; t.throttlePct = 97; t.brakeKpa = 5120; t.canAgeMs = 12;
	size_t n = packTelemetry(t, buf, sizeof(buf));
	CHECK(n == 6 + kTelemetryPayloadLen);
	{
		Parser p;
		DecodedFrame f;
		p.feed(buf, n);
		CHECK(p.nextFrame(f));
		TelemetryPayload out{};
		CHECK(decodeTelemetry(f, out));
		CHECK_EQ_U32(out.rpm, t.rpm);
		CHECK_EQ_U32(out.speedKmh, t.speedKmh);
		CHECK_EQ_U32(out.waterTempC, t.waterTempC);
		CHECK_EQ_U32(out.oilTempC, t.oilTempC);
		CHECK_EQ_U32(out.gear, t.gear);
		CHECK_EQ_U32(out.throttlePct, t.throttlePct);
		CHECK_EQ_U32(out.brakeKpa, t.brakeKpa);
		CHECK_EQ_U32(out.canAgeMs, t.canAgeMs);
		CHECK(!p.nextFrame(f)); // nothing left
	}

	AlarmEventPayload e{ALARM_WATER_TEMP, LEVEL_CRIT, -32768};
	n = packAlarmEvent(e, buf, sizeof(buf));
	CHECK(n == 6 + kAlarmEventPayloadLen);
	{
		Parser p;
		DecodedFrame f;
		p.feed(buf, n);
		CHECK(p.nextFrame(f));
		AlarmEventPayload out{};
		CHECK(decodeAlarmEvent(f, out));
		CHECK_EQ_U32(out.alarmId, e.alarmId);
		CHECK_EQ_U32(out.level, e.level);
		CHECK_EQ_U32(static_cast<int32_t>(out.value), static_cast<int32_t>(e.value));
	}

	HeartbeatPayload h{123456789};
	n = packHeartbeat(h, buf, sizeof(buf));
	CHECK(n == 6 + kHeartbeatPayloadLen);
	{
		Parser p;
		DecodedFrame f;
		p.feed(buf, n);
		CHECK(p.nextFrame(f));
		HeartbeatPayload out{};
		CHECK(decodeHeartbeat(f, out));
		CHECK_EQ_U32(out.uptimeMs, h.uptimeMs);
	}

	// Frame header layout: AA 55 ver type len ... crc
	TelemetryPayload t2{};
	t2.rpm = 1;
	n = packTelemetry(t2, buf, sizeof(buf));
	CHECK_EQ_U32(buf[0], 0xAA);
	CHECK_EQ_U32(buf[1], 0x55);
	CHECK_EQ_U32(buf[2], kProtocolVersion);
	CHECK_EQ_U32(buf[3], FRAME_TELEMETRY);
	CHECK_EQ_U32(buf[4], kTelemetryPayloadLen);
	CHECK_EQ_U32(buf[5 + kTelemetryPayloadLen],
	             crc8(buf + 2, kTelemetryPayloadLen + 3)); // crc covers ver..payload
}

// ---------------------------------------------------------------------------
// Two frames back to back in one feed() call; also torn delivery (byte-at-a-time).
// ---------------------------------------------------------------------------
static void testBatchedAndTorn() {
	uint8_t buf[64];
	AlarmEventPayload e1{ALARM_OIL_TEMP, LEVEL_WARN, 131};
	HeartbeatPayload h1{777};
	size_t n1 = packAlarmEvent(e1, buf, sizeof(buf));
	size_t n2 = packHeartbeat(h1, buf + n1, sizeof(buf) - n1);

	{
		Parser p;
		DecodedFrame f;
		p.feed(buf, n1 + n2);
		CHECK(p.nextFrame(f));
		AlarmEventPayload out{};
		CHECK(decodeAlarmEvent(f, out) && out.alarmId == ALARM_OIL_TEMP);
		CHECK(p.nextFrame(f));
		HeartbeatPayload outH{};
		CHECK(decodeHeartbeat(f, outH) && outH.uptimeMs == 777);
	}

	{
		// Torn: feed one byte at a time; both frames must still come out.
		Parser p;
		DecodedFrame f;
		for (size_t i = 0; i < n1 + n2; ++i) p.feed(buf + i, 1);
		CHECK(p.nextFrame(f));
		CHECK(f.type == FRAME_ALARM_EVENT);
		CHECK(p.nextFrame(f));
		CHECK(f.type == FRAME_HEARTBEAT);
	}
}

// ---------------------------------------------------------------------------
// Garbage tolerance: dirty bytes between frames, flipped payload bit (CRC
// failure drops the frame), bogus version, oversized len.
// ---------------------------------------------------------------------------
static void testGarbageTolerance() {
	uint8_t good[64];
	TelemetryPayload t{};
	t.rpm = 3000;
	size_t n = packTelemetry(t, good, sizeof(good));

	{ // dirty bytes + back-to-back good frame
		uint8_t stream[80];
		const uint8_t dirt[] = {0x00, 0xAA, 0xFF, 0x55, 0x01};
		size_t off = 0;
		memcpy(stream + off, dirt, sizeof(dirt)); off += sizeof(dirt);
		memcpy(stream + off, good, n); off += n;
		Parser p;
		DecodedFrame f;
		p.feed(stream, off);
		CHECK(p.nextFrame(f));
		TelemetryPayload out{};
		CHECK(decodeTelemetry(f, out) && out.rpm == 3000);
		CHECK(!p.nextFrame(f));
	}

	{ // corrupted payload byte: CRC mismatch -> frame dropped
		uint8_t bad[64];
		memcpy(bad, good, n);
		bad[7] ^= 0x01;
		Parser p;
		DecodedFrame f;
		p.feed(bad, n);
		CHECK(!p.nextFrame(f));
	}

	{ // corrupted CRC byte: frame dropped
		uint8_t bad[64];
		memcpy(bad, good, n);
		bad[n - 1] ^= 0xFF;
		Parser p;
		DecodedFrame f;
		p.feed(bad, n);
		CHECK(!p.nextFrame(f));
	}

	{ // wrong protocol version: dropped
		uint8_t bad[64];
		memcpy(bad, good, n);
		bad[2] = 0x02;
		bad[5 + kTelemetryPayloadLen] = 0x00; // crc will mismatch anyway
		Parser p;
		DecodedFrame f;
		p.feed(bad, n);
		CHECK(!p.nextFrame(f));
	}

	{ // oversized length field: dropped, parser resyncs on a following frame
		uint8_t stream[80];
		size_t off = 0;
		memcpy(stream + off, good, n); off += n;
		stream[4] = 0xFF; // smash len field of the copy we just appended? simpler:
		// rebuild: bogus frame with len=0xFF then a good frame
		uint8_t bogus[] = {0xAA, 0x55, 0x01, 0x03, 0xFF, 0x00};
		off = 0;
		memcpy(stream + off, bogus, sizeof(bogus)); off += sizeof(bogus);
		memcpy(stream + off, good, n); off += n;
		Parser p;
		DecodedFrame f;
		p.feed(stream, off);
		CHECK(p.nextFrame(f));
		TelemetryPayload out{};
		CHECK(decodeTelemetry(f, out) && out.rpm == 3000);
		CHECK(!p.nextFrame(f));
	}

	{ // payload containing fake sync bytes must not confuse the parser
		AlarmEventPayload e{ALARM_CAN_TIMEOUT, LEVEL_WARN, 0};
		uint8_t withSync[64];
		size_t m = packAlarmEvent(e, withSync, sizeof(withSync));
		// payload starts at index 5: overwrite first two payload bytes with AA 55
		AlarmEventPayload e2{ALARM_CAN_TIMEOUT, LEVEL_WARN, 0};
		e2.value = 0; // keep
		withSync[5] = 0xAA;
		withSync[6] = 0x55;
		// recompute crc for the modified payload
		withSync[m - 1] = crc8(withSync + 2, kAlarmEventPayloadLen + 3);
		Parser p;
		DecodedFrame f;
		p.feed(withSync, m);
		CHECK(p.nextFrame(f));
		AlarmEventPayload out{};
		CHECK(decodeAlarmEvent(f, out) && out.value == 0);
	}
}

// ---------------------------------------------------------------------------
// AlarmEngine: temperature channel thresholds + hysteresis.
// ---------------------------------------------------------------------------
static void testAlarmEngineWaterTemp() {
	AlarmEngine eng;
	AlarmEventPayload ev;
	eng.begin(1000);
	CHECK_EQ_U32(eng.levelOf(ALARM_WATER_TEMP), LEVEL_NORMAL);

	// Normal cruising: no events.
	CHECK(!eng.feedWaterTemp(88, 1000, ev));
	CHECK(!eng.feedWaterTemp(104, 1200, ev)); // 104 < 105 warn: still normal

	// Cross warn threshold at 105.
	CHECK(eng.feedWaterTemp(105, 1400, ev));
	CHECK_EQ_U32(ev.alarmId, ALARM_WATER_TEMP);
	CHECK_EQ_U32(ev.level, LEVEL_WARN);
	CHECK_EQ_U32(ev.value, 105);

	// Hysteresis: 104 is below warn but above clear (102) -> stays WARN, no event.
	CHECK(!eng.feedWaterTemp(104, 1600, ev));
	CHECK_EQ_U32(eng.levelOf(ALARM_WATER_TEMP), LEVEL_WARN);

	// 101 <= clear: back to normal.
	CHECK(eng.feedWaterTemp(101, 1800, ev));
	CHECK_EQ_U32(ev.level, LEVEL_NORMAL);
	CHECK_EQ_U32(eng.levelOf(ALARM_WATER_TEMP), LEVEL_NORMAL);

	// Jump straight past warn to crit.
	CHECK(eng.feedWaterTemp(116, 2000, ev));
	CHECK_EQ_U32(ev.level, LEVEL_CRIT);

	// CRIT safety rule: 108 <= critClear(110) -> must step down to WARN only,
	// never straight to NORMAL.
	CHECK(eng.feedWaterTemp(108, 2200, ev));
	CHECK_EQ_U32(ev.level, LEVEL_WARN);
	CHECK_EQ_U32(eng.levelOf(ALARM_WATER_TEMP), LEVEL_WARN);

	// And from WARN, 108 is above clear(102): stays WARN.
	CHECK(!eng.feedWaterTemp(108, 2400, ev));
	// Then clear.
	CHECK(eng.feedWaterTemp(100, 2600, ev));
	CHECK_EQ_U32(ev.level, LEVEL_NORMAL);
}

static void testAlarmEngineOilTemp() {
	AlarmEngine eng;
	AlarmEventPayload ev;
	eng.begin(0);
	CHECK(!eng.feedOilTemp(110, 100, ev)); // 110 < warn(120): normal
	CHECK(eng.feedOilTemp(120, 200, ev));  // warn at 120（brz-tune 收油红线）
	CHECK_EQ_U32(ev.level, LEVEL_WARN);
	CHECK(eng.feedOilTemp(130, 300, ev));  // crit at 130（极限区）
	CHECK_EQ_U32(ev.level, LEVEL_CRIT);
	CHECK(!eng.feedOilTemp(125, 400, ev)); // 125 > critClear(124): stays CRIT
	CHECK_EQ_U32(eng.levelOf(ALARM_OIL_TEMP), LEVEL_CRIT);
	CHECK(eng.feedOilTemp(124, 500, ev));  // 124 <= 124: down to WARN
	CHECK_EQ_U32(ev.level, LEVEL_WARN);
	CHECK(eng.feedOilTemp(116, 600, ev));  // <= clear(116): normal
	CHECK_EQ_U32(ev.level, LEVEL_NORMAL);
}

// ---------------------------------------------------------------------------
// AlarmEngine: CAN age channel (timeout semantics, 2-tick recovery).
// ---------------------------------------------------------------------------
static void testAlarmEngineCanAge() {
	AlarmEngine eng;
	AlarmEventPayload ev;
	eng.begin(0);
	CHECK(!eng.feedCanAge(20, 100, ev));
	CHECK(eng.feedCanAge(600, 200, ev));   // warn >= 500
	CHECK_EQ_U32(ev.alarmId, ALARM_CAN_TIMEOUT);
	CHECK_EQ_U32(ev.level, LEVEL_WARN);
	CHECK(eng.feedCanAge(2500, 400, ev));  // crit >= 2000
	CHECK_EQ_U32(ev.level, LEVEL_CRIT);
	// One clean tick is not enough to leave CRIT.
	CHECK(!eng.feedCanAge(100, 600, ev));
	CHECK_EQ_U32(eng.levelOf(ALARM_CAN_TIMEOUT), LEVEL_CRIT);
	// Second clean tick: CRIT -> WARN (never straight to NORMAL).
	CHECK(eng.feedCanAge(100, 800, ev));
	CHECK_EQ_U32(ev.level, LEVEL_WARN);
	// And WARN needs two clean ticks as well.
	CHECK(!eng.feedCanAge(100, 1000, ev));
	CHECK(eng.feedCanAge(100, 1200, ev));
	CHECK_EQ_U32(ev.level, LEVEL_NORMAL);
	// Flapping: warn then single clean tick must not clear.
	CHECK(eng.feedCanAge(600, 1400, ev));
	CHECK_EQ_U32(ev.level, LEVEL_WARN);
	CHECK(!eng.feedCanAge(50, 1600, ev));
	CHECK_EQ_U32(eng.levelOf(ALARM_CAN_TIMEOUT), LEVEL_WARN);
	CHECK(eng.feedCanAge(50, 1800, ev));
	CHECK_EQ_U32(ev.level, LEVEL_NORMAL);
}

// ---------------------------------------------------------------------------
// AlarmEngine: GPS no-fix channel.
// 引擎计时语义（与实现一致）：上电即起跑「无定位」计时；热身期内只跑表不报警。
//   - 冷启动从未有定位（地库停车一周）：热身一结束立刻 WARN；
//   - 行驶中丢定位：丢点起算，持续 10 秒 WARN；定位恢复立刻 NORMAL。
// ---------------------------------------------------------------------------
static void testAlarmEngineGps() {
	AlarmEventPayload ev;
	const uint32_t boot = 50000;

	{ // 常规场景：热身期内有定位 → 行驶中丢失 → 10 秒后 WARN → 恢复即 NORMAL
		AlarmEngine eng;
		eng.begin(boot);
		CHECK(!eng.feedGpsFix(true, boot + 1000, ev));    // 有定位：无事件
		CHECK(!eng.feedGpsFix(true, boot + 130000, ev));  // 热身期外仍有定位
		CHECK(!eng.feedGpsFix(false, boot + 140000, ev)); // 丢定位：计时起点=此刻
		CHECK(!eng.feedGpsFix(false, boot + 149000, ev)); // 才 9 秒：还不报
		CHECK(eng.feedGpsFix(false, boot + 150000, ev));  // 满 10 秒：WARN
		CHECK_EQ_U32(ev.alarmId, ALARM_GPS_NO_FIX);
		CHECK_EQ_U32(ev.level, LEVEL_WARN);
		CHECK(eng.feedGpsFix(true, boot + 151000, ev));   // 定位恢复：立刻 NORMAL
		CHECK_EQ_U32(ev.level, LEVEL_NORMAL);
		// 短暂丢失（<10 秒）不报警
		CHECK(!eng.feedGpsFix(false, boot + 160000, ev));
		CHECK(!eng.feedGpsFix(false, boot + 169000, ev));
		CHECK(!eng.feedGpsFix(true, boot + 169500, ev));
	}

	{ // 冷启动从未有定位：热身一结束立刻 WARN（计时从上电起跑，不等热身后才起算）
		AlarmEngine eng;
		eng.begin(boot);
		CHECK(!eng.feedGpsFix(false, boot + 1000, ev));    // 热身期内不报
		CHECK(!eng.feedGpsFix(false, boot + ALARM_GPS_WARMUP_MS - 1, ev));
		CHECK(eng.feedGpsFix(false, boot + ALARM_GPS_WARMUP_MS, ev)); // 热身一过即报
		CHECK_EQ_U32(ev.level, LEVEL_WARN);
		CHECK(eng.feedGpsFix(true, boot + ALARM_GPS_WARMUP_MS + 500, ev)); // 恢复
		CHECK_EQ_U32(ev.level, LEVEL_NORMAL);
	}
}

int main() {
	testCrc8KnownVector();
	testRoundTrip();
	testBatchedAndTorn();
	testGarbageTolerance();
	testAlarmEngineWaterTemp();
	testAlarmEngineOilTemp();
	testAlarmEngineCanAge();
	testAlarmEngineGps();

	if (g_failed == 0) {
		std::printf("ALL %d TESTS PASSED\n", g_total);
		return 0;
	}
	std::printf("%d/%d TESTS FAILED\n", g_failed, g_total);
	return 1;
}
