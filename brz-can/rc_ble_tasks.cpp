/* rc_ble_tasks.cpp — 数据汇聚与发送：定时从两个缓存取最新数据，打包成 RaceChrono DIY BLE
 * 协议报文，经 BLE notify 实时推给手机 RaceChrono 计时 App。
 *
 * 数据流位置：
 *   车辆 CAN 总线 → can_tasks → can_frame_cache（缓存，can_frame_cache.cpp）─┐
 *   GPS 模块 → gps_tasks → gps_cache（缓存，gps_cache.cpp）─────────────────┼→ 本文件 3 个任务
 *   手机 BLE 订阅请求 → rc_ble.cpp 收包解析 → 队列 ─────────────────────────┘
 * 分工：rc_ble.cpp 负责 BLE 服务器/特征/连接事件；rc_ble_helper.cpp 负责协议字节
 * 的打包与解析；本文件只负责"何时取数、取哪条、推不推"的调度逻辑。
 *
 * 本文件创建的 3 个常驻 FreeRTOS 任务：
 *   1. raceChronoCanFilterRequestTask — 消费手机发来的"订阅哪些 CAN 通道"请求，更新过滤器；
 *   2. raceChronoCanNotifyTask — 把 can_frame_cache 里最新的 CAN 帧推给手机（特征 0x0001）；
 *   3. raceChronoGpsNotifyTask — 把 gps_cache 里最新的 GPS 快照推给手机（特征 0x0003/0x0004）。
 *
 * 涉及的概念（代码首次出现处另有就地解释）：
 * - FreeRTOS 任务：类似"轻量级线程"的并发单元；每个任务=一个永不返回的函数+独立栈。
 * - xTaskCreate(函数, 名字, 栈大小, 参数, 优先级, 句柄)：创建任务。栈按字节计
 *   （4096=4KB，局部变量和函数调用都住在这里，太小会栈溢出重启）；优先级数字大者优先。
 * - 任务优先级与调度：FreeRTOS 按优先级抢占调度；ESP32-S3 双核，默认不钉核时任务
 *   会在两核间自由迁移（oil_sensor.cpp 里能见到钉核版本 xTaskCreatePinnedToCore）。
 * - vTaskDelay(pdMS_TO_TICKS(毫秒))：让当前任务睡一会儿、把 CPU 让给别的任务；
 *   pdMS_TO_TICKS 把毫秒换算成调度器心跳"节拍"(tick)。死循环任务不睡会触发看门狗
 *   复位并饿死其他任务。（另有 vTaskDelayUntil：睡到下一个绝对周期时刻，适合严格
 *   等间隔的周期任务，本文件没有用到。）
 * - 队列 Queue / xQueueReceive：FreeRTOS 提供的线程安全先进先出管道，任务间传数据
 *   的标准做法；取空时可无限等待（portMAX_DELAY），等待中任务睡着、不耗 CPU。
 * - 互斥锁 Mutex / xSemaphoreTake / xSemaphoreGive：保证同一时刻只有一个任务动共享
 *   数据；Take=上锁（被占则等待），Give=解锁归还，两者必须配对使用。
 * - volatile：修饰"随时会被其他任务/中断改写"的变量，禁止编译器把它缓存进寄存器，
 *   强制每次都从内存现读。
 * - RaceChrono DIY BLE 协议：手机 App 约定好的二进制报文格式。固件暴露 BLE 服务
 *   0x1FF8，下挂 4 个特征（characteristic，可理解为带 UUID 编号的数据通道）：
 *   0x0001=CAN 数据（设备→手机，13 字节/帧）、0x0002=CAN 订阅/过滤请求（手机→设备）、
 *   0x0003=GPS 主报文（20 字节）、0x0004=GPS 日期时间（3 字节）。各报文逐字节布局
 *   在用到的地方解释，实现细节见 rc_ble_helper.cpp。
 */
#include "rc_ble_tasks.h"
#include <cstdlib>
#include "rc_ble.h"
#include "rc_ble_helper.h"
#include "gps_helper.h"
#include "can_frame_cache.h"
#include "gps_cache.h"
#include "esp_log.h"

// 日志模块标签：ESP_LOGI/ESP_LOGE 打日志时会带上它，串口监视器里便于区分是哪个模块在说话。
static const char *TAG = "rc_ble_tasks";

// 三个任务函数的"前向声明"：先告诉编译器这些函数在文件下方有定义，上面的
// startRaceChronoTasks() 才能引用它们。static = 仅本文件可见，不污染全局命名空间。
static void raceChronoCanFilterRequestTask(void*);
static void raceChronoCanNotifyTask(void*);
static void raceChronoGpsNotifyTask(void*);

/* 创建 3 个 RaceChrono 任务后立即返回（任务从此由 FreeRTOS 调度器接管，后台常驻）。
 * 在 brz-can.ino 的 setup() 中调用一次。xTaskCreate 参数逐个说明：
 *   任务函数指针、"任务名"（调试器/崩溃日志里显示）、栈大小（字节，4096=4KB）、
 *   传给任务函数的参数（本处不用，nullptr）、优先级（取 rc_ble_tasks.h 里的常量）、
 *   任务句柄（不需要拿回时传 nullptr）。
 */
void startRaceChronoTasks() {
	// 任务 1：CAN 过滤请求处理，优先级 2（三者最低——它几乎全程睡觉等队列，不占 CPU）。
	xTaskCreate(raceChronoCanFilterRequestTask, "RaceChronoCanFilterRequest", 4096, nullptr, PRIO_BLE_CAN_FILTER, nullptr);
	// 任务 2：CAN 数据推送（手机订阅什么就发什么），优先级 3。
	xTaskCreate(raceChronoCanNotifyTask, "RaceChronoCanNotify", 4096, nullptr, PRIO_BLE_CAN_NOTIFY, nullptr);
	// 任务 3：GPS 数据推送，优先级 4（三者最高，GPS 时刻信息影响计时精度）。
	xTaskCreate(raceChronoGpsNotifyTask, "RaceChronoGpsNotify", 4096, nullptr, PRIO_BLE_GPS_NOTIFY, nullptr);
}

/* 【新手导读】任务 1：处理手机发来的 CAN 订阅（过滤）请求 —— 事件驱动，有请求才醒。
 *
 * 来龙去脉：手机往 BLE 特征 0x0002 写一段字节，rc_ble.cpp 的 onWrite 回调收到后调
 * rc_ble_helper.cpp 的 parseFilterRequest() 解析成 RcFilterRequest 结构体，塞进
 * 队列 g_rcPidFilterRequestQueue（定义在 rc_ble.cpp）。本任务是队列的消费端：
 * 取一条请求 → 给共享的过滤状态 g_rcPidFilterState 上锁 → 按命令改状态 → 解锁。
 * 过滤状态决定任务 2 推送哪些 CAN 帧，三种命令：
 *   DenyAll=全部拒绝；AllowAll=全部放行（intervalMs=手机要求的最小重发间隔，毫秒）；
 *   AllowOnePid=只放行一个指定 PID（PID 即 CAN 帧 ID，可理解为车辆某项数据的"频道号"）。
 * 下方英文注释是原始设计说明（谁改状态、怎么加锁、怎么调度），事实以此为准。
 *
 * 参数：pvParameters —— xTaskCreate 传入的通用参数，本任务不用，(void) 化掉消除编译警告。
 * 返回值：无。任务函数永不返回：外面套 while(true) 常驻循环。
 */
/**
 * @brief FreeRTOS task responsible for applying incoming RaceChrono filter requests.
 *
 * This task blocks on `g_rcPidFilterRequestQueue` and updates the shared
 * RaceChrono PID filter state whenever the client sends a new filter command.
 * Supported commands are:
 * - `DenyAll`: disable allow-all mode and clear the requested PID list.
 * - `AllowAll`: enable allow-all mode with the requested interval and clear
 *   any previously requested specific PIDs.
 * - `AllowOnePid`: disable allow-all mode and append a single requested PID
 *   with its transmission interval to the request list.
 *
 * State updates are protected by the filter state's internal mutex so the
 * notify task can safely snapshot and consume the configuration from another
 * FreeRTOS task.
 *
 * Scheduling notes:
 * - Newly added specific PIDs are initialized with `nextDueMs = millis()` so
 *   they are eligible for transmission immediately.
 * - The task itself is event-driven and does not perform periodic polling;
 *   it wakes only when a new queue entry is received.
 *
 * @param pvParameters Unused FreeRTOS task parameter.
 */
static void raceChronoCanFilterRequestTask(void* pvParameters) {
	(void)pvParameters;
	// 一条过滤请求的暂存变量；{} = 所有字段清零初始化（C++ 的值初始化写法）。
	RcFilterRequest request{};

	// 任务主循环：FreeRTOS 任务函数不允许返回，用 while(true) 常驻。
	while (true) {
		// 阻塞式从队列取一条请求：队列空则本任务休眠、让出 CPU；portMAX_DELAY=无限
		// 等到有数据为止（所以这里不需要额外 vTaskDelay，不会空转烧 CPU）。
		// pdTRUE 是 FreeRTOS 表示"成功"的返回值；取失败（罕见）就跳过本轮重来。
		if (xQueueReceive(g_rcPidFilterRequestQueue, &request, portMAX_DELAY) != pdTRUE) {
			continue;
		}

		// 给共享过滤状态上互斥锁：锁被别的任务占着就一直等（portMAX_DELAY）。
		// 互斥锁保证"这里改状态"与任务 2 的"读状态快照"不同时发生，数据不会改到一半被读走。
		if (xSemaphoreTake(g_rcPidFilterState.mutex, portMAX_DELAY) != pdTRUE) {
			continue;
		}

		// 按请求里的命令字分派（命令枚举定义在 rc_ble_helper.h 的 RcFilterCommand）。
		switch (request.command) {
		// 命令 0 DenyAll：全部拒绝——清掉放行开关、间隔归零、16 个 PID 槽位逐个清空。
		case RcFilterCommand::DenyAll:
			g_rcPidFilterState.allowAll = false;
			g_rcPidFilterState.allowAllIntervalMs = 0;
			g_rcPidFilterState.requestedPidCount = 0;
			// RequestedPid{} 是"全零值"：逐槽位清空等于撤销全部已订阅 PID。
			for (size_t i = 0; i < kMaxRequestedPids; ++i) {
				g_rcPidFilterState.requestedPids[i] = RequestedPid{};
			}
			ESP_LOGI(TAG, "RaceChrono filter updated: deny all");
			break;

		// 命令 1 AllowAll：全部放行；allowAllIntervalMs=手机要求的最小重发间隔（毫秒）。
		case RcFilterCommand::AllowAll:
			g_rcPidFilterState.allowAll = true;
			g_rcPidFilterState.allowAllIntervalMs = request.intervalMs;
			g_rcPidFilterState.requestedPidCount = 0;
			ESP_LOGI(
				TAG, 
				"RaceChrono filter updated: allow all: interval=%u ms",
				static_cast<unsigned>(request.intervalMs));
			break;

		// 命令 2 AllowOnePid：进入"点名模式"——只放行手机逐个点名的 PID。
		case RcFilterCommand::AllowOnePid:
			g_rcPidFilterState.allowAll = false;
			g_rcPidFilterState.allowAllIntervalMs = 0;
			// 列表容量上限 kMaxRequestedPids=16（见 rc_ble.h）；满了只能拒收并打错误日志。
			if (g_rcPidFilterState.requestedPidCount >= kMaxRequestedPids) {
				ESP_LOGE(TAG, "RaceChrono filter request ignored: requested PID list full");
				break;
			}

			// 组装一条"活跃 PID"记录（active=true 表示仍在订阅中），追加到列表尾部。
			RequestedPid requestedPid{};
			requestedPid.pid = request.pid;
			requestedPid.active = true;

			g_rcPidFilterState.requestedPids[g_rcPidFilterState.requestedPidCount] = requestedPid;
			++g_rcPidFilterState.requestedPidCount;

			ESP_LOGI(
				TAG,
				"RaceChrono filter updated: allow pid=0x%08lX\n",
				static_cast<unsigned long>(requestedPid.pid));
			break;
		}
		// 解锁归还互斥锁：每个 xSemaphoreTake 必须配对一次 Give，否则其他任务会永远等不到锁。
		xSemaphoreGive(g_rcPidFilterState.mutex);
	}
}

/* 【新手导读】任务 2：CAN 数据搬运工 —— 把缓存里最新的 CAN 帧经 BLE 推给手机。
 *
 * 数据来源：can_frame_cache（全局对象 g_canFrameCache，can_frame_cache.cpp 维护）。
 * can_tasks 每收到一帧车辆 CAN 报文就调 updateCanFrameCache() 刷新对应槽位；
 * 本任务每轮挑一条"有新值还没发过"的帧，打包成 13 字节报文推到 BLE 特征 0x0001。
 *
 * 13 字节 RaceChrono CAN 报文布局（打包函数 buildRcCanMainPayload 在 rc_ble_helper.cpp）：
 *   字节 0-3：CAN 帧 ID（小端=低字节在前）；字节 4-11：CAN 帧 8 字节数据原样拷贝；
 *   字节 12：保留恒 0。手机端按 ID 反查"这是车速还是转速"，再按通道配置换算显示。
 *
 * 设计取舍（详见下方英文原文）：本任务采用"最新值语义"——同一帧 ID 在发出前被刷新
 * 多次时，中间旧值被直接覆盖丢弃；宁可丢中间值，也保证手机总拿到最新车辆状态。
 *
 * 参数：pvParameters 不用（同任务 1）；返回值：无（while(true) 常驻）。
 */
/**
 * @brief FreeRTOS task responsible for streaming CAN frames over BLE to RaceChrono.
 *
 * This task runs continuously and attempts to send at most one cached CAN frame
 * per loop iteration over the RaceChrono CAN main characteristic.
 *
 * High-level flow per iteration:
 * 1. Check BLE connection state and characteristic availability. If the link
 *    is not ready, back off and retry later.
 * 2. Query the BLE stack for transmit availability using
 *    `bleCanSendNotification()`. If the stack cannot currently accept another
 *    notification, skip this iteration.
 * 3. Snapshot the current filter configuration from `PidFilterState` so frame
 *    selection can be performed without holding the filter mutex.
 * 4. Depending on mode:
 *    - Allow-all: claim the next pending cached frame in round-robin order.
 *    - Specific PIDs: select the next active requested PID in round-robin
 *      order, then try to claim its pending cached frame.
 * 5. If a frame is available, pack it into RaceChrono's 13-byte CAN payload
 *    and notify it over BLE.
 * 
 * Scheduling model:
 * - This task no longer schedules transmission based on per-PID due times.
 * - Cached CAN frames are sent on a best-effort basis using latest-value
 *   semantics.
 * - A cache entry is eligible only when it has a pending update that has not
 *   yet been claimed for BLE transmission.
 * - If a CAN frame is updated multiple times before BLE can send it, older
 *   intermediate values may be overwritten and dropped. This is intentional so
 *   BLE traffic prioritizes the freshest vehicle state instead of trying to
 *   replay backlog.
 *
 *
 * Concurrency model:
 * - Filter state and cache access are internally synchronized via mutexes.
 * - This task snapshots filter state up front and uses cache accessors that
 *   safely claim pending frames without holding locks while calling BLE notify.
 *
 * Backoff behavior:
 * - When BLE is disconnected, the task sleeps longer before retrying.
 * - When no filters are active, the task also backs off to reduce CPU usage.
 * - Otherwise, the loop runs as fast as practical and is limited mainly by BLE
 *   transmit availability and scheduler execution.
 *
 * @param pvParameters Unused FreeRTOS task parameter.
 */
static void raceChronoCanNotifyTask(void* pvParameters) {
	(void)pvParameters;
	// 轮询游标（static 局部变量：值在循环之间保留、仅本函数可见）——"全部放行"模式下
	// 记住上次发到缓存第几个槽位，下轮从下一个槽继续；缓存共 128 槽
	// （kMaxCanFrameCacheSize），轮流发保证每个通道都被照顾到，不会只发某一个。
	static size_t allowAllCursor = 0;
	// "点名 PID"模式的轮询游标：在手机点名的 PID 列表里轮转。
	static size_t requestedPidCursor = 0;
	while (true) {
		// 前提 1：手机已连上 BLE（g_rcBleConnected 是 volatile bool，由 rc_ble.cpp 的
		// 连接/断开回调改写）且 CAN 主特征 0x0001 已创建好。差任何一个就睡 500ms 再试。
		if (!g_rcBleConnected || g_rcBleMainChar == nullptr) {
			vTaskDelay(pdMS_TO_TICKS(500));
			continue;
		}

		// 前提 2：问 BLE 协议栈"现在还能不能再塞一条通知"（bleCanSendNotification 在
		// rc_ble.cpp）。BLE 每个连接间隔能发的包数有限，塞不下就睡 1ms 稍后再试，
		// 避免盲目发送把协议栈缓冲区打满、反而丢包。
		if (!bleCanSendNotification()) {
			vTaskDelay(pdMS_TO_TICKS(1));
			continue;
		}

		// millis()：开机以来经过的毫秒数（Arduino 风格时钟）。当前"最新值语义"下
		// 暂未参与发送调度，保留备用。
		const uint32_t now = millis();
		bool allowAll = false;
		uint16_t allowAllIntervalMs = 0;
		// 快照容器：先在栈上备好"全部放行标志+间隔+PID 列表"的本地副本，数组清零。
		RequestedPid requestedPids[kMaxRequestedPids]{};
		size_t requestedPidCount = 0;

		// Snapshot current filter state
		// 快照：snapshot() 内部短暂加锁把过滤状态整份拷出；之后的选帧判断不再持锁，
		// 缩短临界区，让任务 1 改状态时几乎不用等。
		g_rcPidFilterState.snapshot(
			allowAll,
			allowAllIntervalMs,
			requestedPids,
			requestedPidCount);

		// 手机啥也没订阅（不放行全部、也没点名任何 PID）：睡 1 秒，省 CPU 省电。
		if (!allowAll && requestedPidCount <= 0) {
			// Tick longer to free up cpu time
			vTaskDelay(pdMS_TO_TICKS(1000));
			continue;
		}

		bool hasFrameToSend = false;
		uint32_t framePid = 0;
		uint8_t frameData[8]{};
		size_t selectedRequestedPidIndex = kMaxRequestedPids;

		// Snapshot cache allow all mode
		// 模式 A（全部放行）：按游标从缓存取下一条"有新值未发送"的帧；
		// 返回 true 时已把帧 ID 填进 framePid、8 字节数据填进 frameData。
		if (allowAll) {
			hasFrameToSend = g_canFrameCache.getNextCachedFrame(
				allowAllCursor,
				framePid,
				frameData);
		}

		// Snapshot cache specific PIDs mode
		// 模式 B（点名 PID）：游标在"被订阅 PID 列表"里轮转，只发手机点过名的通道。
		if (requestedPidCount > 0) {
			// nextPid()：取出游标指向的下一个仍活跃的被订阅 PID，并回填它在列表中的下标。
			RequestedPid nextPid;
			const bool hasNext = g_rcPidFilterState.nextPid(
				requestedPidCursor,
				nextPid,
				selectedRequestedPidIndex);

			if (hasNext) {
				// 取该 PID 对应缓存槽位里"待发送"的最新帧；该通道没有新值时返回 false。
				hasFrameToSend = g_canFrameCache.getNextRequestedCachedFrame(
					nextPid,
					framePid,
					frameData);
			}
		}

		// 拿到一帧就按 RaceChrono DIY 协议打包并推送：
		if (hasFrameToSend) {
			// 13 字节报文缓冲（布局见本函数开头的【新手导读】）。
			uint8_t payload[13];
			buildRcCanMainPayload(framePid, frameData, payload);

			// setValue=把报文写进 BLE 特征的"当前值"；notify()（下一行）才是主动推给手机
			// 的动作（BLE notification 推送，手机端无需轮询来读）。
			g_rcBleMainChar->setValue(payload, sizeof(payload));
			g_rcBleMainChar->notify();
		}
	}
}

/* 【新手导读】任务 3：GPS 数据搬运工 —— 把 gps_cache 的最新 GPS 快照推给手机。
 *
 * 数据来源：gps_cache.cpp 的全局 g_gpsCacheStore，由 gps_tasks 持续刷新。
 * 本任务每次取一份快照（get() 顺带带回 3 位同步计数 syncBits，0-7 循环），打包成
 * 两份报文分写两个特征：
 *   - 0x0003 GPS 主报文（20 字节）：同步位+分秒时刻、定位质量+卫星数、纬度、经度、
 *     海拔、速度、航向、HDOP/VDOP；全部大端（高字节在前），无效值有专门哨兵——
 *     逐字节布局见 rc_ble_helper.cpp 的 buildRcGpsMainPayload 注释。
 *   - 0x0004 GPS 日期时间报文（3 字节）：同步位+年月日时的紧凑编码。
 * 两个报文高位写同一个 syncBits：手机靠它判断"这两包来自同一次 GPS 采样"。
 *
 * 参数：pvParameters 不用；返回值：无（while(true) 常驻）。
 */
/**
 * @brief FreeRTOS task responsible for streaming GPS data over BLE to RaceChrono.
 *
 * This task periodically samples the shared TinyGPSPlus parser state and encodes
 * it into the two RaceChrono GPS characteristics:
 * - UUID 0x0003: GPS main payload
 * - UUID 0x0004: GPS date/hour payload
 *
 * Both characteristics are updated with the same 3-bit sync counter on every
 * transmission so the RaceChrono client can match them as one logical sample.
 *
 * @param pvParameters Unused FreeRTOS task parameter.
 */
static void raceChronoGpsNotifyTask(void* pvParameters) {
	(void)pvParameters;
	while (true) {
		// 手机未连接、或两个 GPS 特征（0x0003 主报文 / 0x0004 时间报文）任一未创建：
		// 睡 1000ms 再试（GPS 不急，1 秒重试足够）。
		if (!g_rcBleConnected || g_rcBleGpsMainChar == nullptr || g_rcBleGpsTimeChar == nullptr) {
			vTaskDelay(pdMS_TO_TICKS(1000));
			continue;
		}

		// 同任务 2：协议栈塞不下新通知就睡 1ms 稍后再试。
		if (!bleCanSendNotification()) {
			vTaskDelay(pdMS_TO_TICKS(1));
			continue;
		}
		
		// 取 GPS 快照：get() 内部加锁整份拷贝，没有新数据时返回 false。syncBits 是
		// 3 位同步计数（0-7 循环递增），下面两份报文头部写同一个值，手机据此把
		// "主报文+时间报文"配成同一次采样。
		GpsCache cache{};
		int8_t syncBits;
		bool hasNext = g_gpsCacheStore.get(cache, syncBits);
		
		// 缓存没有新数据：睡 1ms 让出 CPU（GPS 数据更新通常只有 1-10Hz，没必要空转）。
		if (!hasNext) {
			vTaskDelay(pdMS_TO_TICKS(1));
			continue;
		}
				
		// 3 字节"GPS 日期时间报文"缓冲：高 3 位=同步位，低 21 位=年月日时的紧凑编码
		// （具体编码公式见 rc_ble_helper.cpp 的 buildRcGpsTimePayload 注释）。
		uint8_t gpsTimePayload[3];
		buildRcGpsTimePayload(cache, syncBits, gpsTimePayload);
		g_rcBleGpsTimeChar->setValue(gpsTimePayload, sizeof(gpsTimePayload));
		
		// 20 字节"GPS 主报文"缓冲：同步位+分秒时刻、定位质量+卫星数、纬度、经度、海拔、
		// 速度、航向、HDOP/VDOP（逐字节布局见 rc_ble_helper.cpp 的 buildRcGpsMainPayload）。
		uint8_t gpsMainPayload[20];
		buildRcGpsMainPayload(cache, syncBits, gpsMainPayload);
		g_rcBleGpsMainChar->setValue(gpsMainPayload, sizeof(gpsMainPayload));

		// 只有主报文做 notify 主动推送；时间报文只 setValue 更新值（下行原有的
		// g_rcBleGpsTimeChar->notify() 已被注释停用）——两包靠相同的 3 位同步位配对。
		g_rcBleGpsMainChar->notify();
		// g_rcBleGpsTimeChar->notify();
	}
}
