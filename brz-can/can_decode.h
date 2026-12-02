/* can_decode.h — 车辆 CAN 帧的解码公式（FA24/ZD8 车身 CAN）。
 *
 * 公式权威来源：docs/ZD8.rcz（上游作者 DinoLeung 从 2022 BRZ 实车导出的
 * RaceChrono PID 配置）内 vehicleProfile.json 的 equation 字段。本文件把
 * RaceChrono 的位运算记号翻译成 C 代码，翻译规则：
 *   - RaceChrono 字节编号 A=第 1 字节（数组下标 0），B=第 2 字节……
 *   - bitsToUIntLe(raw, bit, n) = 从 bit 位起取 n 位、LSB 在前的无符号数；
 *     bit16（字节 C 的最低位）起取 14 位 == (data[2] | ((data[3]&0x3F)<<8))。
 *
 * ⚠ 上车核对项：车速通道上限 = 8191 × 0.015694 ≈ 128.5 km/h（13 位位宽决定），
 *   高速赛段若触顶请改用 GPS 车速（telemetry_link.cpp 已按 GPS 优先实现）。
 */
#pragma once
#include <stdint.h>

// 0x345 @10Hz：水温 = 字节 D - 40（℃）
inline int16_t decodeWaterTempC(const uint8_t* d) {
	return static_cast<int16_t>(static_cast<int>(d[3]) - 40);
}
// 0x345 @10Hz：机油温度 = 字节 E - 40（℃）
inline int16_t decodeOilTempC(const uint8_t* d) {
	return static_cast<int16_t>(static_cast<int>(d[4]) - 40);
}
// 0x40 @100Hz：转速 = bit16 起 14 位（rpm 原值，上限 16383）
inline uint16_t decodeRpm(const uint8_t* d) {
	return static_cast<uint16_t>(d[2] | ((d[3] & 0x3F) << 8));
}
// 0x40 @100Hz：油门开度 = 字节 E / 2.55（%）
inline uint8_t decodeThrottlePct(const uint8_t* d) {
	return static_cast<uint8_t>((static_cast<uint16_t>(d[4]) * 100) / 255);
}
// 0x139 @50Hz：车速原始 13 位；×0.015694 = km/h（见文件头 ⚠）
inline uint16_t decodeSpeedRaw13(const uint8_t* d) {
	return static_cast<uint16_t>(d[2] | ((d[3] & 0x1F) << 8));
}
inline uint16_t decodeSpeedKmh(const uint8_t* d) {
	return static_cast<uint16_t>(decodeSpeedRaw13(d) * 0.015694f + 0.5f);
}
// 0x139 @50Hz：制动总泵压力 = 字节 F × 128（kPa）
inline uint16_t decodeBrakeKpa(const uint8_t* d) {
	return static_cast<uint16_t>(static_cast<uint16_t>(d[5]) * 128);
}
// 0x241 @10Hz：挡位 = bit35 起 3 位（0=空挡，1~6）
inline uint8_t decodeGear(const uint8_t* d) {
	return static_cast<uint8_t>((d[4] >> 3) & 0x07);
}
