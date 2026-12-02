/*
 * gps_helper.cpp — RaceChrono 数值编码的实现(声明见 gps_helper.h)
 *
 * 数据流角色：rc_ble_tasks.cpp 把 gps_cache.cpp 缓存的 GPS 数据打包进 BLE
 * 通知时，逐项调用本文件的 encodeRcXxx()，把浮点物理量压进协议规定的
 * 16 位/8 位整数。数据源头是 gps_tasks.cpp 从串口解析、gps_cache.cpp 缓存的
 * TinyGPSPlus 结果。
 *
 * 本文件用到的概念：
 * - 位压缩编码(RaceChrono DIY 协议)：16 位字段常用“最高位当精度开关、低 15
 *   位装数值”；装不下就降精度再装；0xFFFF/0xFF(全 1)约定为“无效值”。
 * - 十六进制字面量：0x7FFF=32767(低 15 位全 1)；0x8000=32768(仅最高位是 1)；
 *   0xFFFF=65535(16 位全 1)；0xFF=255(8 位全 1)。
 * - 异常值防护：std::isfinite(x) 判断 x 是否为正常数字(NaN“非数”与 ±∞ 都
 *   不算)——GPS 信号差时可能冒出无效值，编码前必须先挡掉。
 * - lround：浮点四舍五入取整(返回 long)；fmod：浮点取余。
 * - TinyGPS 的 Quality 枚举：来自 NMEA GGA 语句的定位质量字段(无效/普通
 *   GPS/DGPS/PPS/RTK/估算/手动/模拟…)；Fix(定位成功)=接收机已解算出位置，
 *   普通 3D 定位至少需 4 颗卫星。
 */
#include "gps_helper.h"

#include <cstdlib>
#include <TinyGPSPlus.h>

#include "gps.h"

/**
 * @brief 海拔(单位：米) → RaceChrono 的 16 位 GPS 海拔字段。
 *
 * 编码逻辑(先细后粗逐级退让)：
 * 1. 细精度 0.1m：把 (海拔+500)×10 四舍五入，若落在 0~0x7FFF(=32767，最高位
 *    保持 0)就直接存入；
 * 2. 粗精度 1m：把 (海拔+500) 四舍五入，若落在 0~0x7FFF 就存入并把最高位置
 *    1(|0x8000)，App 见最高位为 1 即知是粗精度；
 * 3. 仍装不下(或输入非数字)返回 0xFFFF=无效值(16 位全 1 的约定码)。
 * “+500” 是偏移量：让负海拔(如死海 -430m)也变成非负数，才能装进无符号位。
 *
 * @param meters 海拔，单位米(可为负)。
 * @return 16 位编码值；0xFFFF 表示无效。
 */
/**
 * @brief Encodes RaceChrono GPS altitude field.
 *
 * Uses the 0.1 m encoding when the value fits in the range [-500, 2776.7] meters
 * (0.1 m steps over the low 15 bits (0x7FFF) minus the 500 m offset; the top bit
 * marks the format, 0xFFFF stays reserved as the invalid marker).
 * Otherwise fall back to 1 m precision with (((meters + 500) & 0x7FFF) | 0x8000),
 * which covers [-500, 32267] m. Invalid value is 0xFFFF.
 */
uint16_t encodeRcGpsAltitude(double meters) {
	if (!std::isfinite(meters)) {
		return 0xFFFF;
		// NaN(非数)/±∞ 不是合法海拔，按无效处理。
	}

	const double shifted = meters + 500.0;
	// +500 是偏移量：让负海拔也变成非负数，才装得进无符号整数的低位。
	const long fineEncoded = lround(shifted * 10.0);
	// ×10：把 0.1m 精度变成整数(如 123.4m → 1234)。

	if (fineEncoded >= 0 && fineEncoded <= 0x7FFF) {
		return static_cast<uint16_t>(fineEncoded & 0x7FFF);
		// 最高位为 0：标记“0.1m 细精度”格式。
	}

	const long coarseEncoded = lround(shifted);
	if (coarseEncoded >= 0 && coarseEncoded <= 0x7FFF) {
		return static_cast<uint16_t>((coarseEncoded & 0x7FFF) | 0x8000);
		// |0x8000 把最高位置 1：标记“1m 粗精度”格式。
	}

	return 0xFFFF;
	// 超出量程只能标记为无效。
}

/**
 * @brief 速度(单位：km/h) → RaceChrono 的 16 位 GPS 速度字段。
 *
 * 编码逻辑：优先细精度 0.01km/h(速度×100 存入，最高位 0)；超过低 15 位
 * 量程就降为粗精度 0.1km/h(速度×10 存入并把最高位置 1)；负数/非数字/
 * 仍装不下则返回 0xFFFF(16 位全 1=无效)。
 *
 * @param kmh 速度，单位千米/小时(非负)。
 * @return 16 位编码值；0xFFFF 表示无效。
 */
/**
 * @brief Encodes RaceChrono GPS speed field from km/h.
 *
 * Uses the 0.01 km/h encoding when the value fits in range [0, 327.67] km/h
 * (0.01 km/h steps over the low 15 bits (0x7FFF); the top bit marks the format,
 * 0xFFFF stays reserved as the invalid marker), otherwise falls back to the
 * 0.1 km/h encoding with the top bit set, which covers [0, 3276.7] km/h.
 */
uint16_t encodeRcGpsSpeed(double kmh) {
	if (!std::isfinite(kmh) || kmh < 0.0) {
		return 0xFFFF;
		// 负速度或 NaN/∞ 按无效处理。
	}

	const long fineEncoded = lround(kmh * 100.0);
	// ×100：0.01km/h 分辨率变整数(如 234.56km/h → 23456)。
	if (fineEncoded >= 0 && fineEncoded <= 0x7FFF) {
		return static_cast<uint16_t>(fineEncoded & 0x7FFF);
		// 最高位为 0：标记“0.01km/h 细精度”格式。
	}

	const long coarseEncoded = lround(kmh * 10.0);
	if (coarseEncoded >= 0 && coarseEncoded <= 0x7FFF) {
		return static_cast<uint16_t>((coarseEncoded & 0x7FFF) | 0x8000);
		// 最高位为 1：标记“0.1km/h 粗精度”格式。
	}

	return 0xFFFF;
}

/**
 * @brief 航向(单位：度) → RaceChrono 的 16 位 GPS 航向字段。
 *
 * 编码逻辑：先把角度归一化到 [0,360)，再 ×100 存储(分辨率 0.01°，最大
 * 35999，这个字段直接用满 16 位数值区，不需要最高位当精度开关)。
 *
 * @param degrees 航向角，单位度；正北 0°、顺时针增大(东=90°)，可为任意大小/负值。
 * @return 16 位编码值(度×100)；0xFFFF 表示无效。
 */
/**
 * @brief Encodes RaceChrono GPS bearing field from degrees.
 *
 * Normalizes the input into the range [0, 360) and encodes it as
 * degrees * 100. Invalid value is 0xFFFF.
 */
uint16_t encodeRcGpsBearing(double degrees) {
	if (!std::isfinite(degrees)) {
		return 0xFFFF;
	}

	double bearing = std::fmod(degrees, 360.0);
	// fmod=浮点取余：把任意角度折回一圈以内(如 450° → 90°)。
	if (bearing < 0.0) {
		bearing += 360.0;
	}
	// 取余可能得到负值(如 -90°)，+360° 折回正区间(→ 270°)。

	return static_cast<uint16_t>(lround(bearing * 100.0));
	// ×100：以 0.01° 分辨率存入 16 位。
}

/**
 * @brief DOP 精度因子(无量纲) → RaceChrono 的 8 位 HDOP/VDOP 字段。
 *
 * 编码逻辑：数值×10 存入(分辨率 0.1)，上限 0xFE(=254，即 DOP 25.4)，
 * 超出一律截到 0xFE；0xFF(8 位全 1)保留为“无效值”。
 * DOP(Dilution of Precision，精度因子)：卫星几何分布对测距误差的放大倍数，
 * 越小越准；HDOP 看水平、VDOP 看垂直。经验值：<1 理想，>20 基本不可用。
 *
 * @param dop DOP 值(HDOP 水平或 VDOP 垂直精度因子)，无量纲、非负。
 * @return 8 位编码值(dop×10，封顶 0xFE)；0xFF 表示无效。
 */
/**
 * @brief Encodes a DOP value for the 8-bit RaceChrono GPS HDOP/VDOP fields.
 *
 * Encodes the value as dop * 10. The maximum valid encoded value is 0xFE,
 * while 0xFF is reserved as the invalid sentinel.
 */
uint8_t encodeRcGpsDop(float dop) {
	if (!std::isfinite(dop) || dop < 0.0f) {
		return 0xFF;
		// 负值或 NaN/∞ 按无效处理。
	}

	int encoded = static_cast<int>(lround(dop * 10.0f));
	if (encoded > 0xFE) {
		encoded = 0xFE;
		// 超过 25.4 一律截到 0xFE，把 0xFF 留给“无效”标记。
	}

	return static_cast<uint8_t>(encoded);
}

/**
 * @brief 把 TinyGPS 的定位质量枚举压缩映射到 RaceChrono 的 2 位定位质量字段。
 *
 * RaceChrono 的 GPS 主数据包只给定位质量 2 位(取值 0~3)：0=无效/未定位、
 * 1=GPS 2D、2=GPS 3D、3=DGPS 级。TinyGPS 从 NMEA GGA 语句读出的质量枚举
 * 更细(DGPS/PPS/RTK/FloatRTK/估算/手动/模拟…)，本函数就近压缩：
 * Invalid→0；GPS→2；DGPS/PPS/RTK/FloatRTK→3；Estimated/Manual/Simulated→0。
 * TinyGPS 无法区分普通 2D 与 3D 定位，所以普通 GPS 一律映射为 3D 码(2)。
 * 背景：Fix=接收机成功解算出位置的状态；普通 3D 定位至少需要 4 颗可见卫星。
 *
 * @param q TinyGPS 定位质量枚举值。
 * @return 0~3 的 RaceChrono 定位质量码。
 */
/**
 * @brief Maps TinyGPS fix quality values into the 2-bit RaceChrono fix quality field.
 *
 * RaceChrono only provides 2 bits for fix quality in the GPS main payload:
 * - 0: invalid / no fix
 * - 1: GPS fix (2D)
 * - 2: GPS fix (3D)
 * - 3: DGPS-class fix
 *
 * TinyGPS exposes a broader NMEA-derived quality enum, so this helper compresses
 * those source values into the closest RaceChrono representation:
 * - Invalid -> 0
 * - GPS -> 2
 * - DGPS, PPS, RTK, FloatRTK -> 3
 * - Estimated, Manual, Simulated -> 0
 *
 * TinyGPS does not provide enough information here to distinguish ordinary 2D
 * GPS from ordinary 3D GPS, so the plain GPS quality is mapped to the 3D code.
 *
 * @param q TinyGPS location quality enum value.
 * @return Encoded 2-bit RaceChrono fix quality value in the range [0, 3].
 */
uint8_t encodeRcFixQuality(TinyGPSLocation::Quality q) {
	switch (q) {
	// 按 q 的取值跳到对应分支，映射为 0~3 的 RaceChrono 质量码。
	case TinyGPSLocation::Quality::Invalid:
		return 0;

	case TinyGPSLocation::Quality::GPS:
		return 2;

	case TinyGPSLocation::Quality::DGPS:
	case TinyGPSLocation::Quality::PPS:
	case TinyGPSLocation::Quality::RTK:
	case TinyGPSLocation::Quality::FloatRTK:
		return 3;

	case TinyGPSLocation::Quality::Estimated:
	case TinyGPSLocation::Quality::Manual:
	case TinyGPSLocation::Quality::Simulated:
	default:
		return 0;
	}
}
