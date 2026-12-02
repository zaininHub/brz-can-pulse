/*
 * gps_cache.cpp — GPS 缓存的实现：建锁、解析 VDOP、把解析结果刷进缓存
 *
 * 数据流角色：gps_tasks.cpp 每解析完一条 NMEA 语句就调用 update()，本文件
 * 从 TinyGPSPlus 解析器(gps.h 声明、gps.cpp 定义的 g_gps 与 g_vdop)把时间/
 * 位置/速度/精度因子等拷进缓存，全程拿锁保护；rc_ble_tasks.cpp 调用 get()
 * 取走待发数据。把浮点压成协议整数的工作由 gps_helper.cpp 完成。
 *
 * 本文件用到的概念：
 * - 互斥锁与临界区：xSemaphoreTake(mutex, portMAX_DELAY)=拿锁(拿不到就无限
 *   等待)；xSemaphoreGive(mutex)=还锁。拿锁→读写→还锁之间的代码叫“临界区”，
 *   同一时刻只允许一个任务进入，防止数据被并发改坏。
 * - NMEA 语句家族：GGA=定位信息(时间/经纬度/卫星数/HDOP/海拔)；RMC=推荐
 *   最小定位信息(时间/日期/位置/速度/航向)；GSA=参与定位的卫星与精度因子
 *   (VDOP 在第 17 字段，绑定见 gps.cpp)。前缀 GN 表示多星座通用语句。
 * - TinyGPSPlus 取值模式：每类字段先 isValid() 判可信、再取值(如 kmph() 取
 *   km/h、centisecond() 取厘秒)；自定义字段 g_vdop 用 value() 取原始文本。
 * - atof：字符串转 float；std::isfinite：判断是否为正常数字(非 NaN/无穷)。
 */
#include "gps_cache.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "gps.h"
#include "esp_log.h"

static const char *TAG = "gps_cache";

// 定义 gps_cache.h 声明的全局仓库(成员取默认值：锁为空指针、计数为 0)。
GpsCacheStore g_gpsCacheStore;

/**
 * @brief 初始化 GPS 缓存子系统(程序启动时调用；重复调用安全)。
 *
 * 首次调用时创建互斥锁，此后 update()/get() 才能跨任务安全地读写缓存。
 */
/**
 * @brief Initializes the GPS cache subsystem.
 *
 * Creates the module mutex on first call so cache reads and writes can be
 * synchronized across tasks. Safe to call multiple times.
 */
void initGpsCache() {
	if (g_gpsCacheStore.mutex == nullptr) {
		g_gpsCacheStore.mutex = xSemaphoreCreateMutex();
		// xSemaphoreCreateMutex()：创建互斥锁并返回句柄。仅当锁还不存在(空指针
		// nullptr)时才创建，保证重复调用不会重复建锁。
	}
	ESP_LOGI(TAG, "GPS cache ready");
}

/**
 * @brief 从 TinyGPS 自定义字段解析当前的 VDOP(垂直精度因子，无量纲，越小越准)。
 *
 * 步骤：字段可用(g_vdop.isValid())→ 原始文本非空 → atof 转成 float →
 * 拒绝无穷/负值 → 输出。VDOP 来自 GNGSA 语句第 17 字段(绑定见 gps.cpp)。
 *
 * @param out 输出参数(引用)：解析成功时写入 VDOP 值。
 * @return true=解析出有效 VDOP；false=暂无可用值。
 */
/**
 * @brief Parses the current VDOP value from the GPS custom field.
 *
 * Validates that a VDOP string is present, converts it to float, and rejects
 * empty, infinite, or negative values.
 *
 * @param out Receives the parsed VDOP when successful.
 * @return true when a valid VDOP value was parsed.
 * @return false when no valid VDOP value is available.
 */
bool parseVdop(float& out) {
	if (!g_vdop.isValid()) {
		return false;
	}

	const char* raw = g_vdop.value();
	// 取字段原始文本(如 “1.7”)；const char*=指向只读字符串的指针。
	if (raw == nullptr || raw[0] == '\0') {
		// nullptr=空指针，'\0'=字符串结尾符：两者都说明没有数据可解析。
		return false;
	}

	const float value = atof(raw);
	// atof：ASCII to float，把文本转成浮点数。
	if (!std::isfinite(value) || value < 0.0f) {
		return false;
	}

	out = value;
	return true;
}

/**
 * @brief RaceChrono GPS 日期同步计数 +1(3 位回绕：7 再加 1 回到 0)。
 *
 * RaceChrono 的 GPS 时间特征值带一个 3 位同步计数：日期或小时变化时 +1，
 * 手机发现计数变了，就知道日期已跳变、需要重新读取日期。
 *
 * @param syncBits 当前计数值(只使用低 3 位)。
 * @return 加 1 并回绕到 0~7 范围后的新计数值。
 */
/**
 * @brief Advances the RaceChrono GPS date sync counter.
 *
 * The counter is a 3-bit rolling field used by the GPS time characteristic to
 * signal coarse date or hour changes.
 *
 * @param syncBits Current sync counter value.
 * @return Next counter value wrapped to 3 bits.
 */
int8_t incrementSyncBits(int8_t syncBits) {
	return static_cast<uint8_t>((syncBits + 1) & 0b111);
	// &0b111(二进制 111)=只保留低 3 位 → 实现 0~7 回绕；0b 前缀是二进制字面量。
}

/**
 * @brief 把解析器当前值刷进缓存(GPS 任务每解析完一条 NMEA 语句后调用)。
 *
 * 流程：拿锁 → 备份旧的时间/日期 → 逐项读取解析器(有效的字段才覆盖，
 * 无效的保留旧值)→ 按协议规则递增 RaceChrono 同步计数 → 时间有变化就置
 * “待发送”标志 → 还锁。随后 BLE 任务用 get() 取走新数据去发送。
 */
/**
 * @brief Refreshes the cached GPS cache from the latest parser state.
 *
 * Reads currently available GPS fields, preserves prior values when fields are
 * not valid, updates RaceChrono sync state, and marks the cache pending when
 * time data has advanced so a new BLE notification can be sent.
 */
void GpsCacheStore::update() {
    if (mutex == nullptr)
		return;
	
	if (xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE)
	// 拿锁(portMAX_DELAY=无限期等锁)；pdTRUE 是 FreeRTOS 的“成功”常量。
		return;

	const bool prevDateValid = cache.dateValid;
    const uint16_t prevYear = cache.year;
    const uint8_t prevMonth = cache.month;
    const uint8_t prevDay = cache.day;
	const bool prevTimeValid = cache.timeValid;
    const uint8_t prevHour = cache.hour;
    const uint8_t prevMinute = cache.minute;
    const uint8_t prevSecond = cache.second;
    const uint16_t prevMs = cache.milliseconds;
	// 先把旧的时间/日期存进 prev* 变量，读完新值后用来对比“有没有变化”。
	
	cache.timeValid = g_gps.time.isValid();
	// isValid()：TinyGPSPlus 的通用查询——“该字段当前是否有效可信”。
	if (cache.timeValid) {
		cache.hour = g_gps.time.hour();
		cache.minute = g_gps.time.minute();
		cache.second = g_gps.time.second();
		cache.milliseconds = g_gps.time.centisecond() * 10;
		// centisecond()=厘秒(0.01 秒)，×10 换算成毫秒。
	}
	
	cache.dateValid = g_gps.date.isValid();
	if (cache.dateValid) {
		cache.year = g_gps.date.year();
		cache.month = g_gps.date.month();
		cache.day = g_gps.date.day();
	}

	cache.locationValid = g_gps.location.isValid();
	// 下面各组字段模式相同：先写 *Valid 标志，字段有效才覆盖数值，
	// 无效时保留旧值，消费者靠标志判断可用性。
	if (cache.locationValid) {
		cache.latitudeDeg = g_gps.location.lat();
		cache.longitudeDeg = g_gps.location.lng();
	}

	if (cache.locationValid) {
		cache.fixQuality = g_gps.location.FixQuality();
		// 定位质量枚举(无定位/GPS/DGPS/RTK…)；→2 位码的映射见 gps_helper.cpp。
	}

	cache.altitudeValid = g_gps.altitude.isValid();
	if (cache.altitudeValid) {
		cache.altitudeMeters = g_gps.altitude.meters();
	}

	cache.speedValid = g_gps.speed.isValid();
	if (cache.speedValid) {
		cache.speedKmh = g_gps.speed.kmph();
		// kmph()：把速度换算成 km/h 的取值函数。
	}

	cache.courseValid = g_gps.course.isValid();
	if (cache.courseValid) {
		cache.courseDeg = g_gps.course.deg();
	}

	cache.satellitesValid = g_gps.satellites.isValid();
	if (cache.satellitesValid) {
		cache.satellites = g_gps.satellites.value();
		// 当前参与定位的卫星颗数(3D 定位至少需 4 颗)。
	}

	cache.hdopValid = g_gps.hdop.isValid();
	if (cache.hdopValid) {
		cache.hdop = g_gps.hdop.hdop();
		// hdop()：水平精度因子(HDOP)。
	}

	float vdop = 0.0f;
	// VDOP 是自定义字段(gps.cpp 绑定)，解析出有效值才覆盖(见 parseVdop)。
	if (parseVdop(vdop)) {
		cache.vdopValid = true;
		cache.vdop = vdop;
	}

	// Sync byte increments when time coarser than minute
	// https://github.com/aollin/racechrono-ble-diy-device?tab=readme-ov-file#gps-time-characteristic-uuid-0x0004
	// 时间有效且日期/小时发生跳变(或从无效变有效)时，同步计数 +1；
	// 手机 RaceChrono 由此感知“跨天/跨小时”并重新读取日期。
	if (cache.timeValid && cache.dateValid &&
		(!prevTimeValid || !prevDateValid ||
		cache.hour != prevHour ||
		cache.day != prevDay ||
		cache.month != prevMonth ||
		cache.year != prevYear)) {
			syncBits = incrementSyncBits(syncBits);
		}

	pendingNotify =
        cache.timeValid &&
        (!prevTimeValid ||
         cache.hour != prevHour ||
         cache.minute != prevMinute ||
         cache.second != prevSecond ||
         cache.milliseconds != prevMs);
	// 只要时间任一字段变了(哪怕只是毫秒)，就标记“有新数据待 BLE 发送”。
	
	xSemaphoreGive(mutex);
	// 还锁，临界区结束。
}

/**
 * @brief 取走待发送的 GPS 缓存(BLE 任务调用)。
 *
 * 有待发数据时：把整份缓存拷贝给 o_cache、同步计数拷给 o_syncBits，并清掉
 * 待发标志(同一份新数据只发一次)；没有则返回 false。拷贝全程在锁内完成，
 * 保证拿到的是完整一致的一份快照。
 *
 * @param o_cache 输出参数(引用)：成功时接收缓存快照的拷贝。
 * @param o_syncBits 输出参数(引用)：成功时接收当前 3 位同步计数。
 * @return true=取到新数据；false=暂无新数据或锁未初始化。
 */
/**
 * @brief Retrieves the latest pending GPS cache and RaceChrono sync state.
 *
 * Returns a copy of the cached cache only when new time-based data is marked
 * pending. When successful, the current date sync bits are also returned for
 * GPS time characteristic encoding. Once returned, the pending flag is cleared
 * so the same cache is not sent repeatedly.
 *
 * @param o_cache Receives the latest cache when available.
 * @param o_syncBits Receives the current 3-bit RaceChrono date sync counter.
 * @return true when a new cache was returned.
 * @return false when no new cache is pending or the store is not ready.
 */
bool GpsCacheStore::get(GpsCache& o_cache, int8_t& o_syncBits) {
	if (mutex == nullptr)
		return false;

    if (xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE)
    // 拿锁进入临界区：防止读取期间 GPS 任务恰好改写数据(读到半新半旧)。
		return false;

	bool updated = false;

	if (pendingNotify == true) {
		o_cache = cache;
		o_syncBits = syncBits;
		updated = true;
		pendingNotify = false;
		// 取走即清标志，避免同一份新数据被重复发送。
	}
		
	xSemaphoreGive(mutex);
	// 还锁。
	return updated;
}