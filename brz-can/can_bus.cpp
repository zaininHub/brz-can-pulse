#include "can_bus.h"
#include "esp_log.h"

static const char *TAG = "can_bus";

// Waveshare ESP32-S3-RS485-CAN: on-board SN65HVD230-style isolated transceiver
// routes the ESP32-S3 TWAI controller to the CAN screw terminal (H/L).
// Confirmed against the vendor GPIO map: TXD2 = GPIO15 (TWAI TX), RXD2 = GPIO16 (TWAI RX).
static constexpr gpio_num_t CAN_TX_PIN = GPIO_NUM_15;
static constexpr gpio_num_t CAN_RX_PIN = GPIO_NUM_16;

// 2022+ Toyota GR86 / Subaru BRZ (ZN8/ZD8) vehicle buses run at 500 kbit/s.
static constexpr uint32_t CAN_BITRATE = 500000;

bool initCanBus() {
	twai_general_config_t generalConfig = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX_PIN, CAN_RX_PIN);
	// Listen-only: purely passive tap. The node never ACKs, transmits or
	// generates error frames, so it cannot corrupt the vehicle bus even if
	// the firmware crashes mid-frame.
	generalConfig.mode = TWAI_MODE_LISTEN_ONLY;
	generalConfig.rx_queue_len = 64;

	twai_timing_config_t timingConfig = TWAI_TIMING_CONFIG_500KBITS();

	// Accept every frame: filtering is done by RaceChrono through the BLE
	// filter characteristic (0x0002), not by the CAN controller.
	twai_filter_config_t filterConfig = TWAI_FILTER_CONFIG_ACCEPT_ALL();

	if (twai_driver_install(&generalConfig, &timingConfig, &filterConfig) != ESP_OK) {
		ESP_LOGE(TAG, "TWAI driver install failed");
		return false;
	}

	if (twai_start() != ESP_OK) {
		ESP_LOGE(TAG, "TWAI start failed");
		return false;
	}

	ESP_LOGI(TAG, "CAN ready (listen-only, 500 kbit/s, TX=%d RX=%d)", CAN_TX_PIN, CAN_RX_PIN);
	return true;
}
