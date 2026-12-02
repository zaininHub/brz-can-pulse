/* telemetry_proto.h 的协议实现 —— 帧格式与容错语义见 telemetry_proto.h 顶部注释。
 * 纯逻辑：主板固件、屏板固件、Mac 单元测试三方共用，不依赖任何平台头文件。
 */
#include "telemetry_proto.h"

namespace telemetry_proto {

// ---- CRC-8：多项式 0x07，初值 0x00（CRC-8/ATM；"123456789" 校验值 = 0xF4）----
uint8_t crc8(const uint8_t* data, size_t len) {
	uint8_t crc = 0x00;
	for (size_t i = 0; i < len; ++i) {
		crc ^= data[i];
		for (int bit = 0; bit < 8; ++bit) {
			// 多项式除法：最高位为 1 就左移并异或 0x07。
			crc = static_cast<uint8_t>((crc & 0x80) ? ((crc << 1) ^ 0x07) : (crc << 1));
		}
	}
	return crc;
}

// ---- 小端读写辅助（协议字段全部小端，与 CAN 载荷习惯一致）----
static void putLe16(uint8_t* p, uint16_t v) {
	p[0] = static_cast<uint8_t>(v & 0xFF);
	p[1] = static_cast<uint8_t>(v >> 8);
}
static void putLe32(uint8_t* p, uint32_t v) {
	p[0] = static_cast<uint8_t>(v & 0xFF);
	p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
	p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
	p[3] = static_cast<uint8_t>(v >> 24);
}
static uint16_t getLe16(const uint8_t* p) {
	return static_cast<uint16_t>(p[0] | (p[1] << 8));
}
static uint32_t getLe32(const uint8_t* p) {
	return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
	       (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// ---- 打包 ----
size_t packFrame(uint8_t type, const void* payload, size_t len, uint8_t* out, size_t outCap) {
	if (payload == nullptr && len != 0) return 0;
	if (len > kMaxPayloadLen) return 0;
	if (out == nullptr) return 0;
	const size_t total = 6 + len; // AA 55 ver type len + payload + crc
	if (outCap < total) return 0;
	out[0] = kSync0;
	out[1] = kSync1;
	out[2] = kProtocolVersion;
	out[3] = type;
	out[4] = static_cast<uint8_t>(len);
	if (len != 0) {
		const uint8_t* src = static_cast<const uint8_t*>(payload);
		for (size_t i = 0; i < len; ++i) out[5 + i] = src[i];
	}
	out[5 + len] = crc8(out + 2, len + 3); // CRC 覆盖 ver..payload
	return total;
}

size_t packTelemetry(const TelemetryPayload& t, uint8_t* out, size_t outCap) {
	uint8_t p[kTelemetryPayloadLen];
	putLe16(p + 0, t.rpm);
	putLe16(p + 2, t.speedKmh);
	putLe16(p + 4, static_cast<uint16_t>(t.waterTempC));
	putLe16(p + 6, static_cast<uint16_t>(t.oilTempC));
	p[8] = t.gear;
	p[9] = t.throttlePct;
	putLe16(p + 10, t.brakeKpa);
	putLe16(p + 12, t.canAgeMs);
	return packFrame(FRAME_TELEMETRY, p, sizeof(p), out, outCap);
}

size_t packAlarmEvent(const AlarmEventPayload& e, uint8_t* out, size_t outCap) {
	uint8_t p[kAlarmEventPayloadLen];
	p[0] = e.alarmId;
	p[1] = e.level;
	putLe16(p + 2, static_cast<uint16_t>(e.value));
	return packFrame(FRAME_ALARM_EVENT, p, sizeof(p), out, outCap);
}

size_t packHeartbeat(const HeartbeatPayload& h, uint8_t* out, size_t outCap) {
	uint8_t p[kHeartbeatPayloadLen];
	putLe32(p, h.uptimeMs);
	return packFrame(FRAME_HEARTBEAT, p, sizeof(p), out, outCap);
}

// ---- Parser 状态机 ----
void Parser::reset() {
	state_ = ST_SYNC0;
	ver_ = type_ = len_ = pos_ = 0;
}

bool Parser::pushFrame(uint8_t type, uint8_t len, const uint8_t* payload) {
	const uint8_t next = static_cast<uint8_t>((head_ + 1) % kQueueSlots);
	if (next == tail_) return false; // 队列满：丢本帧（消费太慢，保最新语义）
	DoneFrame& d = queue_[head_];
	d.type = type;
	d.len = len;
	for (uint8_t i = 0; i < len; ++i) d.payload[i] = payload[i];
	head_ = next;
	return true;
}

void Parser::feed(const uint8_t* data, size_t n) {
	for (size_t i = 0; i < n; ++i) {
		const uint8_t b = data[i];
		switch (state_) {
			case ST_SYNC0:
				if (b == kSync0) state_ = ST_SYNC1;
				break;
			case ST_SYNC1:
				// 0xAA 0xAA（连续同步字节）不算帧头，停在 SYNC1 继续等。
				state_ = (b == kSync1) ? ST_VER : ((b == kSync0) ? ST_SYNC1 : ST_SYNC0);
				break;
			case ST_VER:
				// 版本不符：整帧作废继续找同步头（防新旧固件字段互咬）。
				if (b != kProtocolVersion) {
					state_ = (b == kSync0) ? ST_SYNC1 : ST_SYNC0;
				} else {
					ver_ = b;
					state_ = ST_TYPE;
				}
				break;
			case ST_TYPE:
				type_ = b;
				state_ = ST_LEN;
				break;
			case ST_LEN:
				if (b > kMaxPayloadLen) {
					// 长度非法：整个"帧"按垃圾处理；末字节本身可能是 0xAA 同步头。
					reset();
					if (b == kSync0) state_ = ST_SYNC1;
				} else {
					len_ = b;
					pos_ = 0;
					state_ = (len_ == 0) ? ST_CRC : ST_PAYLOAD;
				}
				break;
			case ST_PAYLOAD:
				buf_[pos_++] = b;
				if (pos_ >= len_) state_ = ST_CRC;
				break;
			case ST_CRC: {
				// CRC 覆盖 ver/type/len/payload（与打包端 crc8(out+2, len+3) 一致）。
				uint8_t check[3 + kMaxPayloadLen];
				check[0] = ver_;
				check[1] = type_;
				check[2] = len_;
				for (uint8_t k = 0; k < len_; ++k) check[3 + k] = buf_[k];
				if (b == crc8(check, static_cast<size_t>(len_) + 3)) {
					pushFrame(type_, len_, buf_); // 队列满时静默丢弃（保最新语义）
				}
				// 校验失败也照走：整帧丢弃，继续在字节流里找下一个 0xAA55。
				reset();
				if (b == kSync0) state_ = ST_SYNC1;
				break;
			}
		}
	}
}

bool Parser::nextFrame(DecodedFrame& out) {
	if (tail_ == head_) return false;
	const DoneFrame& d = queue_[tail_];
	out.type = d.type;
	out.len = d.len;
	for (uint8_t i = 0; i < d.len; ++i) out.payload[i] = d.payload[i];
	tail_ = static_cast<uint8_t>((tail_ + 1) % kQueueSlots);
	return true;
}

// ---- payload 解码辅助：类型/长度对上才解码，防串线 ----
bool decodeTelemetry(const DecodedFrame& f, TelemetryPayload& out) {
	if (f.type != FRAME_TELEMETRY || f.len != kTelemetryPayloadLen) return false;
	out.rpm = getLe16(f.payload + 0);
	out.speedKmh = getLe16(f.payload + 2);
	out.waterTempC = static_cast<int16_t>(getLe16(f.payload + 4));
	out.oilTempC = static_cast<int16_t>(getLe16(f.payload + 6));
	out.gear = f.payload[8];
	out.throttlePct = f.payload[9];
	out.brakeKpa = getLe16(f.payload + 10);
	out.canAgeMs = getLe16(f.payload + 12);
	return true;
}

bool decodeAlarmEvent(const DecodedFrame& f, AlarmEventPayload& out) {
	if (f.type != FRAME_ALARM_EVENT || f.len != kAlarmEventPayloadLen) return false;
	out.alarmId = f.payload[0];
	out.level = f.payload[1];
	out.value = static_cast<int16_t>(getLe16(f.payload + 2));
	return true;
}

bool decodeHeartbeat(const DecodedFrame& f, HeartbeatPayload& out) {
	if (f.type != FRAME_HEARTBEAT || f.len != kHeartbeatPayloadLen) return false;
	out.uptimeMs = getLe32(f.payload);
	return true;
}

} // namespace telemetry_proto
