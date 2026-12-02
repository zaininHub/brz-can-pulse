/* alarm_sound.cpp — 主板蜂鸣实现：ESP32-S3 I2S 外设 → MAX98357 功放 → 3W 喇叭。
 *
 * 发声原理：不接喇叭线也不模拟——直接往 I2S 总线写 16bit 正弦波采样，
 * MAX98357 把数字信号放大成声音。音调频率 = 每个采样周期的相位推进速度。
 *
 * 报警音型（方案书 §4.3）：
 *   WARN（黄）：2kHz 两短鸣 × 2 轮（约 1.2s）——「留意一下」
 *   CRIT（红）：2.4kHz 急促连鸣持续 3s ——「立即收油」
 * 非阻塞：专用任务等通知（xTaskNotify），播放期间不影响其他任务。
 *
 * ⚠ 硬件依赖说明：本文件用 arduino-esp32 3.x 的 <ESP_I2S.h>（I2SClass）。
 *   若你的板包版本 API 签名不同（begin 参数顺序等），编译报错时对照
 *   装好的板包里 ESP_I2S.h 修正——只有这一个文件可能需要动。
 */
#include <Arduino.h>
#include "alarm_sound.h"
#include "alarm_config.h"

#if ENABLE_ALARM_SOUND

#include <math.h>
#include "telemetry_proto.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <ESP_I2S.h>

namespace {

I2SClass s_i2s;
TaskHandle_t s_task = nullptr;

// 正弦查找表：64 点一格周期，播放时按音调频率跳步取值（省 CPU）。
int16_t s_lut[64];

// 把一段正弦写进 I2S（阻塞，单段最长 150ms，任务内可接受）。
// 立体声双声道写同值：MAX98357 默认播 (L+R)/2，单双声道接法都出声。
void playTone(uint16_t freqHz, uint32_t durationMs) {
	const uint32_t kStereoChunk = 128; // 每批 128 个采样点（256 个 int16）
	int16_t buf[kStereoChunk * 2];
	const uint32_t totalSamples = (static_cast<uint32_t>(ALARM_SOUND_SAMPLE_HZ) * durationMs) / 1000;
	uint32_t emitted = 0;
	while (emitted < totalSamples) {
		uint32_t chunk = totalSamples - emitted;
		if (chunk > kStereoChunk) chunk = kStereoChunk;
		for (uint32_t j = 0; j < chunk; ++j) {
			// 相位 = 已放采样数 × 音调周期格数 ÷ 采样率，对 64 取模落到查找表。
			const uint32_t phase = (((emitted + j) * static_cast<uint32_t>(freqHz) * 64ULL) / ALARM_SOUND_SAMPLE_HZ) % 64;
			const int16_t v = s_lut[phase];
			buf[2 * j] = v;
			buf[2 * j + 1] = v;
		}
		s_i2s.write(reinterpret_cast<uint8_t*>(buf), chunk * 4); // 16bit×2ch = 4 字节/采样
		emitted += chunk;
	}
}

void soundTask(void* /*pvParameters*/) {
	for (;;) {
		// 睡死等通知：value = 报警级别（telemetry_proto::LEVEL_WARN / LEVEL_CRIT）。
		uint32_t level = 0;
		if (xTaskNotifyWait(0, 0xFFFFFFFF, &level, portMAX_DELAY) != pdTRUE) continue;

		const uint32_t t0 = millis();
		if (level == telemetry_proto::LEVEL_CRIT) {
			// CRIT：急促连鸣 3 秒（120ms 响 / 80ms 停循环）。
			while (millis() - t0 < 3000) {
				const uint32_t remain = 3000 - (millis() - t0);
				playTone(ALARM_CRIT_FREQ_HZ, remain < ALARM_CRIT_BEEP_ON_MS ? remain : ALARM_CRIT_BEEP_ON_MS);
				if (millis() - t0 >= 3000) break;
				const uint32_t gap = 3000 - (millis() - t0);
				if (gap >= ALARM_CRIT_BEEP_OFF_MS) delay(ALARM_CRIT_BEEP_OFF_MS);
				else break;
			}
		} else if (level == telemetry_proto::LEVEL_WARN) {
			// WARN：两短鸣 × 2 轮（150 响 / 150 停 / 150 响 / 450 停）。
			for (int round = 0; round < 2; ++round) {
				playTone(ALARM_WARN_FREQ_HZ, ALARM_WARN_BEEP_ON_MS);
				delay(ALARM_WARN_BEEP_OFF_MS);
				playTone(ALARM_WARN_FREQ_HZ, ALARM_WARN_BEEP_ON_MS);
				delay(450); // 轮与轮之间的长停顿，听感上是「两组」
			}
		}
	}
}

} // namespace

void startAlarmSoundTask(int xCoreID) {
	for (int i = 0; i < 64; ++i) {
		// 振幅 12000/32767：足够响又不削顶。
		s_lut[i] = static_cast<int16_t>(sinf(2.0f * static_cast<float>(M_PI) * i / 64.0f) * 12000.0f);
	}
	s_i2s.setPins(ALARM_SOUND_I2S_BCLK_PIN, ALARM_SOUND_I2S_LRC_PIN, ALARM_SOUND_I2S_DOUT_PIN);
	if (!s_i2s.begin(I2S_MODE_STD, ALARM_SOUND_SAMPLE_HZ, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO)) {
		// I2S 起不来（引脚被占/外设异常）只蜂鸣失效，不影响报警判定与屏显。
		return;
	}
	xTaskCreatePinnedToCore(soundTask, "Alarm_Snd", 4096, nullptr, PRIO_ALARM_SOUND_TASK, &s_task, xCoreID);
}

void alarmSoundTrigger(uint8_t level) {
	if (s_task != nullptr) {
		xTaskNotify(s_task, level, eSetValueWithOverwrite);
	}
}

#else // !ENABLE_ALARM_SOUND：整模块编译为空

void startAlarmSoundTask(int /*xCoreID*/) {}
void alarmSoundTrigger(uint8_t /*level*/) {}

#endif // ENABLE_ALARM_SOUND
