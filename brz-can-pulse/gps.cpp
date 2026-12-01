#include "gps.h"

#include <cstdio>
#include <esp_log.h>

static const char *TAG = "gps";

HardwareSerial g_gpsSerial(1);
TinyGPSPlus g_gps;

// VDOP lives in field 17 (1-based) of the GNGSA sentence.
// All-constellation Quectel modules use the "GN" talker instead of "GP";
// TinyGPSPlus natively accepts GNGGA/GNRMC, custom fields must match exactly.
TinyGPSCustom g_vdop(g_gps, "GNGSA", 17);

/**
 * @brief Compute the NMEA checksum of a command body (text between '$' and '*').
 *
 * The checksum is the XOR of every character in the body.
 */
static uint8_t nmeaChecksum(const char* body) {
	uint8_t checksum = 0;
	while (*body != '\0') {
		checksum ^= static_cast<uint8_t>(*body++);
	}
	return checksum;
}

/**
 * @brief Send a $PAIR... configuration command with a computed checksum.
 *
 * The body is passed without the leading '$' and trailing "*XX", e.g.
 * "PAIR050,100". The checksum is computed at runtime so the commands stay
 * in sync with the source instead of relying on hand-computed constants.
 */
static void sendPairCommand(const char* body) {
	char command[64];
	snprintf(command, sizeof(command), "$%s*%02X\r\n", body, nmeaChecksum(body));
	g_gpsSerial.write(command);
	g_gpsSerial.flush();
	ESP_LOGI(TAG, "GPS command: %s", command);
}

/**
 * @brief Initialize the LC76G GPS module.
 *
 * - Opens UART1 at 115200 8N1 on GPIO1/2 (factory default baud, no switching).
 * - Enables GPS + GLONASS + Galileo + BeiDou + QZSS ($PAIR066).
 * - Sets the update rate to 10 Hz ($PAIR050,100).
 *
 * The LC76G forgets both settings when power is removed, so they are re-sent
 * on every boot. At 10 Hz the position/speed fields (GGA/RMC) update every
 * 100 ms; auxiliary sentences (GSA/GSV/VTG...) stay at 1 Hz, which is plenty
 * for the VDOP field and keeps the UART bandwidth comfortable.
 *
 * @return true when the serial port opened successfully.
 */
bool initGps() {
	g_gpsSerial.begin(GPS_BAUD_RATE, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
	delay(100);

	// Constellations: GPS, GLONASS, Galileo, BeiDou, QZSS on; NavIC off.
	sendPairCommand("PAIR066,1,1,1,1,1,0");
	delay(50);

	// 100 ms update interval = 10 Hz.
	sendPairCommand("PAIR050,100");
	delay(50);

	ESP_LOGI(TAG, "LC76G GPS ready (115200 baud, %u Hz)", GPS_UPDATE_RATE_HZ);
	return true;
}
