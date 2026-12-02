/* rc_ble_helper.h — RaceChrono DIY BLE 协议的打包/解析工具函数（公共声明）
 *
 * 数据流角色：纯函数“翻译官”，不碰蓝牙也不碰硬件。rc_ble_tasks 取到 can_frame_cache /
 * gps_cache 的缓存后，调这里的 build* 系列把数据打包成 RaceChrono DIY 协议的二进制载荷，
 * 交给 rc_ble.cpp 的特征值 notify 发出；反方向，手机写来的过滤命令由 rc_ble.cpp 的写入回调
 * 调 parseFilterRequest 解析成 RcFilterRequest 结构。readBe16/readBe32 与
 * writeBe16/writeBe24/writeBe32 是底层字节序工具。
 *
 * 本文件用到的概念：
 * - 大端(big-endian)/小端(little-endian)：多字节整数在字节流里的排列顺序。大端=高位字节在前
 *   （网络字节序，RaceChrono 的 GPS 字段用它）；小端=低位字节在前（CAN 主特征值里的 PID 用它）。
 *   ESP32 本机是小端，和协议不一致时就要像本文件这样逐字节搬运。
 * - 哨兵值(sentinel)：协议约定的“本字段无有效数据”特殊值（如纬度 0x7FFFFFFF、速度 0xFFFF）。
 * - CAN 帧：CAN 总线上一条报文 = 一个 ID（本项目叫 PID）+ 最多 8 字节数据；本工具只搬运不解释。
 * - GpsCache：gps_cache.h 定义的 GPS 快照结构体，每个数值字段都配一个 valid 有效性标志。
 */
#pragma once

#include <cstdint>
#include <string>

#include "gps_cache.h"

// 手机下发的过滤命令类型。协议报文的第 0 字节就是它的取值（0/1/2）。
// enum class = 强类型枚举：使用时必须写 RcFilterCommand::AllowAll 全名，不会被误当普通整数。
enum class RcFilterCommand : uint8_t {
	// 命令 0：全部停发（手机断开连接或用户停止记录时下发）。
	DenyAll = 0,
	// 命令 1：全部放行（按指定间隔推送缓存里的所有 CAN 帧）。
	AllowAll = 1,
	// 命令 2：只放行指定的一个 PID（按指定间隔只推这一条 CAN 报文）。
	AllowOnePid = 2,
};

// 一条解析完成的过滤命令（手机写来的原始字节经 parseFilterRequest 变成它，
// 再经 FreeRTOS 队列传给推送任务执行）。
struct RcFilterRequest {
	// 命令类型（见上方 RcFilterCommand）。
	RcFilterCommand command;
	// 推送间隔，单位毫秒(ms)（命令 1/2 才有意义）。
	uint16_t intervalMs;
	// 要放行的 CAN 报文 ID（仅命令 2 有意义）。
	uint32_t pid;
};

// ---- 大端(big-endian)字节序读写工具 ----
// 大端 = 多字节整数的高位字节排在前面（网络字节序）；RaceChrono 协议的 GPS 字段用它，
// 而 ESP32 本机是小端，所以要逐字节手工搬运。
// 从 data 指向的字节按大端读出 16 位无符号整数（data 至少要有 2 字节）。
uint16_t readBe16(const uint8_t* data);
// 从 data 指向的字节按大端读出 32 位无符号整数（data 至少要有 4 字节）。
uint32_t readBe32(const uint8_t* data);

// 把 16 位无符号整数 value 按大端写入 output（写 2 字节）。
void writeBe16(const uint16_t value, uint8_t* output);
// 把 32 位值 value 的低 24 位按大端写入 output（写 3 字节；协议里 GPS 的时间字段就是 24 位）。
void writeBe24(const uint32_t value, uint8_t* output);
// 把 32 位整数 value 按大端写入 output（写 4 字节；有符号数按补码位型原样写出）。
void writeBe32(const int32_t value, uint8_t* output);

// 解析手机写来的过滤命令原始字节（报文格式详解见 rc_ble_helper.cpp 的实现注释）。
// value=手机写入的原始字节；out=解析结果输出。返回 true=成功，false=格式非法。
bool parseFilterRequest(const std::string& value, RcFilterRequest& out);
// 把一帧 CAN 数据打包成 13 字节的 CAN 主特征值(0x0001)载荷。
// framePid=该帧的 CAN ID；frameData=指向 8 字节 CAN 数据；outPayload=输出缓冲区（至少 13 字节）。
void buildRcCanMainPayload(uint32_t framePid, const uint8_t* frameData, uint8_t* outPayload);
// 把 GPS 快照打包成 20 字节的 GPS 主特征值(0x0003)载荷。
// gps=GPS 数据快照（gps_cache.h 的 GpsCache）；syncBits=3 位同步计数器(0~7)，手机用它把
// 两个 GPS 特征值的数据配成同一时刻的一对；outPayload=输出缓冲区（至少 20 字节）。
void buildRcGpsMainPayload(const GpsCache& gps, const int8_t syncBits, uint8_t* outPayload);
// 把 GPS 日期+小时打包成 3 字节的 GPS 时间特征值(0x0004)载荷。参数含义同上（outPayload 至少 3 字节）。
void buildRcGpsTimePayload(const GpsCache& gps, const int8_t syncBits, uint8_t* outPayload);
