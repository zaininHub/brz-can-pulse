/* rc_ble.cpp — RaceChrono BLE GATT 服务端的实现（设备名 “Jackies BRZ”）
 *
 * 数据流角色：固件的“蓝牙发射台”。启动时 initRaceChronoBle() 建立 GATT 服务（服务 UUID 0x1FF8，
 * RaceChrono DIY BLE 协议）并开始广播；手机 RaceChrono App 扫描到后主动连上来；之后 rc_ble_tasks
 * 的定时任务从 can_frame_cache（CAN 帧缓存）/ gps_cache（GPS 缓存）取数，用 rc_ble_helper 打包，
 * 再通过本文件创建并导出的特征值对象 notify 推给手机。本文件还维护 PID 过滤表
 * （g_rcPidFilterState：手机点名订阅哪些 CAN ID）和过滤命令队列（g_rcPidFilterRequestQueue）。
 * 移植自 GPL-3.0 项目 DinoLeung/can-pulse。
 *
 * 【为什么换库】本文件最初用 esp32 core 内置 BLE 库（S3 上以 NimBLE 形态编译）。真机测试发现
 * RaceChrono 安卓版连接后约 1.5 秒即被 App 主动断开（reason=0x213），无限循环；串口日志显示
 * App 全程没有读、没有订阅、没有写特征值（onWrite/onSubscribe 从未触发），疑似内置库的
 * GATT/广播实现与 RaceChrono 的服务发现不兼容。开源社区的可用实证
 * （kevenduchesneau/racechrono-diy-esp32、nbdnnm/racechrono-Display，均为安卓实测稳定）
 * 全部改用 h2zero/NimBLE-Arduino 独立库，故本文件整体迁移到该库（2.x 版本）。
 * API 对照（内置库 → NimBLE-Arduino 2.x）：
 * - BLEDevice::init          → NimBLEDevice::init
 * - BLEServerCallbacks::onConnect(BLEServer*, ble_gap_conn_desc*)
 *                            → onConnect(NimBLEServer*, NimBLEConnInfo&)（连接编号取 connInfo.getConnHandle()）
 * - onDisconnect(BLEServer*) → onDisconnect(NimBLEServer*, NimBLEConnInfo&, int reason)（reason=断开原因码）
 * - BLECharacteristic::PROPERTY_READ 等属性位 → NIMBLE_PROPERTY::READ 等
 * - addDescriptor(new BLE2902())：不再需要——NimBLE-Arduino 对 NOTIFY/INDICATE 特征值
 *   自动创建 CCCD（客户端配置描述符，手机订阅 notify 用的标准描述符）。
 * - getValue() 返回 Arduino String → 返回 NimBLEAttValue（.data()/.length() 取字节）。
 *
 * 本文件用到的概念：
 * - BLE / GATT / 服务 / 特征值 / notify / 广播：见 rc_ble.h 头注释，此处不重复。
 * - 回调(callback)：把函数注册给 BLE 库，事件（连接/断开/写入）发生时库反过来调用它。回调跑在 BLE
 *   协议栈自己的任务上下文里，必须快进快出——这里只改标志、发队列消息。
 * - conn handle（连接编号）：BLE 栈给每条连接的编号，操作“某条连接”的 API 都要带上它。
 * - MTU（Maximum Transmission Unit）：单条 BLE 数据包的字节上限，默认 23 字节（净荷 20）。
 *   GPS 主特征值载荷正好 20 字节，用默认 MTU 就能发，无需协商更大的 MTU。
 * - 发送配额(credits)：蓝牙控制器限制同时在途的包数，发超了会报错；
 *   bleCanSendNotification() 就是查配额的闸门。
 */
#include "rc_ble.h"
#include <Arduino.h>
#include <freertos/queue.h>
#include "rc_ble_helper.h"
#include "esp_log.h"

// 日志标签：ESP_LOGI/ESP_LOGE 打日志时的前缀 [rc_ble]，方便在串口监视器里过滤本文件的日志。
static const char *TAG = "rc_ble";

// ---- 文件内私有辅助函数的前向声明（先向编译器报名字，实现都在本文件下方；static=仅本文件可见）----
static NimBLEService* createRaceChronoService();
static void createCanMainCharacteristic(NimBLEService* service);
static void createCanFilterCharacteristic(NimBLEService* service);
static void createGpsMainCharacteristic(NimBLEService* service);
static void createGpsTimeCharacteristic(NimBLEService* service);
static void createMonitorConfigCharacteristic(NimBLEService* service);
static void createMonitorValuesCharacteristic(NimBLEService* service);
static void startRaceChronoAdvertising();
// 给特征值挂 0x2901 "Characteristic User Description" 描述符（人读的名字）。
// nRF Connect 等调试 App 会在特征值下方显示这段文字，一眼看出每个特征值管什么。
static void addUserDescription(NimBLECharacteristic* characteristic, const char* text);

// ---- 全局对象定义（声明见 rc_ble.h，供 rc_ble_tasks.cpp 等共用）----
PidFilterState g_rcPidFilterState;
// PID 过滤表：手机订阅了哪些 CAN PID（结构详解见 rc_ble.h）。
QueueHandle_t g_rcPidFilterRequestQueue;
// 过滤命令队列：手机写来的订阅命令先入队，推送任务再取走执行，避免在 BLE 回调里干重活。

// BLE GATT 服务端对象（由 initRaceChronoBle() 创建）：本固件的“蓝牙服务台”。
NimBLEServer* g_rcBleServer;
// CAN 主特征值(0x0001)：推送任务对它 setValue+notify，CAN 数据从这发。
NimBLECharacteristic* g_rcBleMainChar;
// GPS 主特征值(0x0003)：推送任务对它 setValue+notify，GPS 数据从这发。
NimBLECharacteristic* g_rcBleGpsMainChar;
// GPS 时间特征值(0x0004)：推送任务对它 setValue，日期小时从这发（App 按协议轮询读取）。
NimBLECharacteristic* g_rcBleGpsTimeChar;
// Monitor 配置特征值(0x0005)：固件向 App indicate “监控配置”（本固件仅声明空配置）。
NimBLECharacteristic* g_rcBleMonitorConfigChar;
// 手机连接标志（volatile 原因见 rc_ble.h）：BLE 回调写，推送任务读。
volatile bool g_rcBleConnected;
// 当前连接 ID，未连接时为 0xFFFF。
uint16_t g_rcBleConnId;

/*
 * 【中文说明】BLE 服务端事件回调：跟踪 RaceChrono 的连接与断开。
 *
 * BLE 连接有完整生命周期：手机连上 → 数据交换 → 断开（用户主动或信号原因）。
 * NimBLEServerCallbacks 是 NimBLE-Arduino 库提供的事件基类，重写其虚函数后，
 * 库会在事件发生时回调：
 * - onConnect：手机连上时触发。记录连接标志和连接编号，推送任务看到标志才会开始发数据。
 * - onDisconnect：断开时触发。清标志并打印断开原因码（定位“谁先挂电话”），
 *   然后向过滤命令队列塞一条“全部停发”(DenyAll)，避免手机不在了固件还在空推；
 *   最后重启广播，让设备恢复可发现、可重连。
 * 注意：回调运行在 BLE 协议栈的任务上下文里，必须快进快出——这里只改标志、发队列消息，不做耗时操作。
 */
class ServerCallbacks : public NimBLEServerCallbacks {
	public:
	// 手机连上：置连接标志、记连接编号（connInfo.getConnHandle()，旧库的 desc->conn_handle 对应物）。
	void onConnect(NimBLEServer*, NimBLEConnInfo& connInfo) override {
		g_rcBleConnected = true;
		g_rcBleConnId = connInfo.getConnHandle();
		ESP_LOGI(TAG, "RaceChrono connected (handle=%u)", g_rcBleConnId);
	}
	// 断开：reason 是 Host 错误码——0x213=对端主动断开，0x16=连接监督超时，
	// 0x3D=连接建立失败，0x13=对端复位。诊断 RaceChrono 循环断连的关键证据。
	void onDisconnect(NimBLEServer*, NimBLEConnInfo& connInfo, int reason) override {
		g_rcBleConnected = false;
		g_rcBleConnId = kInvalidBleConnId;
		ESP_LOGW(TAG, "RaceChrono disconnected (handle=%u reason=0x%02X)",
				 connInfo.getConnHandle(), reason);
		// 构造一条“全部停发”(DenyAll)命令入队：手机都断开了，别再白白推送，省电也省蓝牙带宽。
		RcFilterRequest msg{RcFilterCommand::DenyAll, 0, 0};
		// 入队；第 3 个参数 0 = 等待 0 拍（队列满就放弃）——回调里绝不能阻塞。
		xQueueSend(g_rcPidFilterRequestQueue, &msg, 0);
		// 重新开始广播(advertising)：让设备再次可被发现，手机下次能搜到并重连。
		NimBLEDevice::getAdvertising()->start();
	}
	// 手机与固件协商 MTU 时触发。RaceChrono 连上后会先换 MTU 再发现服务；若这条不打，
	// 说明 App 卡在了更早的环节（连接参数/GAP 层）。
	void onMTUChange(uint16_t MTU, NimBLEConnInfo& connInfo) override {
		ESP_LOGI(TAG, "BLE MTU exchanged: %u (handle=%u)", MTU, connInfo.getConnHandle());
	}
	// 连接参数更新结果（连接间隔/延迟/超时）。手机连上后常会立刻要求更快的连接间隔。
	void onConnParamsUpdate(NimBLEConnInfo& connInfo) override {
		ESP_LOGI(TAG, "conn params updated: handle=%u", connInfo.getConnHandle());
	}
};

/*
 * 【中文说明】CAN 过滤特征值(0x0002)的写入回调。
 *
 * RaceChrono 通过向 0x0002 特征值“写(write)”一串二进制字节来下发过滤命令，控制
 * “固件该推哪些 CAN 帧、隔多久推一次”。报文第 0 字节是命令类型
 * （0=全部停发 / 1=全部放行+间隔 / 2=放行单个 PID+间隔），具体格式见 rc_ble_helper.cpp 的
 * parseFilterRequest。NimBLECharacteristicCallbacks 是库提供的特征值事件基类，
 * onWrite 在手机写入时被触发。本回调只做“解析 + 入队”两件事（队列满则记错误日志）；
 * 真正按命令更新过滤表的是 rc_ble_tasks 里的过滤任务。
 */
class FilterCallbacks : public NimBLECharacteristicCallbacks {
	public:
	// 构造时传入特征值标签（如 "0x0002"）：日志里区分是哪个特征值的事件，
	// 避免在回调里再解析 UUID（NimBLE 的 UUID 取值接口与旧库不同，省一层依赖）。
	explicit FilterCallbacks(const char* label) : m_label(label) {}

	// 手机写入：打印前 8 字节（证明“写到了”），解析后入队。
	void onWrite(NimBLECharacteristic* characteristic, NimBLEConnInfo&) override {
		// 取出手机写入的原始字节。NimBLE-Arduino 的 getValue() 返回 NimBLEAttValue，
		// 用 data()/length() 取字节；parseFilterRequest 需要 std::string，就地构造。
		const NimBLEAttValue value = characteristic->getValue();

		// 诊断日志：无论内容是否合法，先证明“写到了”。hex 打印前 8 字节。
		{
			char hex[3 * 8 + 1] = {0};
			const size_t n = value.length() < 8 ? value.length() : 8;
			for (size_t i = 0; i < n; i++) {
				snprintf(hex + 3 * i, 4, "%02X ", value.data()[i]);
			}
			ESP_LOGI(TAG, "filter write [%s]: %u bytes [%s]", m_label, (unsigned)value.length(), hex);
		}

		// 空写入直接忽略（NimBLEAttValue 没有 empty()，用 length() 判断）。
		if (value.length() == 0) return;

		// 解析结果放进这个结构。
		RcFilterRequest msg{};
		// 按协议格式解析（命令类型+参数，详见 rc_ble_helper.cpp）；长度不对/命令未知都算失败。
		// data() 返回 const uint8_t*，std::string 构造要 const char*，reinterpret_cast 转一道。
		if (!parseFilterRequest(std::string(reinterpret_cast<const char*>(value.data()), value.length()), msg)) {
			ESP_LOGE(TAG, "Invalid RaceChrono filter payload");
			return;
		}

		// 解析成功就入队给推送任务处理；第 3 参数 0 = 队列满不等待、立即返回（回调里不能阻塞）。
		if (xQueueSend(g_rcPidFilterRequestQueue, &msg, 0) != pdTRUE) {
			ESP_LOGE(TAG, "RaceChrono filter queue full");
		}
	}
	// 手机订阅/退订 notify 时触发（写 CCCD 描述符）。subValue bit0=notify 开关。
	// RaceChrono 连上后应先订阅 0x0001/0x0003 再写 0x0002 过滤命令——若这条不打，说明
	// 手机根本没走到特征交互层（服务发现问题）。
	void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, uint16_t subValue) override {
		ESP_LOGI(TAG, "subscribe [%s]: sub=0x%04X", m_label, subValue);
	}
	// 手机主动“读”特征值时触发。协议规定 RaceChrono 会轮询 0x0004 取 GPS 时间。
	void onRead(NimBLECharacteristic*, NimBLEConnInfo&) override {
		ESP_LOGI(TAG, "read [%s]", m_label);
	}

	private:
	const char* m_label;  // 特征值标签（静态字符串，生命周期与固件同长，无需拷贝）。
};

/*
 * 【中文说明】数据特征值(0x0001/0x0003/0x0004)的诊断回调：
 * 只看手机有没有来订阅(subscribe)和读(read)，不做任何业务处理。
 * 用来回答“RaceChrono 到底走没走到特征交互层”这个关键问题。
 */
class DiagCallbacks : public NimBLECharacteristicCallbacks {
	public:
	explicit DiagCallbacks(const char* label) : m_label(label) {}
	void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, uint16_t subValue) override {
		ESP_LOGI(TAG, "subscribe [%s]: sub=0x%04X", m_label, subValue);
	}
	void onRead(NimBLECharacteristic*, NimBLEConnInfo&) override {
		ESP_LOGI(TAG, "read [%s]", m_label);
	}

	private:
	const char* m_label;
};

/*
 * 【中文说明】Monitor 特征值(0x0005/0x0006)的回调——最小可用实现。
 *
 * RaceChrono 的 Monitor API 用途：固件反向订阅 App 侧的数据（圈速、两车差值、
 * App 从其他传感器收到的值等）。配置流程：手机订阅 0x0005 的 indicate（CCCD bit1）
 * 后，固件 indicate 一串配置命令（本固件只发一条 “Remove all”=0x00，即“不监控任何值”，
 * 属于协议允许的合法空配置）；App 收到后向 0x0005 WRITE 回执；App 侧监控到的数值
 * 变化则 WRITE 到 0x0006。本固件两条链路都只记录日志、不做业务——但特征值本身必须
 * 存在且属性正确，否则 App 勾选 Monitor 能力时校验失败、连接 1 秒静默断开。
 *
 * 【后期计划 2026-12-03】这只是占位实现；后期会真正启用 Monitor——订阅 App 算出的
 * 圈速/delta 等值，接到车内小屏显示。BLE 架构已就绪，届时只改配置内容与数值处理。
 */
class MonitorCallbacks : public NimBLECharacteristicCallbacks {
	public:
	explicit MonitorCallbacks(const char* label) : m_label(label) {}

	// 手机订阅/退订 indicate 时触发。subValue bit1=indicate 开关（bit0 是 notify，本特征用不到）。
	// 首次订阅 indicate 时发送一条 1 字节配置 [0x00]（命令 0 = Remove all，“清空监控列表”）。
	void onSubscribe(NimBLECharacteristic* characteristic, NimBLEConnInfo&, uint16_t subValue) override {
		ESP_LOGI(TAG, "subscribe [%s]: sub=0x%04X", m_label, subValue);
		if ((subValue & 0x0002) != 0) {
			// Remove-all 配置载荷：第 0 字节命令类型=0，无附加参数。
			const uint8_t removeAll[1] = {0x00};
			characteristic->setValue(removeAll, sizeof(removeAll));
			// indicate() = 带确认的推送（App 必须回执，协议如此设计保证配置可靠送达）。
			characteristic->indicate();
			ESP_LOGI(TAG, "monitor config sent: Remove all");
		}
	}
	// 手机写入：0x0005 是 App 对配置的回执、0x0006 是监控数值——都只打印不处理。
	void onWrite(NimBLECharacteristic* characteristic, NimBLEConnInfo&) override {
		const NimBLEAttValue value = characteristic->getValue();
		char hex[3 * 8 + 1] = {0};
		const size_t n = value.length() < 8 ? value.length() : 8;
		for (size_t i = 0; i < n; i++) {
			snprintf(hex + 3 * i, 4, "%02X ", value.data()[i]);
		}
		ESP_LOGI(TAG, "monitor write [%s]: %u bytes [%s]", m_label, (unsigned)value.length(), hex);
	}
	void onRead(NimBLECharacteristic*, NimBLEConnInfo&) override {
		ESP_LOGI(TAG, "read [%s]", m_label);
	}

	private:
	const char* m_label;
};

/*
 * 【中文说明】给特征值挂 0x2901 描述符（Characteristic User Description，蓝牙标准定义的
 * “人读名称”）。nRF Connect 等调试 App 会在每个特征值下方显示这段文字——解决“GATT 表里
 * 一排 Unknown Characteristic 分不清谁是谁”的问题。描述符不参与 RaceChrono 协议，
 * 纯调试友好性设施。
 */
static void addUserDescription(NimBLECharacteristic* characteristic, const char* text) {
	// 在该特征值下创建 UUID 0x2901 的描述符并写入名称文字。
	NimBLEDescriptor* desc = characteristic->createDescriptor(NimBLEUUID((uint16_t)0x2901));
	desc->setValue(text);
}

/*
 * 【中文说明】初始化 RaceChrono BLE 服务端（程序启动时被 setup 调用一次）。
 *
 * 步骤：
 * 1. NimBLEDevice::init(设备名)：启动 BLE 协议栈（协议层：初始化蓝牙控制器与 GAP 层）。
 * 2. setSecurityIOCap：声明本设备“无输入无输出”安全能力——手机（尤其 iOS）连接时会发起
 *    安全请求，不声明时部分手机会在配对协商阶段直接断开。
 * 3. createServer()：创建 GATT 服务端——本设备从此可作为“数据提供方”接受手机接入。
 * 4. setCallbacks()：注册连接/断开回调。
 * 5. 初始化 PID 过滤表（默认全部拒发）并创建过滤命令队列。
 * 6. 创建服务 0x1FF8 及 4 个特征值（0x0001 CAN 数据 / 0x0002 CAN 过滤 / 0x0003 GPS 数据 /
 *    0x0004 GPS 时间）。
 * 7. service->start()：服务正式注册进 GATT 属性表。
 * 8. 开始广播，等手机来连。
 */
void initRaceChronoBle() {
	// 启动 BLE 协议栈（协议层：初始化蓝牙控制器和 GAP 主机层）。
	NimBLEDevice::init(kDeviceName);
	// 声明本设备"无输入无输出"安全能力：手机（尤其 iOS）连接时会发起安全请求，
	// 不声明时部分手机会在配对协商阶段直接断开。
	NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

	// 创建 GATT 服务端：本固件从此作为“数据提供方”等待手机连接。
	g_rcBleServer = NimBLEDevice::createServer();
	// 注册连接/断开事件回调（见上方 ServerCallbacks）。
	g_rcBleServer->setCallbacks(new ServerCallbacks());

	// 默认过滤模式：全部拒发（手机还没点名订阅任何数据前，什么都别推）。
	// 互斥锁只创建一次（防止重复初始化时把旧锁句柄覆盖掉造成泄漏）。
	if (g_rcPidFilterState.mutex == nullptr) {
		// 创建 FreeRTOS 互斥锁：保证 BLE 回调和推送任务不会同时改过滤表。
		g_rcPidFilterState.mutex = xSemaphoreCreateMutex();
	}
	// 初始状态：全部拒发。
	g_rcPidFilterState.allowAll = false;
	// 间隔 0 毫秒（该模式暂未启用）。
	g_rcPidFilterState.allowAllIntervalMs = 0;
	// 订阅列表为空。
	g_rcPidFilterState.requestedPidCount = 0;

	// 创建过滤命令队列：容量 kFilterRequestQueueSize(8)，每个元素装一整个 RcFilterRequest 结构（按值拷贝进出）。
	g_rcPidFilterRequestQueue = xQueueCreate(kFilterRequestQueueSize, sizeof(RcFilterRequest));

	// 创建服务(0x1FF8)和它下面的 6 个特征值(0x0001~0x0006)：
	// CAN 数据 / CAN 过滤 / GPS 数据 / GPS 时间 / Monitor 配置 / Monitor 数值。
	auto* service = createRaceChronoService();
	createCanMainCharacteristic(service);
	createCanFilterCharacteristic(service);
	createGpsMainCharacteristic(service);
	createGpsTimeCharacteristic(service);
	createMonitorConfigCharacteristic(service);
	createMonitorValuesCharacteristic(service);

	// 启动服务（协议层：正式注册进 GATT 属性表，手机随后可以发现这个服务）。
	service->start();
	// 开始广播，等手机来连。
	startRaceChronoAdvertising();

	ESP_LOGI(TAG, "RaceChrono BLE ready (NimBLE-Arduino)");
}

/*
 * 【中文说明】判断“此刻能否立即发送一条 notify”。
 *
 * 蓝牙控制器采用“信用”(credit)流控：每条连接同时只允许有限个数据包在途。
 * bluedroid 栈提供 esp_ble_get_cur_sendable_packets_num(连接ID) 查询剩余配额，
 * 配额为 0 时再发会失败甚至报 “Unknown connection ID”、L2CAP 之类的错误；
 * NimBLE 栈没有这个查询 API，缓冲不足时协议栈自行安全丢弃。本函数先确认已连接
 * （连接标志有效且连接 ID 不是 0xFFFF 哨兵），再按栈分别处理（见实现）。
 * rc_ble_tasks 的高频推送任务每轮都用它当闸门，避免撑爆控制器发送缓冲。
 * 返回值：true = 现在能发一条；false = 不能发（未连接或没配额）。
 */
bool bleCanSendNotification() {
    // 检查 1：确实有手机连着（连接标志有效、连接 ID 不是哨兵值）。
    if (!g_rcBleConnected || g_rcBleConnId == kInvalidBleConnId) return false;
#if defined(CONFIG_BLUEDROID_ENABLED)
    // bluedroid 栈（ESP32 经典款等）：显式信用流控，配额为 0 时必须停手。
    // 检查 2：向协议栈查询这条连接剩余的“发送配额”（还能立即发出的包数，信用流控机制）。
    const uint16_t sendablePackets = esp_ble_get_cur_sendable_packets_num(g_rcBleConnId);
    // 配额至少还剩 1 个包才放行。
    return sendablePackets > 0;
#elif defined(CONFIG_NIMBLE_ENABLED)
    // NimBLE 栈（ESP32-S3 等的 3.x SDK 唯一预编译栈）：没有等价的“剩余配额”
    // 查询 API。缓冲不足时协议栈会自己安全地丢弃 notify（ble_gatts_notify_custom
    // 返回 ENOMEM，库把它记为一次 onStatus 错误回调，不会崩），所以这里放行、
    // 交给栈自限流。高频推送任务的 20Hz/50Hz 节奏本身远低于蓝牙带宽上限。
    return true;
#else
    // 两个栈都没启用：蓝牙根本没编进固件，闸门保持关闭。
    return false;
#endif
}

/*
 * 【中文说明】创建 RaceChrono 主服务（UUID 0x1FF8）。
 *
 * 库层面：在 GATT 属性表里开一个新的服务容器，后面的 4 个特征值都挂在它下面。
 * 参数：无。返回值：新建服务的 NimBLEService 指针（供后续 createCharacteristic 使用）。
 */
static NimBLEService* createRaceChronoService() {
	// 以 16 位 UUID 0x1FF8 在 GATT 表里开一个新服务容器（手机按这个 UUID 定位服务）。
	// NimBLEUUID 有 uint16_t 构造，自动补全成标准 128 位基 UUID 形态。
	return g_rcBleServer->createService(NimBLEUUID(kServiceUuid));
}

/*
 * 【中文说明】创建 CAN 数据主特征值（UUID 0x0001）——CAN 帧数据从这里发给手机。
 *
 * 参数 service：所属的 0x1FF8 服务。
 * 属性位（properties，向手机声明“这个特征值能干什么”的标志位）：
 * - NIMBLE_PROPERTY::READ：允许手机主动来“读”当前值（notify 推送之外的补充手段）；
 * - NIMBLE_PROPERTY::NOTIFY：允许固件主动“推送”新值给手机——本项目发数据的主要方式。
 * 注意：不需要手动挂 BLE2902/CCCD 描述符——NimBLE-Arduino 对带 NOTIFY/INDICATE 属性的
 * 特征值自动创建 CCCD（手机订阅 notify 用的标准描述符）。
 * 最后写入 4 字节全 0 初始值，让特征值在真实数据发出前就有确定内容。
 */
static void createCanMainCharacteristic(NimBLEService* service) {
	// UUID 0x0001，属性位 = 可读(READ) | 可推送(NOTIFY)：声明这个特征值“既能被读、又能被推送”。
	g_rcBleMainChar = service->createCharacteristic(
		NimBLEUUID(kCanMainCharUuid),
		NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
	// 诊断探针：看手机有没有来订阅/读这个特征值（不参与业务）。
	g_rcBleMainChar->setCallbacks(new DiagCallbacks("0x0001"));
	// 挂人读名称描述符：nRF Connect 里显示“CAN 数据”，调试时一眼可辨。
	addUserDescription(g_rcBleMainChar, "RaceChrono CAN data (notify)");

	// 4 字节全 0 占位初始值：保证真正发数前特征值内容确定（真实载荷是 13 字节，见 rc_ble_helper.cpp）。
	uint8_t initValue[4] = {0, 0, 0, 0};
	g_rcBleMainChar->setValue(initValue, sizeof(initValue));
}

/*
 * 【中文说明】创建 CAN 过滤特征值（UUID 0x0002）——手机往这里“写”订阅命令。
 *
 * 参数 service：所属的 0x1FF8 服务。
 * 属性位只有 NIMBLE_PROPERTY::WRITE（只可写）：方向与 0x0001 相反，是手机→固件的命令通道。
 * 写入内容由 FilterCallbacks::onWrite 处理。
 */
static void createCanFilterCharacteristic(NimBLEService* service) {
	// UUID 0x0002，属性位 = 只可写(WRITE)：手机→固件的命令通道，与 0x0001 的方向相反。
	auto* filterChar = service->createCharacteristic(
		NimBLEUUID(kCanFilterCharUuid),
		NIMBLE_PROPERTY::WRITE);
	// 注册写入回调：手机一写，FilterCallbacks::onWrite 就被触发（解析并入队）。
	filterChar->setCallbacks(new FilterCallbacks("0x0002"));
	// 挂人读名称描述符：nRF Connect 里显示“CAN 过滤”。
	addUserDescription(filterChar, "RaceChrono CAN filter (write)");
}

/*
 * 【中文说明】创建 GPS 数据主特征值（UUID 0x0003）——经纬度/海拔/速度等从这里发给手机。
 *
 * 参数 service：所属的 0x1FF8 服务。
 * 按 RaceChrono DIY 协议，0x0003 承载 GPS 位置与运动数据，必须支持 READ + NOTIFY：
 * 手机既可以主动读一次，也可以订阅持续推送。
 * 载荷固定 20 字节（恰好是默认 MTU 23 字节下可用的净荷上限），布局：
 * 字节0..2 = 同步位+小时内时间；字节3 = 定位质量+卫星数；字节4..7 = 纬度；字节8..11 = 经度；
 * 字节12..13 = 海拔；字节14..15 = 速度；字节16..17 = 航向；字节18 = HDOP；字节19 = VDOP
 * （具体编码见 rc_ble_helper.cpp 的 buildRcGpsMainPayload）。
 */
static void createGpsMainCharacteristic(NimBLEService* service) {
	// UUID 0x0003，属性位 = 可读 | 可推送（协议要求两者都支持：手机可单次读，也可订阅持续推送）。
	g_rcBleGpsMainChar = service->createCharacteristic(
		NimBLEUUID(kGpsMainCharUuid),
		NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
	// 诊断探针：看手机有没有来订阅/读这个特征值（不参与业务）。
	g_rcBleGpsMainChar->setCallbacks(new DiagCallbacks("0x0003"));
	// 挂人读名称描述符：nRF Connect 里显示“GPS 数据”。
	addUserDescription(g_rcBleGpsMainChar, "RaceChrono GPS data (notify)");

	// 20 字节占位初始值：每个字段都填协议定义的“无效”哨兵值——
	// 字节3 卫星数=0x3F；字节4..11 经纬度=0x7FFFFFFF；字节12..17 海拔/速度/航向=0xFFFF；
	// 字节18..19 HDOP/VDOP=0xFF。App 读到哨兵值即知该字段暂无有效数据。
	uint8_t initValue[20] = {
		0x00, 0x00, 0x00,
		0x3F,
		0x7F, 0xFF, 0xFF, 0xFF,
		0x7F, 0xFF, 0xFF, 0xFF,
		0xFF, 0xFF,
		0xFF, 0xFF,
		0xFF, 0xFF,
		0xFF,
		0xFF
	};
	// 把占位值写入特征值（真实 20 字节载荷布局见 rc_ble_helper.cpp 的 buildRcGpsMainPayload）。
	g_rcBleGpsMainChar->setValue(initValue, sizeof(initValue));
}

/*
 * 【中文说明】创建 GPS 时间特征值（UUID 0x0004）——GPS 日期+小时从这里发给手机。
 *
 * 参数 service：所属的 0x1FF8 服务。
 * 按 RaceChrono DIY 协议，0x0004 承载 GPS 日期和小时，并带上与 GPS 主特征值相同的
 * 3 位同步计数器（syncBits，手机用它把两个 GPS 特征值的数据配成同一时刻的一对），
 * 必须支持 READ + NOTIFY。载荷固定 3 字节，初始为全 0，保证编码真实时间前内容确定。
 */
static void createGpsTimeCharacteristic(NimBLEService* service) {
	// UUID 0x0004，属性位 = 可读 | 可推送。
	g_rcBleGpsTimeChar = service->createCharacteristic(
		NimBLEUUID(kGpsTimeCharUuid),
		NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
	// 诊断探针：看手机有没有来订阅/读这个特征值（不参与业务）。
	g_rcBleGpsTimeChar->setCallbacks(new DiagCallbacks("0x0004"));
	// 挂人读名称描述符：nRF Connect 里显示“GPS 时间”。
	addUserDescription(g_rcBleGpsTimeChar, "RaceChrono GPS time (read/notify)");

	// 3 字节全 0 占位初始值（真实载荷布局见 rc_ble_helper.cpp 的 buildRcGpsTimePayload）。
	uint8_t initValue[3] = {0x00, 0x00, 0x00};
	g_rcBleGpsTimeChar->setValue(initValue, sizeof(initValue));
}

/*
 * 【中文说明】创建 Monitor 监控配置特征值（UUID 0x0005）。
 *
 * 协议属性 = INDICATE | WRITE：固件用它向 App 推配置（indicate，带 App 回执确认），
 * App 用它回执（write）。本固件只发一条“Remove all”空配置（详见 MonitorCallbacks 注释），
 * 但特征值必须存在——App 勾选 Monitor 能力时会校验它，缺失即 1 秒静默断开。
 */
static void createMonitorConfigCharacteristic(NimBLEService* service) {
	// UUID 0x0005，属性位 = 可指示(INDICATE，带确认的推送) | 可写(WRITE，App 回执通道)。
	g_rcBleMonitorConfigChar = service->createCharacteristic(
		NimBLEUUID(kMonitorConfigCharUuid),
		NIMBLE_PROPERTY::INDICATE | NIMBLE_PROPERTY::WRITE);
	// 注册 Monitor 回调：订阅 indicate 时发空配置，收到 App 回执时记录。
	g_rcBleMonitorConfigChar->setCallbacks(new MonitorCallbacks("0x0005"));
	// 挂人读名称描述符：nRF Connect 里显示“监控配置”。
	addUserDescription(g_rcBleMonitorConfigChar, "RaceChrono monitor config (indicate/write)");
}

/*
 * 【中文说明】创建 Monitor 监控数值特征值（UUID 0x0006）。
 *
 * 协议属性 = WRITE_WITHOUT_RESPONSE（无回执写）：App 把监控到的数值批量写进来
 * （每条最多 4 个值）。本固件只记录日志，不参与业务——保留通道是为了能力声明完整，
 * 让 App 勾选 Monitor 时校验通过。
 */
static void createMonitorValuesCharacteristic(NimBLEService* service) {
	// UUID 0x0006，属性位 = 无回执写（WRITE_WITHOUT_RESPONSE，协议规定如此）。
	auto* monitorValuesChar = service->createCharacteristic(
		NimBLEUUID(kMonitorValuesCharUuid),
		NIMBLE_PROPERTY::WRITE_NR);
	// 注册 Monitor 回调：App 写监控数值时记录（不处理）。
	monitorValuesChar->setCallbacks(new MonitorCallbacks("0x0006"));
	// 挂人读名称描述符：nRF Connect 里显示“监控数值”。
	addUserDescription(monitorValuesChar, "RaceChrono monitor values (write)");
}

/*
 * 【中文说明】开始 BLE 广播(advertising)。
 *
 * 广播 = 设备在未连接状态下周期性对外发送的小数据包，内容含设备名和服务 UUID 列表，
 * 手机靠它“发现”本设备。这里把 0x1FF8 服务 UUID 加进广播包——
 * RaceChrono App 扫描时按这个 UUID 过滤，就能认出本设备并发起连接。
 * 广播间隔 32*0.625=20ms ~ 160*0.625=100ms：太密费电、太疏手机扫描发现慢，
 * 与能跑通的参考实现（timurrrr/arduino-RaceChrono）对齐。
 * 设备名：NimBLE-Arduino 会把它放进扫描响应包（scan response），App 扫描列表里显示的就是它。
 */
static void startRaceChronoAdvertising() {
	// 拿到全局广播对象。
	auto* advertising = NimBLEDevice::getAdvertising();
	// 把服务 UUID 0x1FF8 写进广播内容：App 扫描时按它认出本设备。
	advertising->addServiceUUID(NimBLEUUID(kServiceUuid));
	// 设备名进扫描响应包：手机扫描列表显示“Jackies BRZ”。
	advertising->setName(kDeviceName);
	// 广播间隔（单位=0.625ms 槽）：20ms~100ms，兼顾发现速度与功耗。
	advertising->setMinInterval(32);
	advertising->setMaxInterval(160);
	// 正式开始周期性广播。
	advertising->start();
}

/*
 * 【中文说明】用轮询(round-robin)方式选出下一个要推送的已激活 PID。
 *
 * 从游标位置起逐个检查订阅列表，返回第一条 active=true 的记录；到表尾就绕回表头继续
 * （取模实现环形遍历），保证每个订阅都被公平轮到。本函数只负责“选谁”，
 * 不检查推送间隔是否已到——间隔由调用方 rc_ble_tasks 用 markPidSent 记录的时间戳判断。
 * 遍历期间持有互斥锁，保证多任务并发下看到一致的列表。
 *
 * 参数：
 * - requestedPidCursor：轮询游标（传入上次位置，返回时已推进到下一位置；无单位，是数组下标）。
 * - outRequestedPid：输出参数，被选中条目的拷贝（含 PID 与 active 标志）。
 * - outRequestedPidIndex：输出参数，被选中条目在列表中的下标（调用方要用它回写“刚发过”的时间戳）。
 * 返回值：true = 找到了激活的 PID；false = 列表为空或没有激活条目。
 */
bool PidFilterState::nextPid(
	size_t& requestedPidCursor,
	RequestedPid& outRequestedPid,
	size_t& outRequestedPidIndex) const {
	// 上锁：portMAX_DELAY=拿不到就无限等；pdTRUE 是 FreeRTOS 表示“成功”的常量。
	if (xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) {
		return false;
	}

	bool found = false;

	// 列表非空才需要找。
	if (requestedPidCount > 0) {
		// 游标越界（比如列表刚被缩短）就绕回 0。
		if (requestedPidCursor >= requestedPidCount) {
			requestedPidCursor = 0;
		}

		// 从游标位置开始，最多把整张表扫一遍。
		for (size_t checkedPid = 0; checkedPid < requestedPidCount; ++checkedPid) {
			// 环形前进：取模让下标越过表尾后绕回开头，保证轮询公平。
			const size_t pidIndex = (requestedPidCursor + checkedPid) % requestedPidCount;
			const RequestedPid& requested = requestedPids[pidIndex];

			// 跳过未激活的订阅。
			if (!requested.active) {
				continue;
			}

			// 把选中条目拷贝给调用方。
			outRequestedPid = requested;
			// 告诉调用方选中的下标（调用方用它回写“刚发过”的时间戳）。
			outRequestedPidIndex = pidIndex;
			// 游标推进到下一条，下次从它后面接着轮。
			requestedPidCursor = (pidIndex + 1) % requestedPidCount;
			found = true;
			break;
		}
	}

	// 解锁（与 xSemaphoreTake 成对出现）。
	xSemaphoreGive(mutex);
	// true=找到了激活 PID；false=列表为空或没有激活条目。
	return found;
}

/*
 * 【中文说明】把当前过滤表做一次“线程安全快照”，拷贝进调用方提供的缓冲区。
 *
 * 为什么要拷贝而不拿着锁慢慢用？过滤表同时被 BLE 回调（手机改订阅）和推送任务访问，
 * 如果推送任务持着锁去做取数、打包、发送等慢操作，手机改订阅就会被卡住很久。
 * 所以这里只在锁内快速拷贝一份，之后的处理全部基于这份快照、不再占锁。
 *
 * 参数（都是输出参数）：
 * - outAllowAll：true = 放行全部模式；false = 白名单模式。
 * - outAllowAllIntervalMs：放行全部模式下的推送间隔（毫秒）。
 * - outRequestedPids：输出数组（容量必须是 kMaxRequestedPids=16），接收订阅条目拷贝。
 * - outRequestedPidCount：实际拷贝的条数（0~16）。
 * 返回值：无。若拿锁失败则输出保持“空”默认值（本实现用 portMAX_DELAY 等待，几乎不会发生）。
 */
void PidFilterState::snapshot(
	bool& outAllowAll,
	uint16_t& outAllowAllIntervalMs,
	RequestedPid (&outRequestedPids)[kMaxRequestedPids],
	size_t& outRequestedPidCount) const {
	// 先把输出清成默认值：就算后面拿锁失败，调用方拿到的也是干净的空状态。
	outAllowAll = false;
	outAllowAllIntervalMs = 0;
	outRequestedPidCount = 0;

	// 上锁（同 nextPid：拿不到就一直等）。
	if (xSemaphoreTake(mutex, portMAX_DELAY) != pdTRUE) {
		return;
	}

	// 锁内快速拷贝标量字段。
	outAllowAll = allowAll;
	outAllowAllIntervalMs = allowAllIntervalMs;
	outRequestedPidCount = requestedPidCount;
	// 防御性钳位：条数不能超过数组容量（正常流程到不了这里）。
	if (outRequestedPidCount > kMaxRequestedPids) {
		outRequestedPidCount = kMaxRequestedPids;
	}

	// 逐条拷贝订阅条目。
	for (size_t i = 0; i < outRequestedPidCount; ++i) {
		outRequestedPids[i] = requestedPids[i];
	}

	// 解锁。
	xSemaphoreGive(mutex);
}
