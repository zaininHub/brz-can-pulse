#include "oil_sensor.h"

#if ENABLE_OIL_SENSOR

// ============================================================================
// 外接机油压力 / 温度传感器 —— 数值模型移植自 DinoLeung/can-pulse (GPL-3.0)
//   上游文件：src/sensor_tasks.cpp、lib/sensor_math（PST-F1 子板标定参数）
//
// 与上游的两处差异（都有意为之）：
//  1. 上游把传感器帧经 MCP2515 发到物理 CAN2（writeCan2）；本板没有 CAN2，
//     改为 updateCanFrameCache() 注入本地帧缓存，走同一条 BLE 通道。
//  2. 上游按大端打包 16 位值；RaceChrono 自定义通道公式写小端
//     （bytesToIntLe/bytesToUIntLe）更顺手也更不易错，故这里改小端打包，
//     对应公式见 README《可选：外接机油压力 / 温度传感器》。
// ============================================================================

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>

#include "can_frame_cache.h"

// ---- 标定常量（与上游 lib/sensor_math 完全一致，对应 Bosch PST-F1 子板）----

// 压力通道：传感器输出 0.5V@0bar → 4.5V@10bar（线性），板上经 5.6k(上)/10k(下)
// 电阻分压后进 ADC。DIVIDER_RATIO = 10/(5.6+10)。
constexpr float VREF = 3.3f;
constexpr float ADC_MAX = 4095.0f; // 12 位 ADC
constexpr float DIVIDER_RATIO = 10.0f / (5.6f + 10.0f);
constexpr float OFFSET_VOLTAGE = 0.5f;
constexpr float FULL_SCALE_VOLTAGE = 4.5f;
constexpr float SENSITIVITY = 10.0f / (FULL_SCALE_VOLTAGE - OFFSET_VOLTAGE); // bar / V
constexpr float PSI_PER_BAR = 14.5038f;

// 温度通道：NTC 传感器下端接地，6.8k 电阻上拉至 3.3V。
// Steinhart-Hart 系数对应 PST-F1 的 NTC（44kΩ@-40℃ → 58Ω@150℃）。
constexpr float NTC_R_TOP = 6800.0f;
constexpr float SH_A = 0.0012885499f;
constexpr float SH_B = 2.6171841707e-04f;
constexpr float SH_C = 1.6110455605e-07f;

// ---- 采样 / 发送节奏（与上游一致：40Hz 采样，20Hz 上报）----
constexpr TickType_t SAMPLE_PERIOD_TICKS = pdMS_TO_TICKS(25);
constexpr TickType_t TRANSMIT_PERIOD_TICKS = pdMS_TO_TICKS(50);

// ADC 读数无效时上报的哨兵值：INT16_MAX × 0.1 = 3276.7，
// 在 RaceChrono 里会显示为一个明显异常值（方便发现断线/未接传感器），
// 而不是一个看似合理的 0。
constexpr int16_t INVALID_SENTINEL = INT16_MAX;

// 采样任务与上报任务之间的共享值（0.1 单位定标；上游同名变量语义）
static volatile int16_t g_oilPressurePsi10 = INVALID_SENTINEL;
static volatile int16_t g_oilTempC10 = INVALID_SENTINEL;

static void sampleOilSensorTask(void*);
static void transmitOilSensorTask(void*);

void startOilSensorTasks() {
	// 优先级 3：低于 CAN 收发(5)/GPS(6)，传感器数据不需要抢占总线任务
	xTaskCreatePinnedToCore(sampleOilSensorTask, "Oil_Sample", 3072, NULL, 3, NULL, 0);
	xTaskCreatePinnedToCore(transmitOilSensorTask, "Oil_Tx", 3072, NULL, 3, NULL, 0);
}

static int16_t readPressurePsi10() {
	uint32_t adc = analogRead(OIL_PRESSURE_PIN);
	if (adc == 0 || adc >= ADC_MAX) {
		// 悬空 / 对地短路 / 超量程 —— 上报哨兵值而不是换算出假的 0 bar
		return INVALID_SENTINEL;
	}
	const float vAdc = (float)adc * (VREF / ADC_MAX);
	const float vSensor = vAdc / DIVIDER_RATIO; // 还原分压前的传感器输出
	const float bar = (vSensor - OFFSET_VOLTAGE) * SENSITIVITY;
	const float psi = bar * PSI_PER_BAR;
	return (int16_t)roundf(psi * 10.0f);
}

static int16_t readTemperatureC10() {
	uint32_t adc = analogRead(OIL_TEMPERATURE_PIN);
	if (adc == 0 || adc >= ADC_MAX) {
		return INVALID_SENTINEL;
	}
	const float vAdc = (float)adc * (VREF / ADC_MAX);
	// NTC 在下端、6.8k 上拉在顶端：rNtc = R_TOP * vAdc / (VREF - vAdc)
	const float rNtc = NTC_R_TOP * (vAdc / (VREF - vAdc));
	const float lnR = logf(rNtc);
	const float invT = SH_A + SH_B * lnR + SH_C * lnR * lnR * lnR;
	const float tempC = (1.0f / invT) - 273.15f;
	return (int16_t)roundf(tempC * 10.0f);
}

static void sampleOilSensorTask(void* pvParameters) {
	(void)pvParameters;
	analogReadResolution(12);
	analogSetPinAttenuation(OIL_PRESSURE_PIN, ADC_11db);
	analogSetPinAttenuation(OIL_TEMPERATURE_PIN, ADC_11db);

	while (true) {
		g_oilPressurePsi10 = readPressurePsi10();
		g_oilTempC10 = readTemperatureC10();
		vTaskDelay(SAMPLE_PERIOD_TICKS);
	}
}

static void transmitOilSensorTask(void* pvParameters) {
	(void)pvParameters;
	uint8_t data[4] = {0};

	while (true) {
		// 小端打包（注意：上游是大端；此处与 README 里的 RaceChrono 公式配套）
		const int16_t psi10 = g_oilPressurePsi10;
		const int16_t tempC10 = g_oilTempC10;
		data[0] = (uint8_t)(psi10 & 0xFF);
		data[1] = (uint8_t)((uint16_t)psi10 >> 8);
		data[2] = (uint8_t)(tempC10 & 0xFF);
		data[3] = (uint8_t)((uint16_t)tempC10 >> 8);

		updateCanFrameCache(OIL_SENSOR_CAN_ID, /*isExtended=*/false, /*dlc=*/4, data);
		vTaskDelay(TRANSMIT_PERIOD_TICKS);
	}
}

#endif // ENABLE_OIL_SENSOR
