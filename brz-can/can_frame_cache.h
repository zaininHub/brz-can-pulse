/* can_frame_cache.h — 「每条 CAN 报文只记最新一帧」的缓存：数据结构定义与对外接口。
 *
 * 数据流角色：链路「车辆 CAN 总线 → can_bus → can_tasks → can_frame_cache → rc_ble_tasks → BLE → 手机」的中转站。
 * 写入方：can_tasks.cpp 收到帧后调 updateCanFrameCache() 覆盖写；
 * 读取方：rc_ble_tasks.cpp（打包发 BLE 的任务）用 getNextCachedFrame()（全量轮询模式）或
 * getNextRequestedCachedFrame()（只发手机点名的 PID，过滤模式）取走待发帧。
 * 为什么需要缓存：CAN 帧在总线上是周期性重复广播的（同一 ID 一秒来几十次），下游只需要「每个 ID 最新的一份」；
 * 它还把「收帧的速度」和「BLE 发送的速度」解耦——收到就更新缓存，发送按自己的节奏取，互不等待。
 *
 * 本文件用到的单片机概念：
 * - CAN 报文 ID：每帧的「身份证」，说明数据含义（转速、车速……各有专属 ID）；标准帧 11 位，扩展帧 29 位。
 * - DLC（Data Length Code）：本帧数据场的有效字节数，经典 CAN 一帧最多 8 字节。
 * - 数据场 data[8]：报文携带的载荷字节，具体含义由车厂按 ID 定义。
 * - 互斥锁（mutex）：FreeRTOS 提供的「卫生间门锁」。缓存同时被收帧任务（写）和 BLE 任务（读）访问，
 *   不加锁就可能出现「读到改了一半的数据」的错乱（竞态）。规矩：xSemaphoreTake() 拿到锁才能动数据，
 *   用完 xSemaphoreGive() 归还。
 * - SemaphoreHandle_t：FreeRTOS 信号量/互斥锁共用的句柄类型。
 * - static constexpr：编译期常量。缓存数组大小必须编译期定死，嵌入式里避免运行时动态分配内存（碎片化风险）。
 * - extern：声明「这个全局变量定义在某个 .cpp 里」，让其他文件共享同一份，而不是各留一份拷贝。
 * - 引用型输出参数（uint32_t& out）：C++ 的传引用，函数直接往调用者的变量里写结果，相当于「多个返回值」。
 */
#pragma once
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "rc_ble.h"

// 缓存槽位上限：车上的报文 ID 有上百种，128 个槽位按经验够放「值得关注」的所有 ID；数组大小编译期定死，运行期零内存分配。
static constexpr size_t kMaxCanFrameCacheSize = 128;

/**
 * @brief Single cached CAN frame entry.
 *
 * Stores the most recently observed payload for a specific CAN identifier and
 * frame format combination. Each entry represents one logical frame source in
 * the cache and keeps enough metadata for consumers to determine whether the
 * slot is populated and how fresh the data is.
 */
struct CanFrameCacheEntry {
	// 报文 ID：这帧数据「是什么」的编号（标准帧 0~0x7FF，扩展帧 0~0x1FFFFFFF）。
	uint32_t identifier;
	// 是否扩展帧：true = 29 位 ID 的扩展帧，false = 11 位 ID 的标准帧；同一数值的 ID 在两种格式下视为两条不同数据。
	bool isExtended;
	// DLC：本帧数据场的有效字节数（0~8）。
	uint8_t dlc;
	// 数据场快照：该 ID 最新一帧的载荷（不足 8 字节的高位补 0，见 can_frame_cache.cpp 的写入逻辑）。
	uint8_t data[8];
	// 最后一次更新时刻，单位毫秒（取自 Arduino 的 millis()：开机以来经过的毫秒数），可用来判断数据是否过期。
	uint32_t lastUpdatedMs;
	// 该槽位是否装着有效数据（初始化后/未填充的槽位为 false，查找和读取都会跳过它）。
	bool valid;
	// 待发标记：缓存更新后置 true；BLE 任务取走并发出后清 false。它实现「每帧新数据至少通知手机一次」的语义。
	bool pendingNotify;
};

/**
 * @brief Fixed-capacity global cache for the latest CAN frames.
 *
 * The cache is implemented as a static array to avoid heap allocations at
 * runtime. Access is protected by a FreeRTOS mutex because the cache is shared
 * across multiple tasks.
 */
struct CanFrameCache {
	// 固定大小的槽位数组：容量编译期定死、不碰堆内存（嵌入式中动态分配会带来碎片和不确定性）。
	CanFrameCacheEntry entries[kMaxCanFrameCacheSize];
	// 已占用槽位数（0~kMaxCanFrameCacheSize）：有效数据永远排在数组前 count 个，查找/轮询只扫这一段。
	size_t count;
	// 保护整个缓存的互斥锁：动 count 或 entries 里任何数据前必须先拿锁（can_tasks.cpp 写、rc_ble_tasks.cpp 读都遵守）。
	SemaphoreHandle_t mutex;

	// 全量轮询取一帧（手机端「全部转发」模式用）：从游标 cursor 处开始绕圈扫描，找到第一条「有效且待发」的帧
	// 复制出去，并清掉它的待发标记。
	// 参数 cursor：轮询游标（引用传递，调用方保存、本函数推进），保证 128 个槽位被公平轮到，不会总发同一个 ID；
	//       outFramePid：[出参] 选中帧的报文 ID；
	//       outFrameData：[出参] 8 字节载荷缓冲（不足 8 字节的部分是缓存里的补 0 值）。
	// 返回值：true = 取到一帧；false = 当前没有待发帧或拿锁失败。
	bool getNextCachedFrame(
		size_t& cursor,
		uint32_t& outFramePid,
		uint8_t (&outFrameData)[8]);

	// 按手机点名的 PID 取一帧（过滤模式用）：在缓存中找「ID 等于 requestedPid.pid 且有效且待发」的条目，
	// 命中就复制并清待发标记。
	// 参数 requestedPid：手机经 BLE 下发的「想看哪个报文 ID」的请求（定义见 rc_ble.h，含 pid 与启用标志）；
	//       outFramePid / outFrameData：[出参] 含义同上。
	// 返回值：true = 命中并取走；false = 该 PID 暂无新数据（发送节奏/轮询调度由调用方 rc_ble_tasks 负责）。
	bool getNextRequestedCachedFrame(
		const RequestedPid& requestedPid,
		uint32_t& outFramePid,
		uint8_t (&outFrameData)[8]);
};

// 全局唯一的缓存实例：变量本体定义在 can_frame_cache.cpp，extern 声明让其他文件（如 rc_ble_tasks.cpp）共享同一份。
extern CanFrameCache g_canFrameCache;

// 初始化缓存：创建互斥锁并把所有槽位清空（实现见 can_frame_cache.cpp）。上电后调用一次。
void initCanFrameCache();
// 收到新帧时更新缓存（can_tasks.cpp 的收帧任务每帧调用）：按「报文 ID + 帧格式」定位条目，没有就开新槽，覆盖写入最新数据。
// 参数：identifier = 报文 ID；isExtended = 是否扩展帧；dlc = 数据场字节数（超过 8 按 8 处理）；data = 数据字节指针（可为空）。
// 返回值：true = 写入成功；false = 拿锁失败或 128 个槽位已满（该帧被丢弃）。
bool updateCanFrameCache(uint32_t identifier, bool isExtended, uint8_t dlc, const uint8_t* data);
// 只读窥视一帧（报警/遥测链路用）：按「报文 ID + 帧格式」找最新条目并拷贝出来，
// 不清待发标记——与上面两个 getNext* 的「取走」不同，这是「看一眼」，随时可重复读。
// 参数：identifier = 报文 ID；isExtended = 是否扩展帧；outEntry = [出参] 条目快照。
// 返回值：true = 命中；false = 缓存里没有这个 ID 或拿锁失败（outEntry.valid=false）。
bool peekCanFrameByIdentifier(uint32_t identifier, bool isExtended, CanFrameCacheEntry& outEntry);