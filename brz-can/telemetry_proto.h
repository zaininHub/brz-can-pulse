/* telemetry_proto.h — 主板 ⇆ 报警屏 UART 链路的共享协议定义（两端唯一权威副本）。
 *
 * 数据流角色：主板 brz-can（CAN+GPS 解码方）按本格式把遥测/报警/心跳打成串口帧，
 * 单向推给屏板（微雪 1.46B 报警头）；屏板按本格式解析。主板发送、屏板接收，
 * 本文件被两端同时 include，改字段必须两端一起重烧。
 *
 * 帧格式（v1，全部小端 little-endian）：
 *   [0xAA][0x55][ver][type][len][payload...][crc8]
 *   - 同步头 0xAA 0x55：接收方靠它从任意字节位置重新对齐帧边界；
 *   - ver：协议版本（本文件 kProtocolVersion），对不上就丢帧防止新旧的字段互咬；
 *   - type：帧类型（遥测 / 报警事件 / 心跳）；
 *   - len：payload 字节数（硬上限 kMaxPayloadLen，防畸形帧撑爆缓冲）；
 *   - crc8：多项式 0x07（CRC-8/ATM），覆盖 ver..payload（不含同步头）。
 *
 * 哨兵值约定（屏板看到就知道「这个通道现在没数据」）：
 *   速度/制动/年龄 0xFFFF；温度 0x7FFF（int16 最大）；挡位/油门 0xFF。
 *
 * 本文件刻意只依赖 <stdint.h>/<stddef.h>：主板、屏板、Mac 主机测试三方都能编译。
 * 屏板工程使用方式：display_head 草图用相对路径直引本文件（../../../telemetry_proto.h），
 * 改协议只动这一处；若把草图移出仓库，再把它拷到草图目录即可。
 */
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace telemetry_proto {

// ---- 帧结构常量 ----
static const uint8_t kSync0 = 0xAA;          // 同步头第 1 字节
static const uint8_t kSync1 = 0x55;          // 同步头第 2 字节
static const uint8_t kProtocolVersion = 0x01; // 字段布局版本：两端必须一致
static const uint8_t kMaxPayloadLen = 32;    // payload 硬上限（畸形帧在此被拦下）
static const size_t kMaxFrameLen = 6 + kMaxPayloadLen; // 2同步 + ver + type + len + payload + crc

// ---- 帧类型：主板会发这三种 ----
enum FrameType : uint8_t {
	FRAME_TELEMETRY   = 0x01, // 遥测包：15Hz 周期发，转速/水温/油温等仪表数值
	FRAME_ALARM_EVENT = 0x02, // 报警事件：状态变化瞬间发一次（进 Warn / 进 Crit / 解除）
	FRAME_HEARTBEAT   = 0x03, // 心跳：1Hz；屏板 3 秒收不到任何帧 → 判链路断显示 LINK LOST
};

// ---- 报警级别：与屏板配色/鸣叫对应 ----
enum AlarmLevel : uint8_t {
	LEVEL_NORMAL = 0, // 绿：一切正常
	LEVEL_WARN   = 1, // 黄屏 + 两短鸣：接近极限，留意
	LEVEL_CRIT   = 2, // 红闪 + 急促连鸣：立即降级/进站
};

// ---- 报警通道 ID：payload 里标「哪路报警在说话」 ----
enum AlarmId : uint8_t {
	ALARM_WATER_TEMP = 1, // 水温超限（CAN 0x345 字节 E-40）
	ALARM_OIL_TEMP   = 2, // 机油温度超限（CAN 0x345 字节 D-40）
	ALARM_CAN_TIMEOUT= 3, // CAN 帧流超时（总线异常/线头松）
	ALARM_GPS_NO_FIX = 4, // GPS 长时间无定位（上电热身期之后仍无解算）
};

// ---- 遥测 payload：14 字节，字段顺序固定，追加新字段只能加在尾部 ----
struct TelemetryPayload {
	uint16_t rpm;          // 发动机转速（CAN 0x40 原始 16 位值，0x40 @100Hz）
	uint16_t speedKmh;     // 车速 km/h（0x139 公式 raw*0.015694 四舍五入）
	int16_t  waterTempC;   // 水温 ℃（0x345 字节 E-40）
	int16_t  oilTempC;     // 机油温度 ℃（0x345 字节 D-40）
	uint8_t  gear;         // 挡位 0=空挡 1-6（0x241 bit35 起 3 位）
	uint8_t  throttlePct;  // 油门开度 %（0x40 字节 E/2.55）
	uint16_t brakeKpa;     // 制动压力（0x139 字节 F*128）
	uint16_t canAgeMs;     // 0x40 帧年龄 ms（>65535 封顶）——CAN 链路健康度
};
static const size_t kTelemetryPayloadLen = 14;

// ---- 报警事件 payload：4 字节 ----
struct AlarmEventPayload {
	uint8_t alarmId;   // AlarmId：哪路报警
	uint8_t level;     // AlarmLevel：变化后的新状态
	int16_t value;     // 触发时的原始值（温度 ℃ / 年龄 ms）
};
static const size_t kAlarmEventPayloadLen = 4;

// ---- 心跳 payload：4 字节 ----
struct HeartbeatPayload {
	uint32_t uptimeMs; // 主板开机毫秒数（屏板只当「还活着」用）
};
static const size_t kHeartbeatPayloadLen = 4;

// ---- CRC-8（多项式 0x07，初值 0x00，即 CRC-8/ATM）----
// 标准校验向量：对 "123456789" 计算 = 0xF4（单元测试用）。
uint8_t crc8(const uint8_t* data, size_t len);

// ---- 打包：把 payload 按帧格式写进 out，返回写入字节数；outCap 不够返回 0 ----
size_t packFrame(uint8_t type, const void* payload, size_t len, uint8_t* out, size_t outCap);
size_t packTelemetry(const TelemetryPayload& t,  uint8_t* out, size_t outCap);
size_t packAlarmEvent(const AlarmEventPayload& e, uint8_t* out, size_t outCap);
size_t packHeartbeat(const HeartbeatPayload& h,  uint8_t* out, size_t outCap);

// ---- 解出的完整帧 ----
struct DecodedFrame {
	uint8_t type;                        // FrameType
	uint8_t len;                         // payload 有效字节数
	uint8_t payload[kMaxPayloadLen];     // payload 原始字节
};

// ---- 字节流解析器：喂进任意碎片字节，完整+校验通过的帧从 nextFrame 吐出 ----
// 用法（屏板串口任务）：
//   parser.feed(buf, n);
//   DecodedFrame f;
//   while (parser.nextFrame(f)) { switch (f.type) { ... } }
// 容错语义：CRC 错 / ver 不符 / len 超限的帧整体丢弃，并继续在字节流里找下一个 0xAA55。
class Parser {
public:
	Parser() { reset(); }
	void reset();
	void feed(const uint8_t* data, size_t n);
	// 返回 true = out 填入一帧完整数据；返回 false = 缓冲里暂无更多完整帧。
	bool nextFrame(DecodedFrame& out);
private:
	// 解出的帧先存进 4 槽小队列，nextFrame() 逐个取走。
	// （发端帧间隔 ≥50ms，一帧在线上只占 0.5ms，4 槽不会溢出；溢出丢最旧帧。）
	static const uint8_t kQueueSlots = 4;
	struct DoneFrame {
		uint8_t type = 0;
		uint8_t len = 0;
		uint8_t payload[kMaxPayloadLen] = {};
	};
	enum State { ST_SYNC0, ST_SYNC1, ST_VER, ST_TYPE, ST_LEN, ST_PAYLOAD, ST_CRC };
	State state_ = ST_SYNC0;
	uint8_t ver_ = 0, type_ = 0, len_ = 0, pos_ = 0;
	uint8_t buf_[kMaxPayloadLen] = {};
	DoneFrame queue_[kQueueSlots];
	uint8_t head_ = 0; // 写入位置（收帧时推进）
	uint8_t tail_ = 0; // 读出位置（nextFrame 时推进）
	bool pushFrame(uint8_t type, uint8_t len, const uint8_t* payload);
};

// ---- payload 解码辅助（屏板把 DecodedFrame 还原成结构体用）----
bool decodeTelemetry(const DecodedFrame& f, TelemetryPayload& out);
bool decodeAlarmEvent(const DecodedFrame& f, AlarmEventPayload& out);
bool decodeHeartbeat(const DecodedFrame& f, HeartbeatPayload& out);

} // namespace telemetry_proto
