#pragma once
#include <driver/twai.h>

// Waveshare ESP32-S3-RS485-CAN board.
// On-board isolated CAN transceiver wired to the ESP32-S3 TWAI controller:
//   TWAI TX -> GPIO15, TWAI RX -> GPIO16.
// Initialized in LISTEN_ONLY mode: the device only receives frames and can
// never disturb the vehicle bus (no ACKs, no transmissions, no error frames).
bool initCanBus();
