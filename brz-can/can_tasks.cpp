/* can_tasks.cpp — CAN 收帧任务的实现：把总线新到的帧搬进最新帧缓存。
 *
 * 数据流角色：链路「车辆 CAN 总线 → can_bus → can_tasks → can_frame_cache → rc_ble_tasks → BLE → 手机」的第二环（收帧 → 入缓存）。
 * startCanTasks()（由 brz-can.ino 的 setup() 调用）先 initCanFrameCache() 备好缓存，再创建任务 readCan1EnqueueTask()；
 * 该任务死循环调用 twai_receive()（硬件由 can_bus.cpp 初始化）取帧，每取到一帧就 updateCanFrameCache() 写入
 * can_frame_cache.cpp 的最新帧缓存，之后 rc_ble_tasks.cpp 再从缓存取数打包发 BLE。
 * （上游的 forwardCan1ToCan2Task/消息队列已删除：BRZ 版只有一路 TWAI，用不到 CAN2 转发。）
 *
 * 本文件用到的单片机概念：
 * - FreeRTOS 任务：一个永不返回的死循环函数 + 独立栈空间，由调度器并发执行；
 *   xTaskCreatePinnedToCore(函数, 名字, 栈字节数, 参数, 优先级, 句柄, 核号) 创建任务并把它「钉」在指定 CPU 核上。
 * - 任务栈大小（4096 字节）：任务的局部变量、函数调用层次都花这份栈；给小了会栈溢出崩溃。
 * - void* pvParameters：创建任务时可以捎带给任务的一个通用指针；本项目用不到，
 *   用 (void)pvParameters; 消除「参数未使用」的编译警告。
 * - 队列（queue）：FreeRTOS 的线程安全先进先出（FIFO）通道，xQueueCreate 创建、xQueueSend 入、xQueueReceive 出。
 *   本文件不需要队列：收到的帧直接写 can_frame_cache 最新帧缓存，CAN2 转发队列已随上游死代码一并删除。
 * - portMAX_DELAY：传给「最多等多久」参数的特殊值 = 永远等。任务在等待态不占 CPU，事件来了才被唤醒，比轮询高效得多。
 * - taskYIELD()：主动让出 CPU 一拍，把机会礼貌地让给其它就绪任务。
 * - twai_message_t：一帧 CAN 报文的结构体——identifier（报文 ID，说明这帧数据「是什么」）、extd（是否 29 位扩展帧）、
 *   data_length_code（DLC，数据场有效字节数 0~8）、data[8]（数据场载荷）。
 * - ESP_LOGI / ESP_LOGE：乐鑫日志宏，I=信息、E=错误。
 */
#include "can_tasks.h"
#include "freertos/FreeRTOS.h"
#include "can_bus.h"
#include "can_frame_cache.h"
#include "esp_log.h"

static const char *TAG = "can_task";
// 日志标签：ESP_LOGx 宏输出时用来标明这条日志来自哪个模块。

// （CAN1→CAN2 转发队列已随 forwardCan1ToCan2Task 一起删除：BRZ 版只有一路 TWAI，数据直走 can_frame_cache。）

// 前向声明：先告诉编译器「下面会定义这个任务函数」，startCanTasks() 才能引用它；static = 仅本文件可见。
static void readCan1EnqueueTask(void*);

/* startCanTasks() — 启动 CAN 收帧这条数据链（程序启动时由 brz-can.ino 的 setup() 调用一次）。
 * 干什么：先初始化最新帧缓存（can_frame_cache.cpp），再创建永久运行的收帧任务 readCan1EnqueueTask()。
 * 参数 xCoreID：收帧任务钉在哪个 CPU 核上（ESP32-S3 双核：0 = 核0，1 = 核1）。
 * 返回值：无。
 */
void startCanTasks(BaseType_t xCoreID) {
	initCanFrameCache();
	// 创建收帧任务，参数依次为：任务函数 / 名字 CAN1_Read / 栈 4096 字节 / 无参数(NULL) / 优先级 PRIO_CAN_READ=5 /
	// 不需要任务句柄(NULL) / 钉到 xCoreID 指定的核。任务创建后立即进入就绪态，由 FreeRTOS 调度器安排运行。
	xTaskCreatePinnedToCore(readCan1EnqueueTask, "CAN1_Read", 4096, NULL, PRIO_CAN_READ, NULL, xCoreID);
	ESP_LOGI(TAG, "Start reading CAN bus");
}

/**
 * @brief FreeRTOS task that polls CAN1 (TWAI) for incoming frames and enqueues them.
 *
 * This task continuously reads available CAN1 messages using `twai_receive()`.
 * For each received frame, it logs the identifier, frame type (standard or extended),
 * and payload bytes to Serial, then sends the `twai_message_t` into the global
 * FreeRTOS queue `messageQueue`. After draining the buffer, it delays for one tick
 * to yield CPU time to other tasks.
 */
// 中文补充（以当前代码为准）：本任务收到帧后不再入队 messageQueue，而是直接 updateCanFrameCache() 写入最新帧缓存
// （can_frame_cache.cpp）；入队和 Serial 打印的那两段描述是历史行为，现已被注释停用。
void readCan1EnqueueTask(void* pvParameters) {
	// 本任务不用创建时传入的参数；写 (void)pvParameters; 显式「用过一次」，避免编译器报「参数未使用」警告。
	(void)pvParameters;
	// 一帧 CAN 报文的容器（报文 ID + 帧格式 + DLC + 数据场），twai_receive() 成功时往里填。
	twai_message_t message;
	// FreeRTOS 任务函数必须是死循环：任务永不「返回」，一直跑到断电。
	while (true) {
		// 从 TWAI 驱动的接收队列取一帧：队列空就带 portMAX_DELAY 永久阻塞（不占 CPU），帧一到立刻醒来填进 message；
		// 返回 ESP_OK 表示成功取到一帧。取帧 → 写缓存的循环会一直转到驱动报错为止。
		while (twai_receive(&message, portMAX_DELAY) == ESP_OK) {
			// （已停用）历史上把帧塞进 messageQueue 交给转发任务；现在直接写缓存，见下方 updateCanFrameCache()。
			// emit message into RTOS queue
			// xQueueSend(messageQueue, &message, portMAX_DELAY);

			// 把这一帧写入最新帧缓存：按报文 ID 记录最新数据，之后 rc_ble_tasks.cpp 从缓存取数打包发手机。
			// 四个实参依次：报文 ID / 是否扩展帧 / DLC（数据场字节数）/ 数据场首地址。
			// 返回值收进 status 但未再使用（写入失败极罕见，丢了这一帧也无妨——同一数据马上会再来）。
			bool status = updateCanFrameCache(
				message.identifier,
				message.extd,
				message.data_length_code,
				message.data
			);
		}
		// 让出 CPU 一拍。防御性代码：正常情况下内层 while 因 portMAX_DELAY 阻塞几乎不会退出，只有驱动报错才会落到这里。
		taskYIELD();
	}
}

/**
 * @brief FreeRTOS task that forwards CAN1 messages from the queue to CAN2.
 *
 * This task blocked on the FreeRTOS queue until a `twai_message_t` arrived,
 * then invoked `writeCan2()` to transmit it on the MCP2515-based CAN2.
 *
 * 【已删除】BRZ 移植版没有 CAN2（单路 TWAI 只听不说），该任务连同 messageQueue
 * 一起移除。历史实现可在上游 can-pulse 仓库的 can_tasks.cpp 找到。
 */
