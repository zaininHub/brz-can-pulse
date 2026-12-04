// Host-side unit tests for the sensor/GPS presence auto-detection helpers.
//
// What runs on the PC: the pure-logic pieces only —
//   - OilChannelPresence (oil_sensor.h): hysteresis state machine that decides
//     whether each analog channel has a sensor attached. Header-only, no
//     Arduino/ADC needed.
//   - alarm logic interplay is covered in test_telemetry_link.cpp; here we pin
//     the oil presence contract that alarm/engine code relies on indirectly:
//     both channels start disconnected, flip on after the debounce window,
//     and flip off again only after a sustained sentinel reading.
//
// Build & run (from repo root):
//   clang++ -std=c++17 -Wall -I brz-can -DENABLE_OIL_SENSOR=1 \
//     brz-can/test/host_test/test_presence_detect.cpp \
//     -o /tmp/test_presence_detect && /tmp/test_presence_detect
//
// 注意：必须加 -DENABLE_OIL_SENSOR=1 —— 头文件默认关闭（裸板调试期防浮空误判），
// 关闭时 OilChannelPresence 整块不参与编译。
//
// Expected output: "ALL N TESTS PASSED", exit code 0.

#include <cstdio>

#include "oil_sensor.h"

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

// ---------------------------------------------------------------------------
// Initial state: nothing connected until proven otherwise (safe default —
// the firmware must not inject 0x7E0 frames when no sensor is attached).
// ---------------------------------------------------------------------------
static void testInitialDisconnected() {
	OilChannelPresence p;
	CHECK(!p.connected);
	CHECK(p.validRun == 0);
	CHECK(p.invalidRun == 0);
}

// ---------------------------------------------------------------------------
// Connect: after OIL_PRESENT_AFTER_VALID_N consecutive valid readings the
// channel flips to connected; fewer than that must not flip it.
// ---------------------------------------------------------------------------
static void testConnectAfterDebounce() {
	OilChannelPresence p;
	// One less than the debounce window: still disconnected.
	for (int i = 0; i < OIL_PRESENT_AFTER_VALID_N - 1; ++i) {
		CHECK(!p.feed(true));
		CHECK(!p.connected);
	}
	// The Nth consecutive valid reading flips the state exactly once.
	CHECK(p.feed(true));
	CHECK(p.connected);
	// Subsequent valid readings are no-ops (no repeated "connected" events).
	for (int i = 0; i < 10; ++i) {
		CHECK(!p.feed(true));
	}
	CHECK(p.connected);
}

// ---------------------------------------------------------------------------
// Isolated invalid readings must NOT disconnect a connected channel —
// that's the whole point of the hysteresis (a single ADC glitch, engine
// vibration, momentary noise shouldn't drop the channel).
// ---------------------------------------------------------------------------
static void testGlitchDoesNotDisconnect() {
	OilChannelPresence p;
	for (int i = 0; i < OIL_PRESENT_AFTER_VALID_N; ++i) {
		(void)p.feed(true);
	}
	CHECK(p.connected);
	// Scatter a few invalid readings between valid ones.
	for (int i = 0; i < OIL_ABSENT_AFTER_INVALID_N + 5; ++i) {
		(void)p.feed(i % 2 == 0);
		CHECK(p.connected);
	}
	// End on a valid run so the channel is left "connected" cleanly.
	for (int i = 0; i < OIL_PRESENT_AFTER_VALID_N; ++i) {
		(void)p.feed(true);
	}
	CHECK(p.connected);
}

// ---------------------------------------------------------------------------
// Disconnect: only OIL_ABSENT_AFTER_INVALID_N consecutive invalid readings
// (sentinel values) flip the channel off; it then re-connects normally.
// ---------------------------------------------------------------------------
static void testDisconnectAfterSustainedSentinel() {
	OilChannelPresence p;
	for (int i = 0; i < OIL_PRESENT_AFTER_VALID_N; ++i) {
		(void)p.feed(true);
	}
	CHECK(p.connected);
	// One less than the disconnect window: still connected.
	for (int i = 0; i < OIL_ABSENT_AFTER_INVALID_N - 1; ++i) {
		CHECK(!p.feed(false));
		CHECK(p.connected);
	}
	// The Nth consecutive invalid reading flips it off exactly once.
	CHECK(p.feed(false));
	CHECK(!p.connected);
	// Stay quiet: further invalid readings produce no more events.
	CHECK(!p.feed(false));
	// Plug the sensor back in: debounce applies again from scratch.
	for (int i = 0; i < OIL_PRESENT_AFTER_VALID_N - 1; ++i) {
		CHECK(!p.feed(true));
	}
	CHECK(p.feed(true));
	CHECK(p.connected);
}

// ---------------------------------------------------------------------------
// Constants sanity: the documented contract is "connect ≈ 125 ms at 40 Hz"
// (5 × 25 ms) and "disconnect ≈ 5 s" (200 × 25 ms).
// ---------------------------------------------------------------------------
static void testConstantsMatchDocs() {
	CHECK(OIL_PRESENT_AFTER_VALID_N == 5);
	CHECK(OIL_ABSENT_AFTER_INVALID_N == 200);
	CHECK(OIL_ABSENT_AFTER_INVALID_N > OIL_PRESENT_AFTER_VALID_N * 10);
}

int main() {
	testInitialDisconnected();
	testConnectAfterDebounce();
	testGlitchDoesNotDisconnect();
	testDisconnectAfterSustainedSentinel();
	testConstantsMatchDocs();

	if (g_failed == 0) {
		std::printf("ALL %d TESTS PASSED\n", g_total);
		return 0;
	}
	std::printf("%d/%d TESTS FAILED\n", g_failed, g_total);
	return 1;
}
