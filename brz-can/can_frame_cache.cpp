/* can_frame_cache.cpp — 最新帧缓存的实现：一张「按报文 ID 索引的最新值表」。
 *
 * 数据流角色：链路「车辆 CAN 总线 → can_bus → can_tasks → can_frame_cache → rc_ble_tasks → BLE → 手机」的中转站（实现文件）。
 * 写入口：updateCanFrameCache()，can_tasks.cpp 的收帧任务每收到一帧就调用；
 * 读出口：getNextCachedFrame()（全量轮询，「全部转发」模式下 rc_ble_tasks 用）和
 *         getNextRequestedCachedFrame()（按手机点名的 PID 查，过滤模式下用）。
 * 三个函数共用 g_canFrameCache.mutex 这一把互斥锁，保证收帧任务写、BLE 任务读互不踩踏。
 *
 * 本文件用到的单片机概念：
 * - 互斥锁的使用套路：xSemaphoreTake(锁, 等待时间) 上锁 → 尽快做完「读改写」→ xSemaphoreGive(锁) 解锁，必须成对出现；
 *   等待时间传 portMAX_DELAY 表示「拿不到锁就一直等到拿到」，绝不无锁碰共享数据。持锁时间越短，另一头等得越少。
 * - 竞态条件（race condition）：两个任务同时读写同一块内存导致的错乱（比如读到改了一半的数据）；互斥锁是嵌入式里最常用的防线。
 * - millis()：Arduino 提供，返回开机以来经过的毫秒数（约 49.7 天回绕一次），这里给每帧盖「最后更新时间」戳。
 * - memcpy / memset：按字节整块拷贝/清零内存的标准库函数，处理定长缓冲区比手写循环更快更不易错。
 * - static 函数：仅本 .cpp 可见的「私有函数」，不污染全局命名空间。
 * - 线性查找：从前往后逐个比对。128 个槽位最多比 128 次，在 240MHz 的 ESP32-S3 上耗时可忽略，不必上哈希表。
 */
#include "can_frame_cache.h"
#include <Arduino.h>
#include "esp_log.h"

static const char *TAG = "can_frame_cache";
// 日志标签：ESP_LOGx 宏输出时标明这条日志来自哪个模块。

/**
 * @brief Global CAN frame cache shared across tasks.
 *
 * This object holds all cached CAN frames and the mutex used to protect
 * concurrent access.
 */
// 全局缓存实例（can_frame_cache.h 里 extern 声明的那个）：整个固件仅此一份，所有任务共享。
CanFrameCache g_canFrameCache;

/**
 * @brief Find an existing cache entry by CAN identifier and frame format.
 *
 * Performs a linear search through the active portion of the cache and returns
 * the first valid entry whose identifier and standard/extended flag match the
 * requested key.
 *
 * @param identifier CAN identifier to search for.
 * @param isExtended True for extended 29-bit frames, false for standard 11-bit frames.
 * @return Pointer to the matching cache entry, or nullptr if no entry exists.
 */
// 中文小结：按「报文 ID + 是否扩展帧」在已用槽位里线性查找；返回命中条目的指针，没找到返回 nullptr
// （C++ 的「空指针」，表示「没有」）。调用约定：必须在已持有互斥锁的情况下调用（本文件的两个调用方都先拿了锁）。
static CanFrameCacheEntry* findCacheEntry(uint32_t identifier, bool isExtended) {
	// 只扫前 count 个槽位：后面的槽从没用过，扫了也是白扫。
	for (size_t i = 0; i < g_canFrameCache.count; i++) {
		CanFrameCacheEntry& entry = g_canFrameCache.entries[i];
		// 命中条件：槽位有效 + 报文 ID 相同 + 帧格式相同（标准/扩展视为两种身份）。
		if (entry.valid && entry.identifier == identifier && entry.isExtended == isExtended) {
			return &entry;
		}
	}
	// 找遍也没命中：调用方 updateCanFrameCache() 会新开一个槽位。
	return nullptr;
}

/**
 * @brief Initialize the global CAN frame cache.
 *
 * Creates the cache mutex on first use, resets the entry count, and clears all
 * cache slots back to an empty state.
 */
void initCanFrameCache() {
	// 互斥锁只在第一次调用时创建（xSemaphoreCreateMutex() 返回锁句柄）；重复创建会泄漏旧锁，导致各任务各锁各的。
	if (g_canFrameCache.mutex == nullptr) {
		g_canFrameCache.mutex = xSemaphoreCreateMutex();
	}
	// 已用槽位数清零：效果上等于把缓存清空。
	g_canFrameCache.count = 0;
	// 把 128 个槽位逐个擦干净：valid=false 之后，查找与读取函数都会跳过它们。
	for (size_t i = 0; i < kMaxCanFrameCacheSize; i++) {
		g_canFrameCache.entries[i].valid = false;
		g_canFrameCache.entries[i].lastUpdatedMs = 0;
		g_canFrameCache.entries[i].dlc = 0;
		g_canFrameCache.entries[i].identifier = 0;
		g_canFrameCache.entries[i].isExtended = false;
		// 数据场 8 字节全部清 0：避免残留上电前的随机值造成误读。
		memset(g_canFrameCache.entries[i].data, 0, sizeof(g_canFrameCache.entries[i].data));
	}
	// 信息级日志：缓存就绪（文案里的 CAM 是 CAN 的历史笔误，不影响功能）。
	ESP_LOGI(TAG, "CAM frame cache ready");
}

/**
 * @brief Insert or update a cached CAN frame.
 *
 * Looks up an existing cache entry for the given CAN identifier and frame
 * format. If none exists, a new entry is allocated from the next free slot.
 * The payload bytes, DLC, and last-seen timestamp are then updated while the
 * cache mutex is held.
 *
 * @param identifier CAN identifier of the received frame.
 * @param isExtended True for extended 29-bit frames, false for standard 11-bit frames.
 * @param dlc Data length code of the received frame. Values greater than 8 are clamped to 8.
 * @param data Pointer to the frame payload bytes. May be nullptr when dlc is 0.
 * @return true if the cache entry was updated successfully, or false if the mutex could not be taken or the cache is full.
 */
bool updateCanFrameCache(uint32_t identifier, bool isExtended, uint8_t dlc, const uint8_t* data) {
	// 上锁：接下来「查找 → 写槽位」是一组不可拆的动作，中途绝不能让 BLE 读取任务插进来看见半新半旧的数据。
	// portMAX_DELAY = 拿不到锁就永久等；返回 pdTRUE 才算真正拿到锁。
	if (xSemaphoreTake(g_canFrameCache.mutex, portMAX_DELAY) != pdTRUE) {
		return false;
	}

	// 先找这个 ID 有没有旧条目（有就覆盖，没有就新建）。
	CanFrameCacheEntry* entry = findCacheEntry(identifier, isExtended);
	if (entry == nullptr) {
		// 缓存满（128 个不同 ID 都用完了）：解锁并返回 false，新 ID 直接丢弃——本缓存不做「淘汰最旧」的策略，用简单换确定性。
		if (g_canFrameCache.count >= kMaxCanFrameCacheSize) {
			xSemaphoreGive(g_canFrameCache.mutex);
			return false;
		}
		// 从数组尾部领一个空槽：count++ 是「先取值再自增」，entry 因此指向刚腾出来的槽；
		// 新条目先填 identifier 和 isExtended 这两个「身份」字段。
		entry = &g_canFrameCache.entries[g_canFrameCache.count++];
		entry->identifier = identifier;
		entry->isExtended = isExtended;
	}

	// DLC 超过 8 的异常帧按 8 钳位：经典 CAN 数据场最多 8 字节，防御异常设备发来的坏帧。
	entry->dlc = dlc > 8 ? 8 : dlc;
	// 先清 0 再拷贝：缓存里永远存满 8 字节，读取方只管 memcpy 8 字节，不用关心 DLC 大小。
	memset(entry->data, 0, sizeof(entry->data));
	// 指针为空或 DLC=0（无数据帧）就保持全 0，不拷贝。
	if (data != nullptr && entry->dlc > 0) {
		memcpy(entry->data, data, entry->dlc);
	}
	// 盖时间戳：millis() = 开机以来的毫秒数，上层可据此判断这帧数据多久没更新了。
	entry->lastUpdatedMs = millis();
	// 标记槽位有效：这帧数据从此对读取方可见。
	entry->valid = true;
	// 挂上「待发」标记：BLE 打包任务轮询时会取走这帧发给手机，发完再把标记清掉。
	entry->pendingNotify = true;

	// 解锁：缓存已改完，放等待中的任务进来。
	xSemaphoreGive(g_canFrameCache.mutex);
	return true;
}

/**
 * @brief Claim the next pending cached CAN frame in allow-all mode.
 *
 * Iterates through the cache in a round-robin fashion using the provided
 * cursor and selects the next entry that is both valid and marked
 * `pendingNotify`.
 *
 * On selection, the frame data is copied to the output parameters and the
 * entry's `pendingNotify` flag is cleared before returning. This implements a
 * best-effort "claim on selection" model (latest-value semantics).
 *
 * The cursor is advanced to ensure fair traversal across all cached entries.
 *
 * The operation is protected by the cache mutex to ensure safe concurrent
 * access from multiple tasks. The mutex is held only for the duration of
 * selection and copy.
 *
 * @note If the subsequent BLE notify fails, the update may be lost because the
 *       entry has already been claimed (pending flag cleared). This is
 *       intentional for freshness-first behavior.
 *
 * @param cursor          In/out cursor used for round-robin traversal.
 * @param outFramePid     Output CAN identifier of the selected frame.
 * @param outFrameData    Output buffer (8 bytes) containing frame payload.
 * @return true if a pending frame was found and claimed, false otherwise.
 */
// 中文小结：全量轮询取帧（「全部转发」模式）。游标 cursor 由调用方持有（引用传入），从上次停下的位置继续绕圈扫，
// 找到第一条「有效且待发」的帧 → 复制给调用方 → 清掉它的待发标记 → 游标指向下一槽；一整圈没有就返回 false。
// 「CanFrameCache::」前缀表示这是结构体 CanFrameCache 的成员函数，体内直接访问自己的 entries/count/mutex。
bool CanFrameCache::getNextCachedFrame(
	size_t& cursor,
	uint32_t& outFramePid,
	uint8_t (&outFrameData)[8]) {
	// 上锁：保护「扫描 + 复制 + 清标记 + 推进游标」这组动作的完整性（成员函数里的 mutex 即 g_canFrameCache.mutex）。
	if (xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) {
		return false;
	}

	bool found = false;

	// 缓存空就直接返回 false。
	if (count > 0) {
		// 游标越界（例如槽位被重置过）就回到 0，从头再扫。
		if (cursor >= count) {
			cursor = 0;
		}

		// 最多看 count 个槽位：(cursor + checked) % count 让扫描越过数组尾后绕回开头，形成环。
		for (size_t checked = 0; checked < count; ++checked) {
			const size_t index = (cursor + checked) % count;
			// 跳过两类槽：无效槽、已发过的数据（待发标记为 false）。
			if (!entries[index].valid || !entries[index].pendingNotify)
				continue;

			// 命中：复制报文 ID 和 8 字节载荷（固定拷 8 字节，缓存里不足的部分本来就是 0）。
			outFramePid = entries[index].identifier;
			memcpy(outFrameData, entries[index].data, 8);
			// 清待发标记 = 「取走即认领」：哪怕之后 BLE 发送失败也不补发——宁可丢一拍，也要保最新值、不积压。
			// mark cache entry seen
			entries[index].pendingNotify = false;
			// 游标指向命中槽的下一个：下次调用从这里继续，保证每个 ID 雨露均沾。
			cursor = (index + 1) % count;
			// 一次调用只取一帧：发送节奏由调用方（rc_ble_tasks）控制。
			found = true;
			break;
		}
	}

	// 解锁，把扫描结果 found 返回给调用方。
	xSemaphoreGive(mutex);
	return found;
}

/**
 * @brief Claim the cached CAN frame for a requested PID.
 *
 * Searches the cache for a valid entry matching the requested PID that is
 * marked `pendingNotify`. If found, copies the identifier and payload into
 * the output parameters and clears the entry's `pendingNotify` flag.
 *
 * Scheduling (e.g., round-robin or interval selection) is handled by the
 * caller (e.g., PidFilterState). This function performs lookup + claim only.
 *
 * The operation is protected by the cache mutex to ensure safe concurrent
 * access from multiple tasks.
 *
 * @note Uses best-effort "claim on selection" semantics. If the subsequent
 *       BLE notify fails, the update may be dropped.
 *
 * @param requestedPid   Requested PID to look up in the cache.
 * @param outFramePid    Output CAN identifier of the selected frame.
 * @param outFrameData   Output buffer (8 bytes) containing frame payload.
 * @return true if a matching pending frame was found and claimed, false otherwise.
 */
// 中文小结：按手机点名的 PID 精确取帧（过滤模式）。遍历缓存找「ID == requestedPid.pid 且有效且待发」的条目，
// 命中就复制并清待发标记；没命中返回 false。「什么时候轮到哪个 PID」的调度由调用方（rc_ble_tasks 的 PidFilterState）负责，
// 本函数只做「查 + 取」。
bool CanFrameCache::getNextRequestedCachedFrame(
	const RequestedPid& requestedPid,
	uint32_t& outFramePid,
	uint8_t (&outFrameData)[8]) {
	if (xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) {
		return false;
	}

	bool found = false;

	// 上锁后线性扫全部已用槽位（最多 128 个）。
	for (size_t cacheIndex = 0; cacheIndex < count; ++cacheIndex) {
		// 跳过无效槽。
		if (!entries[cacheIndex].valid) continue;

		// 过滤条件：ID 必须等于请求的 pid，且必须有待发数据；这里没比较 isExtended（过滤模式只按 pid 点名）。
		if (entries[cacheIndex].identifier != requestedPid.pid || !entries[cacheIndex].pendingNotify)
			continue;

		// 命中：复制 ID 和 8 字节载荷。
		outFramePid = entries[cacheIndex].identifier;
		memcpy(outFrameData, entries[cacheIndex].data, 8);
		// 清待发标记（同样「取走即认领」，BLE 发送失败不补发）。
		// mark cache entry seen
		entries[cacheIndex].pendingNotify = false;
		found = true;
		break;
	}

	// 解锁并返回是否命中。
	xSemaphoreGive(mutex);
	return found;
}

/**
 * @brief 只读窥视：按报文 ID 取最新帧快照（不清待发标记、不影响 BLE 链路）。
 *
 * 与 getNextCachedFrame()/getNextRequestedCachedFrame() 的区别：那两个是
 * 「取走」语义（清 pendingNotify，供 BLE 发送），本函数是「看一眼」语义——
 * 供报警/遥测链路等旁观者重复读取同一个 ID 的最新值，绝不干扰 BLE 发送节奏。
 *
 * @param identifier  要查的报文 ID（如 0x345 水温油温帧）。
 * @param isExtended  是否扩展帧（与写入时的标记匹配）。
 * @param outEntry    [出参] 命中时拷贝出的条目快照（含 data[8]/lastUpdatedMs/valid）。
 * @return true = 命中且拷贝成功；false = 该 ID 不在缓存里或拿锁失败（outEntry.valid=false）。
 */
bool peekCanFrameByIdentifier(uint32_t identifier, bool isExtended, CanFrameCacheEntry& outEntry) {
	// 先把出参标成无效：后面任何提前返回路径都保持「未命中」语义。
	outEntry.valid = false;
	// 拿锁：读取期间写任务可能正在覆盖同一槽位，不锁会读到半新半旧的 data[]。
	// 与 updateCanFrameCache() 的 portMAX_DELAY 不同，这里最多等 2ms——
	// 报警/遥测是旁观者，宁可这一拍拿不到数据，也不能拖慢 CAN 收帧任务。
	if (xSemaphoreTake(g_canFrameCache.mutex, pdMS_TO_TICKS(2)) != pdTRUE) {
		return false;
	}
	bool found = false;
	for (size_t i = 0; i < g_canFrameCache.count; i++) {
		CanFrameCacheEntry& entry = g_canFrameCache.entries[i];
		if (entry.valid && entry.identifier == identifier && entry.isExtended == isExtended) {
			outEntry = entry; // 整条快照拷贝（锁内拷贝，数据一致）
			found = true;
			break;
		}
	}
	xSemaphoreGive(g_canFrameCache.mutex);
	return found;
}