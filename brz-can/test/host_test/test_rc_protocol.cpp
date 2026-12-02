// Host-side unit tests for the pure protocol/encoding layer.
//
// What runs on the PC: rc_ble_helper.cpp + gps_helper.cpp (no hardware, no
// FreeRTOS, no BLE stack). The Arduino/TinyGPSPlus/FreeRTOS types they touch
// are replaced by the minimal stubs in stub/.
//
// Build & run (from repo root):
//   clang++ -std=c++17 -Wall -I brz-can -I brz-can/test/host_test/stub \
//     brz-can/test/host_test/test_rc_protocol.cpp \
//     brz-can/rc_ble_helper.cpp brz-can/gps_helper.cpp \
//     -o /tmp/test_rc_protocol && /tmp/test_rc_protocol
//
// Expected output: "ALL N TESTS PASSED", exit code 0.

#include <cstdio>
#include <string>

#include "rc_ble_helper.h"
#include "gps_helper.h"

static int g_failed = 0;
static int g_total = 0;

#define CHECK(cond)                                                        \
	do {                                                                   \
		++g_total;                                                         \
		if (!(cond)) {                                                     \
			++g_failed;                                                    \
			std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);    \
		}                                                                  \
	} while (0)

#define CHECK_EQ_U32(actual, expected)                                     \
	do {                                                                   \
		++g_total;                                                         \
		uint32_t a_ = static_cast<uint32_t>(actual);                       \
		uint32_t e_ = static_cast<uint32_t>(expected);                     \
		if (a_ != e_) {                                                    \
			++g_failed;                                                    \
			std::printf("FAIL %s:%d  %s = 0x%08X, expected 0x%08X\n",      \
				__FILE__, __LINE__, #actual, a_, e_);                      \
		}                                                                  \
	} while (0)

static uint32_t be24(const uint8_t* p) {
	return (static_cast<uint32_t>(p[0]) << 16) |
	       (static_cast<uint32_t>(p[1]) << 8) |
	       static_cast<uint32_t>(p[2]);
}

// ---------------------------------------------------------------------------
// Byte-order primitives
// ---------------------------------------------------------------------------
static void testByteOrder() {
	uint8_t buf[4] = {};

	writeBe16(0x1234, buf);
	CHECK_EQ_U32(buf[0], 0x12);
	CHECK_EQ_U32(buf[1], 0x34);
	CHECK_EQ_U32(readBe16(buf), 0x1234);

	writeBe24(0xAABBCC, buf);
	CHECK_EQ_U32(be24(buf), 0xAABBCC);

	writeBe32(static_cast<int32_t>(0x11223344), buf);
	CHECK_EQ_U32(readBe32(buf), 0x11223344);

	writeBe32(-1, buf); // two's complement 0xFFFFFFFF
	CHECK_EQ_U32(readBe32(buf), 0xFFFFFFFF);
}

// ---------------------------------------------------------------------------
// RaceChrono -> device filter command parsing
// ---------------------------------------------------------------------------
static void testParseFilterRequest() {
	RcFilterRequest req{};

	// DenyAll: exactly 1 byte, command 0.
	CHECK(parseFilterRequest(std::string("\x00", 1), req));
	CHECK(req.command == RcFilterCommand::DenyAll);

	// AllowAll: 3 bytes, big-endian interval. 100 ms = 0x0064.
	CHECK(parseFilterRequest(std::string("\x01\x00\x64", 3), req));
	CHECK(req.command == RcFilterCommand::AllowAll);
	CHECK_EQ_U32(req.intervalMs, 100);

	// AllowOnePid: 7 bytes, interval 2560 ms (0x0A00), pid 25 (0x00000019).
	CHECK(parseFilterRequest(std::string("\x02\x0A\x00\x00\x00\x00\x19", 7), req));
	CHECK(req.command == RcFilterCommand::AllowOnePid);
	CHECK_EQ_U32(req.intervalMs, 2560);
	CHECK_EQ_U32(req.pid, 25);

	// Malformed inputs must be rejected, never crash.
	CHECK(!parseFilterRequest(std::string(), req));          // empty
	CHECK(!parseFilterRequest(std::string("\x01\x00", 2), req));    // short allow-all
	CHECK(!parseFilterRequest(std::string("\x02\x01", 2), req));    // short allow-one
	CHECK(!parseFilterRequest(std::string("\x03", 1), req));        // unknown command
}

// ---------------------------------------------------------------------------
// gps_helper: field encoders (hand-computed expectations)
// ---------------------------------------------------------------------------
static void testGpsEncoders() {
	// Speed: fine mode 0.01 km/h. 123.456789 * 100 = 12345.6789 -> 12346 = 0x303A.
	CHECK_EQ_U32(encodeRcGpsSpeed(123.456789), 0x303A);
	// 700 km/h overflows fine mode (70000 > 32767): coarse 0.1 km/h, MSB set.
	// 700*10 = 7000 = 0x1B58 | 0x8000 = 0x9B58.
	CHECK_EQ_U32(encodeRcGpsSpeed(700.0), 0x9B58);
	CHECK_EQ_U32(encodeRcGpsSpeed(-1.0), 0xFFFF); // negative -> invalid

	// Altitude: fine mode (m + 500) * 0.1... 12.345 -> (512.345)*10 -> 5123 = 0x1403.
	CHECK_EQ_U32(encodeRcGpsAltitude(12.345), 0x1403);
	// 10000 m: shifted 10500, fine 105000 overflows; coarse 10500 = 0x2904 | 0x8000.
	CHECK_EQ_U32(encodeRcGpsAltitude(10000.0), 0xA904);
	CHECK_EQ_U32(encodeRcGpsAltitude(-600.0), 0xFFFF); // out of range -> invalid

	// Bearing: deg*100, normalized to [0,360). -5 -> 355 -> 35500 = 0x8AAC.
	CHECK_EQ_U32(encodeRcGpsBearing(123.456), 12346);
	CHECK_EQ_U32(encodeRcGpsBearing(-5.0), 35500);

	// DOP: dop*10, saturating at 0xFE.
	CHECK_EQ_U32(encodeRcGpsDop(1.64f), 16);
	CHECK_EQ_U32(encodeRcGpsDop(30.0f), 0xFE);
	CHECK_EQ_U32(encodeRcGpsDop(-1.0f), 0xFF);

	// Fix quality compression (2 bits).
	CHECK_EQ_U32(encodeRcFixQuality(TinyGPSLocation::Quality::Invalid), 0);
	CHECK_EQ_U32(encodeRcFixQuality(TinyGPSLocation::Quality::GPS), 2);
	CHECK_EQ_U32(encodeRcFixQuality(TinyGPSLocation::Quality::DGPS), 3);
	CHECK_EQ_U32(encodeRcFixQuality(TinyGPSLocation::Quality::RTK), 3);
	CHECK_EQ_U32(encodeRcFixQuality(TinyGPSLocation::Quality::Simulated), 0);
}

// ---------------------------------------------------------------------------
// 13-byte CAN payload: [pid LE 4B][data 8B][reserved 0]
// ---------------------------------------------------------------------------
static void testCanPayload() {
	const uint8_t frame[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
	uint8_t out[13] = {};

	buildRcCanMainPayload(0x18FF50A5, frame, out);

	CHECK_EQ_U32(out[0], 0xA5); // little-endian PID
	CHECK_EQ_U32(out[1], 0x50);
	CHECK_EQ_U32(out[2], 0xFF);
	CHECK_EQ_U32(out[3], 0x18);
	CHECK_EQ_U32(out[4], 0x11);
	CHECK_EQ_U32(out[11], 0x88);
	CHECK_EQ_U32(out[12], 0x00); // reserved
}

// ---------------------------------------------------------------------------
// 20-byte GPS main payload (valid snapshot, hand-computed)
// ---------------------------------------------------------------------------
static void testGpsMainPayloadValid() {
	GpsCache gps{};
	gps.timeValid = true;
	gps.minute = 30;
	gps.second = 15;
	gps.milliseconds = 500;
	gps.locationValid = true;
	gps.fixQuality = TinyGPSLocation::Quality::GPS;
	gps.satellitesValid = true;
	gps.satellites = 9;
	gps.latitudeDeg = 1.0;
	gps.longitudeDeg = -1.0;
	gps.altitudeValid = true;
	gps.altitudeMeters = 12.345;
	gps.speedValid = true;
	gps.speedKmh = 123.456789;
	gps.courseValid = true;
	gps.courseDeg = 123.456;
	gps.hdopValid = true;
	gps.hdop = 1.6f;
	gps.vdopValid = true;
	gps.vdop = 2.2f;

	uint8_t out[20] = {};
	buildRcGpsMainPayload(gps, 5 /*syncBits*/, out);

	// timeFromHour = 30*30000 + 15*500 + 500/2 = 907750 = 0xDD9E6
	// field = (5 << 21) | 0xDD9E6 = 0xADD9E6 -> BE bytes AD D9 E6
	CHECK_EQ_U32(out[0], 0xAD);
	CHECK_EQ_U32(out[1], 0xD9);
	CHECK_EQ_U32(out[2], 0xE6);

	// byte3 = (quality 2 << 6) | satellites 9 = 0x89
	CHECK_EQ_U32(out[3], 0x89);

	// lat 1.0 deg -> 10,000,000 = 0x00989680 (BE)
	CHECK_EQ_U32(out[4], 0x00);
	CHECK_EQ_U32(out[5], 0x98);
	CHECK_EQ_U32(out[6], 0x96);
	CHECK_EQ_U32(out[7], 0x80);

	// lon -1.0 deg -> -10,000,000 = 0xFF676980 (BE, two's complement)
	CHECK_EQ_U32(out[8], 0xFF);
	CHECK_EQ_U32(out[9], 0x67);
	CHECK_EQ_U32(out[10], 0x69);
	CHECK_EQ_U32(out[11], 0x80);

	// altitude 12.345 m -> 0x1403
	CHECK_EQ_U32(out[12], 0x14);
	CHECK_EQ_U32(out[13], 0x03);

	// speed 123.456789 km/h -> 0x303A
	CHECK_EQ_U32(out[14], 0x30);
	CHECK_EQ_U32(out[15], 0x3A);

	// bearing 123.456 deg -> 12346 = 0x303A
	CHECK_EQ_U32(out[16], 0x30);
	CHECK_EQ_U32(out[17], 0x3A);

	// hdop 1.6 -> 0x10, vdop 2.2 -> 0x16
	CHECK_EQ_U32(out[18], 0x10);
	CHECK_EQ_U32(out[19], 0x16);
}

// ---------------------------------------------------------------------------
// 20-byte GPS main payload (nothing valid -> protocol invalid sentinels)
// ---------------------------------------------------------------------------
static void testGpsMainPayloadInvalid() {
	GpsCache gps{}; // every *Valid flag false
	uint8_t out[20] = {};

	buildRcGpsMainPayload(gps, 0, out);

	CHECK_EQ_U32(out[0], 0x00); // time field: sync 0 + time 0
	CHECK_EQ_U32(out[1], 0x00);
	CHECK_EQ_U32(out[2], 0x00);
	CHECK_EQ_U32(out[3], 0x3F); // satellites invalid sentinel, quality 0

	// lat/lon invalid: 0x7FFFFFFF
	CHECK_EQ_U32(out[4], 0x7F);
	CHECK_EQ_U32(out[7], 0xFF);
	CHECK_EQ_U32(out[8], 0x7F);
	CHECK_EQ_U32(out[11], 0xFF);

	// altitude/speed/bearing invalid: 0xFFFF
	CHECK_EQ_U32(out[12], 0xFF);
	CHECK_EQ_U32(out[13], 0xFF);
	CHECK_EQ_U32(out[14], 0xFF);
	CHECK_EQ_U32(out[15], 0xFF);
	CHECK_EQ_U32(out[16], 0xFF);
	CHECK_EQ_U32(out[17], 0xFF);

	// hdop/vdop invalid: 0xFF
	CHECK_EQ_U32(out[18], 0xFF);
	CHECK_EQ_U32(out[19], 0xFF);
}

// ---------------------------------------------------------------------------
// 3-byte GPS time payload: ((y-2000)*8928 + (m-1)*744 + (d-1)*24 + h) in 21 bits
// ---------------------------------------------------------------------------
static void testGpsTimePayload() {
	GpsCache gps{};
	gps.dateValid = true;
	gps.timeValid = true;
	gps.year = 2026;
	gps.month = 12;
	gps.day = 2;
	gps.hour = 15;

	uint8_t out[3] = {};
	buildRcGpsTimePayload(gps, 2 /*syncBits*/, out);

	// 26*8928 + 11*744 + 1*24 + 15 = 240351 = 0x3AADF
	// field = (2 << 21) | 0x3AADF = 0x43AADF -> BE bytes 43 AA DF
	CHECK_EQ_U32(out[0], 0x43);
	CHECK_EQ_U32(out[1], 0xAA);
	CHECK_EQ_U32(out[2], 0xDF);

	// Invalid date -> only the sync field survives.
	GpsCache bad{};
	uint8_t out2[3] = {};
	buildRcGpsTimePayload(bad, 7, out2);
	CHECK_EQ_U32(be24(out2), static_cast<uint32_t>(7) << 21);
}

int main() {
	testByteOrder();
	testParseFilterRequest();
	testGpsEncoders();
	testCanPayload();
	testGpsMainPayloadValid();
	testGpsMainPayloadInvalid();
	testGpsTimePayload();

	if (g_failed == 0) {
		std::printf("ALL %d TESTS PASSED\n", g_total);
		return 0;
	}
	std::printf("%d/%d TESTS FAILED\n", g_failed, g_total);
	return 1;
}
