/* rc_ble_helper.cpp — RaceChrono DIY BLE 协议的打包/解析工具函数（实现）
 *
 * 数据流角色：协议二进制格式的“装配车间”。三个 build* 函数把 can_frame_cache / gps_cache
 * 里的缓存数据装配成协议载荷（由 rc_ble_tasks 调用，经 rc_ble.cpp 的特征值 notify 发出）；
 * parseFilterRequest 反向拆解手机写来的过滤命令（由 rc_ble.cpp 的写入回调调用）。
 * 数值编码函数（encodeRcGpsAltitude/Speed/Bearing/Dop、encodeRcFixQuality 等）在 gps_helper.cpp，
 * 本文件只调用不实现。
 *
 * 本文件用到的概念：
 * - 大端(big-endian)：高位字节在前的字节排列（协议 GPS 字段用它）；注意 CAN 主特征值里的
 *   PID 例外地是小端，见 buildRcCanMainPayload。
 * - 补码(two's complement)：有符号整数的二进制表示；纬度/经度用带符号 32 位存，南纬/西经为负。
 * - 位域(packing)：把多个小字段塞进同一个字节/字（如 3 位同步位+21 位时间挤进 24 位），
 *   靠左移和按位或实现，读的时候反着来。
 * - 哨兵值：0x7FFFFFFF（经纬度）、0xFFFF（海拔/速度/航向）、0xFF（HDOP/VDOP）、0x3F（卫星数）
 *   都代表“无效数据”，手机 App 见到就不显示该字段。
 * - 双模式编码：海拔/速度字段用 16 位表达两种精度——数值不大时用高精度格式，超了就换粗精度
 *   大量程格式，最高位当两种格式的开关（实现见 gps_helper.cpp）。
 * - std::string 当字节容器：BLE 库收发的原始字节装在 string 里，data()/length() 取指针和长度。
 */
#include "rc_ble_helper.h"
#include <cstdlib>

#include "gps_helper.h"

/*
 * 【中文说明】从字节缓冲区按大端读出 16 位无符号整数。
 * 参数 data：指向至少 2 字节数据的指针。
 * 返回值：解码出的 16 位无符号整数（0~65535）。
 * 原理：大端排列下第 1 字节是高 8 位，把它左移 8 位再拼上第 2 字节即可。
 */
/**
 * @brief Read a 16-bit big-endian unsigned integer from a byte buffer.
 *
 * Interprets the first two bytes at the given pointer as a big-endian
 * encoded 16-bit value (network byte order) and converts it to host order.
 *
 * @param data Pointer to at least 2 bytes of data.
 * @return Decoded 16-bit unsigned integer.
 */
uint16_t readBe16(const uint8_t* data) {
	// 高位字节 data[0] 左移 8 位腾出低 8 位，再按位或拼上低位字节 data[1]。
	return (static_cast<uint16_t>(data[0]) << 8) |
	       static_cast<uint16_t>(data[1]);
}

/*
 * 【中文说明】把 16 位无符号整数按大端写入字节缓冲区。
 * 参数 value：要写出的值；output：输出缓冲区（至少 2 字节）。
 */
/**
 * @brief Write a 16-bit unsigned integer in big-endian byte order.
 */
void writeBe16(const uint16_t value, uint8_t* output) {
	// 高 8 位放第 1 个字节。
	output[0] = static_cast<uint8_t>((value >> 8) & 0xFF);
	// 低 8 位放第 2 个字节。
	output[1] = static_cast<uint8_t>(value & 0xFF);
}

/*
 * 【中文说明】把 32 位值的低 24 位按大端写入字节缓冲区（3 字节字段专用）。
 * 协议里 GPS 的“小时内时间”和“日期小时”字段都只有 24 位空间，用这个函数写。
 * 参数 value：要写出的值（调用方需保证已掩码到 24 位内）；output：至少 3 字节。
 */
/**
 * @brief Write a 24-bit unsigned integer in big-endian byte order.
 */
void writeBe24(const uint32_t value, uint8_t* output) {
	// 最高字节（第 16..23 位）。
	output[0] = static_cast<uint8_t>((value >> 16) & 0xFF);
	// 中间字节（第 8..15 位）。
	output[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
	// 最低字节（第 0..7 位）。
	output[2] = static_cast<uint8_t>(value & 0xFF);
}

/*
 * 【中文说明】从字节缓冲区按大端读出 32 位无符号整数。
 * 参数 data：指向至少 4 字节数据的指针。
 * 返回值：解码出的 32 位无符号整数。
 */
/**
 * @brief Read a 32-bit big-endian unsigned integer from a byte buffer.
 *
 * Interprets the first four bytes at the given pointer as a big-endian
 * encoded 32-bit value (network byte order) and converts it to host order.
 *
 * @param data Pointer to at least 4 bytes of data.
 * @return Decoded 32-bit unsigned integer.
 */
uint32_t readBe32(const uint8_t* data) {
	// 4 个字节从高到低分别左移 24/16/8/0 位后拼接。
	return (static_cast<uint32_t>(data[0]) << 24) |
	       (static_cast<uint32_t>(data[1]) << 16) |
	       (static_cast<uint32_t>(data[2]) << 8) |
	       static_cast<uint32_t>(data[3]);
}

/*
 * 【中文说明】把 32 位整数按大端写入字节缓冲区。
 * 参数 value：要写出的值（int32_t 有符号数按补码位型原样写出，负数如南纬纬度也这么存）；
 * output：至少 4 字节。
 */
/**
 * @brief Write a 32-bit signed integer in big-endian byte order.
 */
void writeBe32(const int32_t value, uint8_t* output) {
	// 有符号→无符号：二进制位不变（仍是补码），避免对有符号数做移位的未定义行为。
	const uint32_t raw = static_cast<uint32_t>(value);
	// 从最高字节到最低字节依次写出。
	output[0] = static_cast<uint8_t>((raw >> 24) & 0xFF);
	output[1] = static_cast<uint8_t>((raw >> 16) & 0xFF);
	output[2] = static_cast<uint8_t>((raw >> 8) & 0xFF);
	output[3] = static_cast<uint8_t>(raw & 0xFF);
}

/*
 * 【中文说明】解析手机写来的过滤命令（RaceChrono DIY 协议的“配置报文”）。
 *
 * 报文格式：第 0 字节 = 命令类型，多字节参数一律大端：
 * - 命令 0（全部停发）：整包 1 字节，无参数；
 * - 命令 1（全部放行）：整包 3 字节，第 1..2 字节 = 推送间隔（16 位大端，毫秒）；
 * - 命令 2（放行单个 PID）：整包 7 字节，第 1..2 字节 = 间隔（毫秒），
 *   第 3..6 字节 = CAN ID（32 位大端）。
 * 长度不对或命令类型未知都判为失败。
 *
 * 参数 value：手机写入的原始字节（std::string 当字节容器）；out：解析成功时的输出。
 * 返回值：true = 解析成功且 out 已填好；false = 格式非法（此时 out 不可信）。
 */
/**
 * @brief Parse a RaceChrono BLE filter request payload.
 *
 * Decodes a raw byte payload received from the RaceChrono client into a
 * structured `RcFilterRequest`. The payload format is command-based:
 *
 * - Command 0 (DenyAll):
 *   - Length: 1 byte
 *   - Disables all streaming.
 *
 * - Command 1 (AllowAll):
 *   - Length: 3 bytes
 *   - [1..2]: 16-bit big-endian interval in milliseconds
 *   - Enables streaming of all cached frames at the given interval.
 *
 * - Command 2 (AllowOnePid):
 *   - Length: 7 bytes
 *   - [1..2]: 16-bit big-endian interval in milliseconds
 *   - [3..6]: 32-bit big-endian CAN identifier (PID)
 *   - Requests streaming of a specific PID at the given interval.
 *
 * Invalid payload lengths or unknown command values will result in failure.
 *
 * @param value Raw payload received over BLE (binary string).
 * @param out   Output structure populated on successful parse.
 * @return true if parsing succeeded, false otherwise.
 */
bool parseFilterRequest(const std::string& value, RcFilterRequest& out) {
	if (value.empty()) {
		return false;
	}

	// 把 string 的内容当原始字节数组用（reinterpret_cast=换个类型视角，不拷贝数据）。
	const uint8_t* data = reinterpret_cast<const uint8_t*>(value.data());
	// 报文总字节数。
	const size_t len = value.length();
	// 第 0 字节 = 命令类型。
	const uint8_t command = data[0];

	switch (command) {
	// 命令 0“全部停发”：整包必须正好 1 字节，间隔和 PID 都清零。
	case 0: // deny all
		if (len != 1) return false;
		out.command = RcFilterCommand::DenyAll;
		out.intervalMs = 0;
		out.pid = 0;
		return true;

	// 命令 1“全部放行”：整包 3 字节，第 1..2 字节 = 推送间隔（毫秒，大端）。
	case 1: // allow all
		if (len != 3) return false;
		out.command = RcFilterCommand::AllowAll;
		// 从第 1 字节起读 2 字节大端 = 间隔毫秒数。
		out.intervalMs = readBe16(&data[1]);
		out.pid = 0;
		return true;

	// 命令 2“放行单个 PID”：整包 7 字节，第 1..2 字节 = 间隔（毫秒），第 3..6 字节 = CAN ID。
	case 2: // allow one pid
		if (len != 7) return false;
		out.command = RcFilterCommand::AllowOnePid;
		out.intervalMs = readBe16(&data[1]);
		// 从第 3 字节起读 4 字节大端 = CAN ID。
		out.pid = readBe32(&data[3]);
		return true;

	default:
		return false;
	}
}

/*
 * 【中文说明】把一帧 CAN 数据打包成 RaceChrono 的 13 字节 CAN 主特征值(0x0001)载荷。
 *
 * 载荷布局（RaceChrono DIY 协议）：
 * - 第 0..3 字节 ：CAN ID(PID)——注意是小端（低位字节在前），协议里少有的小端字段；
 * - 第 4..11 字节：CAN 报文的 8 字节数据本体（假定数据长度 DLC=8）；
 * - 第 12 字节   ：保留位，固定填 0。
 * 本函数只搬运、不解释 CAN 数据；手机 App 拿到后按自己配置的公式解析各通道。
 *
 * 参数 framePid：该帧的 CAN ID（标准帧 11 位 / 扩展帧 29 位）；
 * frameData：指向 8 字节 CAN 数据的指针；outPayload：输出缓冲区，至少 13 字节。
 */
/**
 * @brief Builds the 13-byte RaceChrono CAN main characteristic payload.
 *
 * Layout:
 * - bytes 0..3 : 32-bit CAN identifier (PID), little-endian
 * - bytes 4..11: 8-byte CAN data payload (DLC assumed 8)
 * - byte  12   : reserved (zeroed)
 *
 * This function simply packages a raw CAN frame into the format expected by
 * RaceChrono. No interpretation of the CAN payload is performed.
 *
 * @param framePid 32-bit CAN identifier (standard or extended already resolved).
 * @param frameData Pointer to 8 bytes of CAN frame data.
 * @param outPayload Output buffer of at least 13 bytes.
 */
void buildRcCanMainPayload(uint32_t framePid, const uint8_t* frameData, uint8_t* outPayload) {
	// 整体清零：第 12 字节“保留=0”就是靠这一步实现的。
	memset(outPayload, 0, 13);

	// CAN ID 按“小端”写出：最低字节放第 0 字节（注意：GPS 字段都是大端，这里是协议特例）。
	// 4-byte CAN identifier, little-endian
	outPayload[0] = static_cast<uint8_t>(framePid & 0xFF);
	outPayload[1] = static_cast<uint8_t>((framePid >> 8) & 0xFF);
	outPayload[2] = static_cast<uint8_t>((framePid >> 16) & 0xFF);
	outPayload[3] = static_cast<uint8_t>((framePid >> 24) & 0xFF);

	// 8 字节 CAN 数据本体原样拷到第 4..11 字节（本函数不解释含义，由手机 App 按配置解析）。
	// 8 data bytes
	memcpy(&outPayload[4], frameData, 8);
}

/*
 * 【中文说明】把 GPS 快照打包成 RaceChrono 的 20 字节 GPS 主特征值(0x0003)载荷。
 *
 * 载荷布局（RaceChrono DIY 协议，多字节字段均为大端）：
 * - 第 0..2 字节 ：3 位同步计数器(sync bits) + 21 位“小时内时间”（单位 2 毫秒，
 *                  = 分*30000 + 秒*500 + 毫秒/2）；
 * - 第 3 字节    ：高 2 位 = 定位质量，低 6 位 = 卫星数（0x3F = 无效）；
 * - 第 4..7 字节 ：纬度 = 度 * 1e7，带符号 32 位补码，0x7FFFFFFF = 无效；
 * - 第 8..11 字节：经度，同上；
 * - 第 12..13 字节：海拔（双模式编码），0xFFFF = 无效；
 * - 第 14..15 字节：速度（双模式编码），0xFFFF = 无效；
 * - 第 16..17 字节：航向 = 度 * 100，0xFFFF = 无效；
 * - 第 18 字节   ：HDOP = 值 * 10，0xFF = 无效；
 * - 第 19 字节   ：VDOP = 值 * 10，0xFF = 无效。
 *
 * sync bits 是 0~7 循环的计数器：每发一轮数据加 1，手机用它判断两个 GPS 特征值的数据
 * 是否属于同一时刻的一对，顺带检测丢包。
 *
 * 参数 gps：GPS 数据快照（gps_cache.h 的 GpsCache，各字段带 valid 有效性标志）；
 * syncBits：3 位同步计数器（0~7）；outPayload：输出缓冲区，至少 20 字节。
 */
/**
 * @brief Builds the 20-byte RaceChrono GPS main characteristic payload.
 * 
 * Layout:
 * - bytes 0..2 : Sync bits (3 bits) + time-from-hour (21 bits)
 *                timeFromHour = minute * 30000 + second * 500 + (millis / 2)
 * - byte  3    : Fix quality (2 bits) + satellites (6 bits, 0x3F = invalid)
 * - bytes 4..7 : Latitude  (deg * 1e7),  signed 32-bit, 0x7FFFFFFF = invalid
 * - bytes 8..11: Longitude (deg * 1e7),  signed 32-bit, 0x7FFFFFFF = invalid
 * - bytes 12..13: Altitude (dual-mode, 0xFFFF = invalid)
 * - bytes 14..15: Speed    (dual-mode, 0xFFFF = invalid)
 * - bytes 16..17: Bearing  (deg * 100), 0xFFFF = invalid
 * - byte  18   : HDOP (dop * 10), 0xFF = invalid
 * - byte  19   : VDOP (dop * 10), 0xFF = invalid
 *
 * Notes:
 * - Dual-mode fields (altitude, speed) use a high-precision encoding when
 *   values fit in 15 bits; otherwise a coarse encoding is used with the MSB set.
 * - All fields are validated; invalid or non-finite inputs are encoded using
 *   the protocol-defined sentinel values.
 *
 * @param gps Snapshot of GPS data.
 * @param syncBits 3-bit synchronization counter (0..7).
 * @param outPayload Output buffer of at least 20 bytes.
 */
void buildRcGpsMainPayload(const GpsCache& gps, const int8_t syncBits, uint8_t* outPayload) {
	// 整体清零再逐字段填。
	memset(outPayload, 0, 20);

	// Byte 0-2: Sync bits* (3 bits) and time from hour start (21 bits = (minute * 30000) + (seconds * 500) + (milliseconds / 2))
	// “小时内时间”，单位 2 毫秒（21 位正好装下 1 小时 = 1800000 个单位）；0 = 无效/整点。
	uint32_t timeFromHour = 0;

	// 时间有效且分/秒在正常范围（0~59）才计算。
	if (gps.timeValid && gps.minute < 60 && gps.second < 60) {
		const uint32_t minute = gps.minute;
		const uint32_t second = gps.second;
		// 毫秒钳位到 0~999，防御 GPS 模块的异常输出。
		const uint32_t millis = std::min<uint32_t>(gps.milliseconds, 999U);

		// 协议公式：1 分钟 = 30000 单位、1 秒 = 500 单位、1 毫秒 = 0.5 单位。
		timeFromHour = minute * 30000U + second * 500U + (millis / 2U);
	}

	// 拼位域：syncBits 占第 23..21 位（0b111 = 3 位掩码，先裁剪再左移到位），
	// 时间占第 20..0 位（0x1FFFFF = 21 位全 1 掩码，防止越界污染同步位）。
	const uint32_t timeField =
		((static_cast<uint32_t>(syncBits) & 0b111) << 21) |
		(timeFromHour & 0x1FFFFF);

	// 24 位字段按大端写到第 0..2 字节。
	writeBe24(timeField, outPayload);
	
	// Byte 3: Fix quality (2 bits), locked satellites (6 bits, invalid value 0x3F)
	// 定位质量默认 0（无定位）。
	uint8_t fixQuality = 0;
	// 卫星数默认 0x3F = 协议的“无效”哨兵。
	uint8_t satellitesField = 0x3F;
	// 有定位才编码定位质量（枚举映射见 gps_helper.cpp 的 encodeRcFixQuality）。
	if (gps.locationValid) {
		fixQuality = encodeRcFixQuality(gps.fixQuality);
	}
	// 卫星数有效才覆盖哨兵值。
	if (gps.satellitesValid) {
		// 钳位到 6 位能表示的最大值 63（0b111111）。
		satellitesField = std::min<uint8_t>(gps.satellites, 0b111111);
	}
	// 拼 1 字节位域：定位质量占高 2 位，卫星数占低 6 位。
	outPayload[3] = static_cast<uint8_t>(((fixQuality & 0b11) << 6) | (satellitesField & 0x3F));

	// Byte 4-7: Latitude in (degrees * 10_000_000), signed 2's complement, invalid value 0x7FFFFFFF
	// Byte 8-11: Longitude in (degrees * 10_000_000), signed 2's complement, invalid value 0x7FFFFFFF
	// 默认填哨兵 0x7FFFFFFF = 协议定义的“无效经纬度”。
	int32_t lat = 0x7FFFFFFF;
	int32_t lon = 0x7FFFFFFF;
	// isfinite 检查：NaN/无穷大这类异常浮点值不能编码成整数，一律按无效处理。
	if (gps.locationValid &&
	    std::isfinite(gps.latitudeDeg) &&
	    std::isfinite(gps.longitudeDeg)) {
		// 协议精度：最小单位 = 1e-7 度（约 1.1 厘米）。
		const double scale = 10000000.0;
		// 度 → 协议单位，四舍五入成整数（lround）；南纬/西经为负，按补码存。
		lat = static_cast<int32_t>(lround(gps.latitudeDeg * scale));
		lon = static_cast<int32_t>(lround(gps.longitudeDeg * scale));
	}
	// 纬度写第 4..7 字节。
	writeBe32(lat, &outPayload[4]);
	// 经度写第 8..11 字节。
	writeBe32(lon, &outPayload[8]);

	// Byte 12-13: Altitude (((meters + 500) * 10) & 0x7FFF) or (((meters + 500) & 0x7FFF) | 0x8000), invalid value 0xFFFF
	// 默认哨兵 0xFFFF = 海拔无效。
	uint16_t altitudeField = 0xFFFF;
	// 海拔有效才编码（“双模式”编码见 gps_helper.cpp 的 encodeRcGpsAltitude）。
	if (gps.altitudeValid && std::isfinite(gps.altitudeMeters)) {
		altitudeField = encodeRcGpsAltitude(gps.altitudeMeters);
	}
	// 海拔写第 12..13 字节。
	writeBe16(altitudeField, &outPayload[12]);

	// Byte 14-15: Speed in ((km/h * 100) & 0x7FFF) or (((km/h * 10) & 0x7FFF) | 0x8000), invalid value 0xFFFF
	// 默认哨兵 0xFFFF = 速度无效。
	uint16_t speedField = 0xFFFF;
	// 速度有效且非负才编码（协议速度字段不带符号；编码见 encodeRcGpsSpeed）。
	if (gps.speedValid && std::isfinite(gps.speedKmh) && gps.speedKmh >= 0.0) {
		speedField = encodeRcGpsSpeed(gps.speedKmh);
	}
	// 速度写第 14..15 字节。
	writeBe16(speedField, &outPayload[14]);

	// Byte 16-17: Bearing (degrees * 100), invalid value 0xFFFF
	// 默认哨兵 0xFFFF = 航向无效。
	uint16_t bearingField = 0xFFFF;
	// 航向有效才编码（度*100，见 encodeRcGpsBearing）。
	if (gps.courseValid) {
		bearingField = encodeRcGpsBearing(gps.courseDeg);
	}
	// 航向写第 16..17 字节。
	writeBe16(bearingField, &outPayload[16]);

	// Byte 18: HDOP (dop * 10), invalid value 0xFF
	// 默认哨兵 0xFF = HDOP 无效（HDOP = 水平精度衰减因子，越小定位越准）。
	uint8_t hdopField = 0xFF;
	// 有效才编码为 值*10 的 1 字节（见 encodeRcGpsDop）。
	if (gps.hdopValid) {
		hdopField = encodeRcGpsDop(gps.hdop);
	}
	// HDOP 写第 18 字节。
	outPayload[18] = hdopField;

	// Byte 19: VDOP (dop * 10), invalid value 0xFF
	// 默认哨兵 0xFF = VDOP 无效（VDOP = 垂直精度衰减因子）。
	uint8_t vdopField = 0xFF;
	if (gps.vdopValid) {
		vdopField = encodeRcGpsDop(gps.vdop);
	}
	// VDOP 写第 19 字节。
	outPayload[19] = vdopField;
}

/*
 * 【中文说明】把 GPS 日期+小时打包成 RaceChrono 的 3 字节 GPS 时间特征值(0x0004)载荷。
 *
 * 载荷布局（共 24 位，大端）：
 * - 第 23..21 位：3 位同步计数器（与 GPS 主特征值的 syncBits 同步递增）；
 * - 第 20..0 位 ：21 位“日期小时”字段 = (年-2000)*8928 + (月-1)*744 + (日-1)*24 + 小时。
 *   其中 8928 = 12*744、744 = 31*24：即按“每年 12 个月、每月固定 31 天”的简化日历做线性编号，
 *   单调递增、省空间，但不是真实日历——手机 App 按同一套公式反解。
 * 日期/时间无效或超出范围时只输出同步位（时间字段为 0）。
 *
 * 参数 gps：GPS 数据快照；syncBits：3 位同步计数器（0~7）；outPayload：输出缓冲区，至少 3 字节。
 */
/**
 * @brief Builds the 3-byte RaceChrono GPS time characteristic payload.
 *
 * Layout (24 bits total):
 * - bits 23..21: sync bits (3 bits)
 * - bits 20..0 : hour-and-date field (21 bits)
 *
 * Encoding of hour-and-date field:
 * ((year - 2000) * 8928) + ((month - 1) * 744) + ((day - 1) * 24) + hour
*
 * Notes:
 * - Uses a fixed 31-day/month calendar for compactness; this is a monotonic
 *   encoding, not a true calendar representation.
 * - If date/time is invalid or out of range, only sync bits are emitted.
 * - Output is written in big-endian byte order.
 *
 * @param gps Snapshot containing date/time fields.
 * @param syncBits 3-bit synchronization counter (0..7).
 * @param outPayload Output buffer of at least 3 bytes.
 */
void buildRcGpsTimePayload(const GpsCache& gps, const int8_t syncBits, uint8_t* outPayload) {
	// 先清零。
	memset(outPayload, 0, 3);

	// 同步位放到 24 位字段的最高 3 位（第 23..21 位）：0b111 裁剪到 3 位，再左移到位。
	const uint32_t syncField = (static_cast<uint32_t>(syncBits) & 0b111U) << 21;

	// 日期或时间无效：只输出同步位（时间字段保持 0）。
	if (!gps.dateValid || !gps.timeValid) {
		writeBe24(syncField, outPayload);
		return;
	}

	// 防御性范围检查：年月日时任何一个不合理都按无效处理。
	if (gps.year < 2000 || gps.month < 1 || gps.month > 12 ||
	    gps.day < 1 || gps.day > 31 || gps.hour > 23) {
		writeBe24(syncField, outPayload);
		return;
	}

	// 换算成协议口径：2000 起的年、0 起的月、0 起的日、0~23 的时。
	const uint32_t year = static_cast<uint32_t>(gps.year - 2000);
	const uint32_t month = static_cast<uint32_t>(gps.month - 1);
	const uint32_t day = static_cast<uint32_t>(gps.day - 1);
	const uint32_t hour = static_cast<uint32_t>(gps.hour);
	// 协议公式（简化日历：每月固定 31 天）：8928 = 12*744，744 = 31*24。
	const uint32_t hourAndDate = year * 8928U + month * 744U + day * 24U + hour;

	// 拼位域：同步位占高 3 位，时间占低 21 位（0x1FFFFF = 21 位掩码，防溢出）。
	const uint32_t timeField = syncField | (hourAndDate & 0x1FFFFF);
	// 按大端写出 3 字节。
	writeBe24(timeField, outPayload);
}