/*
 * gps_cache.h — GPS 数据的中转仓库：快照结构 + 带互斥锁的存取接口
 *
 * 数据流角色：gps_tasks.cpp 的后台任务解析出新数据后调用 update() 写入缓存；
 * rc_ble_tasks.cpp 打包 BLE 数据时调用 get() 取走。两个任务并发访问同一份数据，
 * 所以仓库自带互斥锁。数据的源头是 gps.h/gps.cpp 初始化的解析器 g_gps，
 * 数值的协议编码由 gps_helper.cpp 完成。
 *
 * 本文件用到的概念：
 * - 竞态与互斥锁(mutex)：多任务“同时”读写同一变量，可能读到半新半旧的数据；
 *   互斥锁=门禁：谁拿到锁谁才能动数据，用完立刻还锁，其他任务排队等待。
 * - FreeRTOS 信号量 API：SemaphoreHandle_t 是锁的句柄类型；xSemaphoreTake()
 *   拿锁、xSemaphoreGive() 还锁(使用处见 gps_cache.cpp)。
 * - struct(结构体)：把一组相关变量打包成一个新类型。GpsCache 是“一份 GPS
 *   快照”；GpsCacheStore 是“仓库本体”(快照+锁+同步计数+待发标志)。
 * - Fix 与 isValid：Fix=定位成功解算出位置；TinyGPSPlus 每类字段都有
 *   isValid() 表示“当前可信吗”，缓存里对应各 *Valid 布尔标志。
 * - uint8_t/uint16_t：定宽无符号整数；int8_t：8 位有符号整数(本文件只用到
 *   其低 3 位当计数器)；double/float：浮点数。
 */
#pragma once

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <TinyGPSPlus.h>

// 一份 GPS 数据快照。每个数据项都配一个 *Valid 布尔标志表示“该值可信吗”：
// 定位失效(Fix 丢失)时不覆盖旧值，消费者看标志就知道数据还能不能用。
struct GpsCache {
	// ---- UTC 时间(UTC=协调世界时，比北京时间慢 8 小时) ----
	bool timeValid;
	uint8_t hour;
	uint8_t minute;
	uint8_t second;
	uint16_t milliseconds;
	// hour/minute/second=时/分/秒；milliseconds=毫秒(TinyGPSPlus 内部按厘秒
	// (0.01 秒)存储，×10 转成毫秒，见 gps_cache.cpp)。

	// ---- UTC 日期 ----
	bool dateValid;
	uint16_t year;
	uint8_t month;
	uint8_t day;
	// year=完整年份(如 2026)；month/day=月/日。

	// ---- 位置：纬度/经度(单位：度；北纬、东经为正) + 定位质量 ----
	bool locationValid;
	double latitudeDeg;
	double longitudeDeg;
	TinyGPSLocation::Quality fixQuality;
	// fixQuality：定位质量枚举(无定位/GPS/DGPS/RTK…)，压成 2 位码的映射见
	// gps_helper.cpp 的 encodeRcFixQuality。
	
	// ---- 海拔(单位：米) ----
	bool altitudeValid;
	double altitudeMeters;
	
	// ---- 地面速度(单位：km/h) ----
	bool speedValid;
	double speedKmh;
	
	// ---- 航向(单位：度，0~360，正北=0，顺时针增大) ----
	bool courseValid;
	double courseDeg;
	
	// ---- 参与定位的卫星数(普通 3D 定位至少需 4 颗) ----
	bool satellitesValid;
	uint8_t satellites;
	
	// ---- 精度因子(无量纲，越小越准)：HDOP 水平 / VDOP 垂直，含义见 gps.h ----
	bool hdopValid;
	float hdop;
	
	bool vdopValid;
	float vdop;
	
};

// GPS 数据仓库：快照本体 + 保护它的互斥锁 + RaceChrono 同步计数 + 待发标志。
// 写方 gps_tasks.cpp 调 update()，读方 rc_ble_tasks.cpp 调 get()；
// 双方都必须先拿锁再动数据，保证并发安全。
struct GpsCacheStore {
	GpsCache cache;
	// 被保护的数据本体。
	SemaphoreHandle_t mutex;
	// 互斥锁句柄(FreeRTOS 类型)；initGpsCache() 创建，update()/get() 拿它当门禁。
	int8_t syncBits = 0;
	// 3 位滚动计数(0~7 循环)：日期/小时跳变时 +1；手机 RaceChrono 靠它察觉
	// “日期变了”需要重读(协议要求，参考 gps_cache.cpp 里的链接)。
	bool pendingNotify;
	// “时间字段有更新、还没被 BLE 任务取走”的待发标志。
	
	// 把解析器当前值刷进缓存(写操作，GPS 任务调用)；实现见 gps_cache.cpp。
	void update();
	// 取走一份待发的缓存拷贝(读操作，BLE 任务调用)；有新数据返回 true。
	bool get(GpsCache& o_cache, int8_t& o_syncBits);
};

// 全局唯一的仓库实例(定义在 gps_cache.cpp)，GPS 任务与 BLE 任务共用。
extern GpsCacheStore g_gpsCacheStore;

/**
 * @brief 初始化 GPS 缓存：创建互斥锁(实现见 gps_cache.cpp，可安全重复调用)。
 */
void initGpsCache();
