#pragma once
#include <Arduino.h>
#include <TinyGPSPlus.h>
#include <HardwareSerial.h>

// LC76G GPS module (Waveshare LC76G GPS Module).
// UART1 on the ESP32-S3-RS485-CAN mainboard, wired over the SH1.0 4-pin port:
//   GPIO1 (SH1.0 pin TX)  -> LC76G UART RX  (we transmit commands to the module)
//   GPIO2 (SH1.0 pin RX)  -> LC76G UART TX  (we receive NMEA from the module)
// See docs/wiring or README "接线" for the pin-by-pin table.
static constexpr gpio_num_t GPS_TX_PIN = GPIO_NUM_1; // ESP32-S3 output -> LC76G RX
static constexpr gpio_num_t GPS_RX_PIN = GPIO_NUM_2; // ESP32-S3 input  <- LC76G TX

// The LC76G ships with its UART factory-configured at 115200 8N1, so unlike
// the old SkyTraq-based ASL bolt-on there is no baud-switch dance at startup.
static constexpr uint32_t GPS_BAUD_RATE = 115200;

// LC76G maximum update rate is 10 Hz (the old bolt-on did 50 Hz).
static constexpr uint32_t GPS_UPDATE_RATE_HZ = 10;

extern HardwareSerial g_gpsSerial;
extern TinyGPSPlus g_gps;
// Vertical DOP from the combined GNGSA sentence, field 17 (all-constellation
// receivers emit GNGSA instead of GPGSA).
extern TinyGPSCustom g_vdop;

bool initGps();
