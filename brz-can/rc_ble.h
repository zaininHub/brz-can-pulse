/* rc_ble.h — RaceChrono BLE 蓝牙服务端的常量、共享状态与接口声明（公共头文件）
 *
 * 数据流角色：BLE 蓝牙输出环节的“总开关面板”。整条链路是：车辆 CAN 总线 → can_frame_cache
 * （CAN 帧缓存）与 gps_cache（GPS 缓存）→ rc_ble_tasks（定时取数并调 rc_ble_helper 打包）→
 * rc_ble.cpp（BLE 服务端实现，本文件是它的声明）→ 手机上的 RaceChrono 计时 App。
 * 本文件移植自 GPL-3.0 项目 DinoLeung/can-pulse。
 *
 * 本文件用到的概念（正文首次出现处还会就地解释）：
 * - BLE（Bluetooth Low Energy，蓝牙低功耗）：省电的短距离无线技术。本固件扮演“外设”(peripheral)，
 *   手机 App 扮演“中心设备”(central) 主动来连。
 * - GATT（Generic Attribute Profile）：BLE 上组织数据的规范——数据挂在“服务(Service)”下，
 *   服务里再分一个个“特征值(Characteristic)”，每个特征值就是一个有 UUID 编号、可读/可写/可推送的数据槽。
 * - UUID：给服务/特征值编号的“身份证号”，本协议用 16 位短 UUID（如 0x1FF8）。
 * - notify（推送）：服务端主动把新数据推给手机，无需手机反复来“读”；本项目的数据全靠 notify 发。
 * - advertising（广播）：设备未连接时周期性喊话“我叫 Jackies BRZ、我有 0x1FF8 服务”，手机靠它发现设备。
 * - FreeRTOS：ESP32 固件自带的实时操作系统。任务(task)=并发线程；队列(queue)=任务间安全传数据的管道；
 *   互斥锁(mutex)=保证同一时刻只有一个任务碰共享数据的锁（本文件的 PidFilterState 就靠它保护）。
 * - volatile：告诉编译器“这个变量会被别的执行流随时改，每次都必须真读内存”，用于任务间共享的标志位。
 * - PID：本项目指 CAN 报文的 ID（标识符），不是控制理论里的 PID 控制器。
 */
#pragma once

// ---- 头文件区：stdint（定宽整数类型）、FreeRTOS（实时操作系统：任务/队列/锁）、BLE 库 ----
// BLE 库用 h2zero/NimBLE-Arduino（独立第三方库，非 esp32 core 内置 BLE 库）：
// 换库原因——RaceChrono 安卓版连内置 BLE 库固件会“连上 1.5 秒即断”无限循环，
// 而多个开源实证（kevenduchesneau/racechrono-diy-esp32、nbdnnm/racechrono-Display）
// 均用 NimBLE-Arduino 库在安卓上稳定运行。版本要求 2.x（1.x 只支持 esp32 core 2.x）。
#include <stdint.h>
#include "FreeRTOS.h"
#include "freertos/semphr.h"
#include <NimBLEDevice.h>
#include <freertos/queue.h>

// ---- 固件的 BLE 身份与协议常量（手机 App 按这些编号找到本设备和数据）----
// static constexpr：static=每个包含本头文件的源文件各有一份常量（不占运行时内存）；
// constexpr=编译期常量，编译器通常直接把数值内联进代码。
// 蓝牙广播里显示的设备名：手机蓝牙扫描列表里看到的就是"Jackies BRZ"。
static constexpr const char* kDeviceName = "Jackies BRZ";
// RaceChrono DIY BLE 协议约定的服务 UUID：0x1FF8。广播包里带上它，App 扫描时据此认出本设备，连上后到这个服务下找各特征值。
static constexpr uint16_t kServiceUuid = 0x1FF8;
// CAN 数据主特征值 UUID（0x0001）：固件通过它向手机 notify 推送 CAN 帧数据。
static constexpr uint16_t kCanMainCharUuid = 0x0001;
// CAN 过滤特征值 UUID（0x0002）：手机往它“写入”订阅命令，控制固件推哪些 PID（方向：手机→固件）。
static constexpr uint16_t kCanFilterCharUuid = 0x0002;
// GPS 数据主特征值 UUID（0x0003）：推送 20 字节的经纬度/海拔/速度等 GPS 数据包。
static constexpr uint16_t kGpsMainCharUuid = 0x0003;
// GPS 时间特征值 UUID（0x0004）：推送 3 字节的 GPS 日期+小时包。
static constexpr uint16_t kGpsTimeCharUuid = 0x0004;
// Monitor 监控配置特征值 UUID（0x0005）：固件用 INDICATE 声明“想订阅 App 侧的哪些数值”，
// App 用 WRITE 回执。本固件只声明“不监控任何值”（发一条 Remove-all 即可），但特征值必须存在——
// RaceChrono 建设备勾选 Monitor 能力时会校验它，缺失则连接后 1 秒静默断开（2026-12-03 实测）。
static constexpr uint16_t kMonitorConfigCharUuid = 0x0005;
// Monitor 监控数值特征值 UUID（0x0006）：App 把监控到的数值 WRITE 过来（本固件只记录不使用）。
static constexpr uint16_t kMonitorValuesCharUuid = 0x0006;
// 【后期计划 2026-12-03】Monitor 当前是"占位实现"（空配置，仅为能力声明完整），
// 后期会真正启用：订阅 App 侧计算值（圈速/两圈差值 delta/最佳圈等），用于车内小屏
// 显示圈速。届时只需在 0x0005 的 INDICATE 里声明想要的监控项（协议支持公式）、
// 在 0x0006 的 WRITE 里收数值——GATT 层与协议层现已就绪，无需再动 BLE 架构。

// “无效连接”哨兵值：BLE 栈分配的真实连接 ID(conn_id) 不会是 0xFFFF，所以拿它表示“当前没有连接”。
static constexpr uint16_t kInvalidBleConnId = 0xFFFF;

// 手机最多能同时点名的 PID 条数（过滤表容量上限 16 条）。
static constexpr size_t kMaxRequestedPids = 16;
// 过滤命令请求队列的容量：手机写来的命令先入队、推送任务再消费；最多攒 8 条，满了再来的直接丢弃（不阻塞等待）。
static constexpr size_t kFilterRequestQueueSize = 8;

// 一条“手机点名的 PID”订阅记录。
struct RequestedPid {
	// 要接收的 CAN 报文 ID（PID：标准帧 11 位 / 扩展帧 29 位，即 0~0x1FFFFFFF）。
	uint32_t pid;
	// 这条订阅当前是否生效（手机可单独开关某条订阅）。
	bool active;
};

// PID 过滤表：记录手机当前订阅了哪些 CAN 数据、按什么节奏推。
// 它被多个 FreeRTOS 任务共享：BLE 回调（跑在蓝牙栈的任务里）写它（手机改订阅），
// rc_ble_tasks.cpp 的推送任务读它（决定现在该发什么）。并发访问必须先拿 mutex 互斥锁，
// 否则可能读到“改到一半”的不一致状态。
struct PidFilterState {
	// 模式开关：true=放行全部缓存的 CAN 帧；false=只放行 requestedPids 里点名的 PID。
	bool allowAll;
	// 全部放行模式下的推送间隔，单位毫秒(ms)：控制推送节奏，防止撑爆蓝牙带宽。
	uint16_t allowAllIntervalMs;
	// 手机点名的 PID 列表（最多 kMaxRequestedPids=16 条）。
	RequestedPid requestedPids[kMaxRequestedPids];
	// 列表里实际有效的条数（0~kMaxRequestedPids）。
	size_t requestedPidCount;
	// FreeRTOS 互斥锁句柄（SemaphoreHandle_t 是 FreeRTOS 锁/信号量共用的句柄类型）：动本结构前必须先锁它。
	SemaphoreHandle_t mutex;
	
	// 标记“第 index 条订阅刚在 now 时刻（毫秒时间戳）发送过一次”：推送任务据此隔够
	// intervalMs 毫秒再发同一条，实现按间隔推送（本文件只声明，实现/使用在推送任务侧）。
	void markPidSent(size_t index, uint32_t now);

	// 轮询(round-robin)选出下一个要推送的已激活 PID（参数与返回值详解见 rc_ble.cpp 的实现）。
	bool nextPid(
		size_t& requestedPidCursor,
		RequestedPid& outRequestedPid,
		size_t& outRequestedPidIndex) const;

	// 把整张过滤表线程安全地快照拷贝给调用方（详解见 rc_ble.cpp 的实现）。
	void snapshot(
		bool& outAllowAll,
		uint16_t& outAllowAllIntervalMs,
		RequestedPid (&outRequestedPids)[kMaxRequestedPids],
		size_t& outRequestedPidCount) const;
};

// ---- 全局共享对象（在 rc_ble.cpp 里定义，rc_ble_tasks.cpp 等经此声明共用）----
// PID 过滤表全局实例。
extern PidFilterState g_rcPidFilterState;
// 过滤命令请求队列（FreeRTOS 队列）：手机写来的订阅命令先入此队列，推送任务异步取走处理——回调里只入队不干活。
extern QueueHandle_t g_rcPidFilterRequestQueue;

// BLE GATT 服务端对象（NimBLEServer=服务端；GATT 概念见文件头注释），由 initRaceChronoBle() 创建。
extern NimBLEServer* g_rcBleServer;
// CAN 主特征值(0x0001)对象：推送任务对它 setValue+notify，CAN 数据就从这发给手机。
extern NimBLECharacteristic* g_rcBleMainChar;
// GPS 主特征值(0x0003)对象：推送任务对它 setValue+notify，GPS 数据从这发出。
extern NimBLECharacteristic* g_rcBleGpsMainChar;
// GPS 时间特征值(0x0004)对象：推送任务对它 setValue+notify，日期小时从这发出。
extern NimBLECharacteristic* g_rcBleGpsTimeChar;
// “手机是否已连接”标志。volatile：它由 BLE 回调写、推送任务读，volatile 强制每次都从内存真读，
// 防止编译器把它缓存进寄存器、导致一个任务改了另一个任务看不见。
extern volatile bool g_rcBleConnected;
// 当前连接的连接 ID（BLE 栈分配的连接编号），未连接时为 kInvalidBleConnId(0xFFFF)。
extern uint16_t g_rcBleConnId;

// 初始化 RaceChrono BLE 服务端并开始广播（程序启动时调用一次；实现见 rc_ble.cpp）。
void initRaceChronoBle();
// 查询“此刻能否立即发送一条 notify”（已连接且蓝牙控制器还有发送配额）；实现见 rc_ble.cpp。
bool bleCanSendNotification();