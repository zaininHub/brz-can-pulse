/* can_tasks.cpp — CAN 收帧任务的实现：把总线新到的帧搬进最新帧缓存。
 *
 * 数据流角色：链路「车辆 CAN 总线 → can_bus → can_tasks → can_frame_cache → rc_ble_tasks → BLE → 手机」的第二环（收帧 → 入缓存）。
 * startCanTasks()（由 brz-can.ino 的 setup() 调用）先 initCanFrameCache() 备好缓存，再创建任务 readCan1EnqueueTask()；
 * 该任务死循环调用 twai_receive()（硬件由 can_bus.cpp 初始化）取帧，每取到一帧就 updateCanFrameCache() 写入
 * can_frame_cache.cpp 的最新帧缓存，之后 rc_ble_tasks.cpp 再从缓存取数打包发 BLE。
 * 文件里还保留一个 forwardCan1ToCan2Task()（CAN1→CAN2 转发的历史实验代码），当前没有任务在运行它。
 *
 * 本文件用到的单片机概念：
 * - FreeRTOS 任务：一个永不返回的死循环函数 + 独立栈空间，由调度器并发执行；
 *   xTaskCreatePinnedToCore(函数, 名字, 栈字节数, 参数, 优先级, 句柄, 核号) 创建任务并把它「钉」在指定 CPU 核上。
 * - 任务栈大小（4096 字节）：任务的局部变量、函数调用层次都花这份栈；给小了会栈溢出崩溃。
 * - void* pvParameters：创建任务时可以捎带给任务的一个通用指针；本项目用不到，
 *   用 (void)pvParameters; 消除「参数未使用」的编译警告。
 * - 队列（queue）：FreeRTOS 的线程安全先进先出（FIFO）通道，xQueueCreate 创建、xQueueSend 入、xQueueReceive 出。
 *   本文件的 messageQueue 只有注释掉的 CAN1→CAN2 转发实验在用；现行数据路径改走 can_frame_cache，不再需要队列。
 * - portMAX_DELAY：传给「最多等多久」参数的特殊值 = 永远等。任务在等待态不占 CPU，事件来了才被唤醒，比轮询高效得多。
 * - taskYIELD()：主动让出 CPU 一拍，把机会礼貌地让给其它就绪任务。
 * - twai_message_t：一帧 CAN 报文的结构体——identifier（报文 ID，说明这帧数据「是什么」）、extd（是否 29 位扩展帧）、
 *   data_length_code（DLC，数据场有效字节数 0~8）、data[8]（数据场载荷）。
 * - ESP_LOGI / ESP_LOGE：乐鑫日志宏，I=信息、E=错误。
 */
#include "can_tasks.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "can_bus.h"
#include "can_frame_cache.h"
#include "esp_log.h"

static const char *TAG = "can_task";
// 日志标签：ESP_LOGx 宏输出时用来标明这条日志来自哪个模块。

// message queue for can forwarding task
// 消息队列句柄（QueueHandle_t 是 FreeRTOS 队列的「把手」，nullptr = 还没创建）：
// 原本给下方注释掉的 CAN1→CAN2 转发任务用；现行数据路径走 can_frame_cache，这个队列已闲置。
static QueueHandle_t messageQueue = nullptr;

// 前向声明：先告诉编译器「下面会定义这两个任务函数」，startCanTasks() 才能引用它们；static = 仅本文件可见。
static void readCan1EnqueueTask(void*);
static void forwardCan1ToCan2Task(void*);

/* startCanTasks() — 启动 CAN 收帧这条数据链（程序启动时由 brz-can.ino 的 setup() 调用一次）。
 * 干什么：先初始化最新帧缓存（can_frame_cache.cpp），再创建永久运行的收帧任务 readCan1EnqueueTask()。
 * 参数 xCoreID：收帧任务钉在哪个 CPU 核上（ESP32-S3 双核：0 = 核0，1 = 核1）。
 * 返回值：无。
 */
void startCanTasks(BaseType_t xCoreID) {
	initCanFrameCache();
	// （已停用）历史上在这里创建消息队列：16 格、每格放一个 twai_message_t；现在收到的帧直接写 can_frame_cache，不再需要队列。
	// messageQueue = xQueueCreate(16, sizeof(twai_message_t));
	// 创建收帧任务，参数依次为：任务函数 / 名字 CAN1_Read / 栈 4096 字节 / 无参数(NULL) / 优先级 PRIO_CAN_READ=5 /
	// 不需要任务句柄(NULL) / 钉到 xCoreID 指定的核。任务创建后立即进入就绪态，由 FreeRTOS 调度器安排运行。
	xTaskCreatePinnedToCore(readCan1EnqueueTask, "CAN1_Read", 4096, NULL, PRIO_CAN_READ, NULL, xCoreID);
	ESP_LOGI(TAG, "Start reading CAN bus");
	// （已停用）下面两行 xTaskCreate 是历史实验：CAN1→CAN2 转发任务、传感器写入任务，当前固件都不创建它们。
	// xTaskCreate(forwardCan1ToCan2Task, "CAN1_Forward", 4096, NULL, 1, NULL);
	// xTaskCreate(sensorCanWriterTask, "Sensor_CAN_Writer", 2048, NULL, 1, NULL);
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
 * This task blocks on the global FreeRTOS queue `messageQueue` until a
 * `twai_message_t` arrives. Upon receiving a message, it invokes
 * `writeCan2()` to transmit the frame on the MCP2515-based CAN2 interface.
 * The task runs in an infinite loop to continuously handle incoming frames.
 *
 * @param pvParameters Unused parameter for FreeRTOS compatibility.
 */
// 中文补充：这个任务当前没有被创建（startCanTasks() 里对应的 xTaskCreate 已注释停用），属于保留的历史实验代码——
// 若启用，它会守着 messageQueue，把 CAN1 收到的帧经 writeCan2()（MCP2515 外接 CAN2 接口）转发出去。
void forwardCan1ToCan2Task(void* pvParameters) {
	(void)pvParameters;
	twai_message_t message;
	while (true) {
		// 从队列取一帧：队列空就永久阻塞等新帧；pdTRUE 是 FreeRTOS 表示「成功」的布尔值。
		if (xQueueReceive(messageQueue, &message, portMAX_DELAY) == pdTRUE) {
			// 把帧交给 CAN2（MCP2515 外接控制器）发送，即把车辆总线上的数据原样转发到另一路 CAN。
			writeCan2(message);
		}
	}
}
