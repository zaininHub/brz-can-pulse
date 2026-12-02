/* rc_ble.cpp — RaceChrono BLE GATT 服务端的实现（设备名 “BRZ CAN Pulse”）
 *
 * 数据流角色：固件的“蓝牙发射台”。启动时 initRaceChronoBle() 建立 GATT 服务（服务 UUID 0x1FF8，
 * RaceChrono DIY BLE 协议）并开始广播；手机 RaceChrono App 扫描到后主动连上来；之后 rc_ble_tasks
 * 的定时任务从 can_frame_cache（CAN 帧缓存）/ gps_cache（GPS 缓存）取数，用 rc_ble_helper 打包，
 * 再通过本文件创建并导出的特征值对象 notify 推给手机。本文件还维护 PID 过滤表
 * （g_rcPidFilterState：手机点名订阅哪些 CAN ID）和过滤命令队列（g_rcPidFilterRequestQueue）。
 * 移植自 GPL-3.0 项目 DinoLeung/can-pulse。
 *
 * 本文件用到的概念：
 * - BLE / GATT / 服务 / 特征值 / notify / 广播：见 rc_ble.h 头注释，此处不重复。
 * - GATT 服务端 vs 客户端：本固件是服务端（提供数据），手机是客户端（消费数据）。连接虽是手机发起的，
 *   但数据方向是固件→手机（notify 推送）。
 * - 回调(callback)：把函数注册给 BLE 库，事件（连接/断开/写入）发生时库反过来调用它。回调跑在 BLE
 *   协议栈自己的任务上下文里，必须快进快出——这里只改标志、发队列消息。
 * - conn_id（连接 ID）：BLE 栈给每条连接的编号，操作“某条连接”的 API 都要带上它。
 * - MTU（Maximum Transmission Unit，最大传输单元）：单条 BLE 数据包的字节上限，默认 23 字节
 *   （净荷 20）。GPS 主特征值载荷正好 20 字节，用默认 MTU 就能发，无需协商更大的 MTU。
 * - 连接间隔(connection interval)：BLE 连上后双方约定的通信节拍（每隔几毫秒交换一次包）；
 *   过滤表里的 intervalMs 是应用层自己的推送节流，与它不是一回事。
 * - 发送配额(credits)：蓝牙控制器限制同时在途的包数，发超了会报错；
 *   bleCanSendNotification() 就是查配额的闸门。
 */
#include "rc_ble.h"
#include <Arduino.h>
#include <BLE2902.h>
#include <BLEDevice.h>
// 注意：不再包含 esp_gatt_common_api.h —— 那是 bluedroid 栈的私有头。
// ESP32-S3 的 ESP-IDF 预编译库(3.3.12)只带 NimBLE 蓝牙栈（sdkconfig 里
// CONFIG_BT_NIMBLE_ENABLED=y、bluedroid 关闭），Arduino BLE 库在 S3 上自动
// 以 NimBLE 形态编译。上游 can-pulse 摸 bluedroid API 的两处已改为栈无关写法：
// onConnect 回调签名与发送配额闸门（见下方 ServerCallbacks 和 bleCanSendNotification）。
#include <freertos/queue.h>
#include "rc_ble_helper.h"
#include "esp_log.h"

// 日志标签：ESP_LOGI/ESP_LOGE 打日志时的前缀 [rc_ble]，方便在串口监视器里过滤本文件的日志。
static const char *TAG = "rc_ble";

// ---- 文件内私有辅助函数的前向声明（先向编译器报名字，实现都在本文件下方；static=仅本文件可见）----
static BLEService* createRaceChronoService();
static void createCanMainCharacteristic(BLEService* service);
static void createCanFilterCharacteristic(BLEService* service);
static void createGpsMainCharacteristic(BLEService* service);
static void createGpsTimeCharacteristic(BLEService* service);
static void startRaceChronoAdvertising();

// ---- 全局对象定义（声明见 rc_ble.h，供 rc_ble_tasks.cpp 等共用）----
PidFilterState g_rcPidFilterState;
// PID 过滤表：手机订阅了哪些 CAN PID（结构详解见 rc_ble.h）。
QueueHandle_t g_rcPidFilterRequestQueue;
// 过滤命令队列：手机写来的订阅命令先入队，推送任务再取走执行，避免在 BLE 回调里干重活。

// BLE GATT 服务端对象（由 initRaceChronoBle() 创建）：本固件的“蓝牙服务台”。
BLEServer* g_rcBleServer;
// CAN 主特征值(0x0001)：推送任务对它 setValue+notify，CAN 数据从这发。
BLECharacteristic* g_rcBleMainChar;
// GPS 主特征值(0x0003)：推送任务对它 setValue+notify，GPS 数据从这发。
BLECharacteristic* g_rcBleGpsMainChar;
// GPS 时间特征值(0x0004)：推送任务对它 setValue+notify，日期小时从这发。
BLECharacteristic* g_rcBleGpsTimeChar;
// 手机连接标志（volatile 原因见 rc_ble.h）：BLE 回调写，推送任务读。
volatile bool g_rcBleConnected;
// 当前连接 ID，未连接时为 0xFFFF。
uint16_t g_rcBleConnId;

/*
 * 【中文说明】BLE 服务端事件回调：跟踪 RaceChrono 的连接与断开。
 *
 * BLE 连接有完整生命周期：手机连上 → 数据交换 → 断开（用户主动或信号原因）。
 * BLEServerCallbacks 是 BLE 库提供的事件基类，重写其虚函数后，库会在事件发生时回调：
 * - onConnect：手机连上时触发。记录连接标志和连接 ID，推送任务看到标志才会开始发数据。
 * - onDisconnect：断开时触发。清标志，并向过滤命令队列塞一条“全部停发”(DenyAll)，
 *   避免手机不在了固件还在空推；然后重启广播，让设备恢复可发现、可重连。
 * 注意：回调运行在 BLE 协议栈的任务上下文里，必须快进快出——这里只改标志、发队列消息，不做耗时操作。
 */
/**
 * @brief BLE server callbacks used to track RaceChrono connection state.
 *
 * This class hooks into the ESP32 BLE server lifecycle events. When the
 * RaceChrono app connects, `onConnect()` sets the global connection flag so
 * other tasks know a client is present. When the client disconnects,
 * `onDisconnect()` clears the flag and restarts advertising so the device
 * becomes discoverable again.
 */
class ServerCallbacks : public BLEServerCallbacks {
	public:
	void onConnect(BLEServer*, ble_gap_conn_desc* desc) override {
		// 置位“已连接”标志：推送任务看到它才开始向手机发数据。
		g_rcBleConnected = true;
		// 记下 BLE 栈分配的连接 ID（之后查询发送配额等 API 都要靠它指明“哪条连接”）。
		// NimBLE 栈：连接编号在 gap 连接描述符(desc)的 conn_handle 字段里。
		// （bluedroid 版签名是 esp_ble_gatts_cb_param_t* + param->connect.conn_id，
		//  S3 的 3.3.12 SDK 只有 NimBLE 栈，故用 NimBLE 签名。）
		g_rcBleConnId = desc->conn_handle;
		ESP_LOGI(TAG, "RaceChrono connected");
	}
	void onDisconnect(BLEServer* server) override {
		// 清除连接标志：推送任务随即停止发送。
		g_rcBleConnected = false;
		// 连接 ID 复位为“无效”哨兵值。
		g_rcBleConnId = kInvalidBleConnId;
		ESP_LOGI(TAG, "RaceChrono disconnected");
		// 构造一条“全部停发”(DenyAll)命令入队：手机都断开了，别再白白推送，省电也省蓝牙带宽。
		RcFilterRequest msg{RcFilterCommand::DenyAll, 0, 0};
		// 入队；第 3 个参数 0 = 等待 0 拍（队列满就放弃）——回调跑在 BLE 栈的任务里，绝不能阻塞。
		xQueueSend(g_rcPidFilterRequestQueue, &msg, 0);
		// 重新开始广播(advertising)：让设备再次可被发现，手机下次能搜到并重连。
		server->getAdvertising()->start();
	}
};

/*
 * 【中文说明】CAN 过滤特征值(0x0002)的写入回调。
 *
 * RaceChrono 通过向 0x0002 特征值“写(write)”一串二进制字节来下发过滤命令，控制
 * “固件该推哪些 CAN 帧、隔多久推一次”。报文第 0 字节是命令类型
 * （0=全部停发 / 1=全部放行+间隔 / 2=放行单个 PID+间隔），具体格式见 rc_ble_helper.cpp 的
 * parseFilterRequest。BLECharacteristicCallbacks 是库提供的特征值事件基类，
 * onWrite 在手机写入时被触发。本回调只做“解析 + 入队”两件事（队列满则记错误日志）；
 * 真正按命令更新过滤表的是 rc_ble_tasks 里的过滤任务。
 */
/**
 * @brief Callback handler for the RaceChrono CAN filter characteristic.
 *
 * RaceChrono writes commands to characteristic 0x0002 to control which CAN
 * frames the device should transmit over BLE. For now this implementation
 * only logs the write length, but later this will parse filter commands such
 * as "allow PID", "deny all", or "allow all" with a requested interval.
 */
class FilterCallbacks : public BLECharacteristicCallbacks {
	public:
	void onWrite(BLECharacteristic* characteristic) override {
		// 取出手机写入的原始字节。NimBLE 合并版 BLE 库的 getValue() 返回 Arduino String（不是 std::string），
		// 下面的 empty()/c_str()/length() 用法都按 String 来；parseFilterRequest 需要 std::string，就地包一层转换。
		const String value = characteristic->getValue();  // NimBLE 合并版返回 Arduino String

		// 空写入直接忽略。
		if (value.isEmpty()) return;  // Arduino String 的判空方法（std::string 是 empty()）

		// 解析结果放进这个结构。
		RcFilterRequest msg{};
		// 按协议格式解析（命令类型+参数，详见 rc_ble_helper.cpp 的 parseFilterRequest）；长度不对/命令未知都算失败。
		if (!parseFilterRequest(std::string(value.c_str(), value.length()), msg)) {  // String→std::string 字节容器转换
			ESP_LOGE(TAG, "Invalid RaceChrono filter payload");
			return;
		}

		// 解析成功就入队给推送任务处理；第 3 参数 0 = 队列满不等待、立即返回（回调里不能阻塞）。
		if (xQueueSend(g_rcPidFilterRequestQueue, &msg, 0) != pdTRUE) {
			ESP_LOGE(TAG, "RaceChrono filter queue full");
		}
	}
};

/*
 * 【中文说明】初始化 RaceChrono BLE 服务端（程序启动时被 setup 调用一次）。
 *
 * 步骤：
 * 1. BLEDevice::init(设备名)：启动 ESP32 BLE 协议栈（协议层：初始化蓝牙控制器与 GAP 层，
 *    设备名将出现在广播包和手机扫描列表里）。
 * 2. createServer()：创建 GATT 服务端——本设备从此可作为“数据提供方”接受手机接入。
 * 3. setCallbacks()：注册连接/断开回调。
 * 4. 初始化 PID 过滤表（默认全部拒发）并创建过滤命令队列。
 * 5. 创建服务 0x1FF8 及 4 个特征值（0x0001 CAN 数据 / 0x0002 CAN 过滤 / 0x0003 GPS 数据 /
 *    0x0004 GPS 时间）。
 * 6. service->start()：服务正式注册进 GATT 属性表。
 * 7. 开始广播，等手机来连。
 */
/**
 * @brief Initialise the RaceChrono BLE service and start advertising.
 *
 * This function sets up the ESP32 BLE stack, creates the RaceChrono GATT
 * service (UUID 0x1FF8), and registers the required characteristics:
 *
 * - 0x0001 : CAN main characteristic (READ + NOTIFY)
 * - 0x0002 : CAN filter characteristic (WRITE)
 * - 0x0003 : GPS main characteristic (READ + NOTIFY)
 * - 0x0004 : GPS time characteristic (READ + NOTIFY)
 *
 * After the service is started the device begins advertising so the
 * RaceChrono mobile app can discover and connect to it.
 */
void initRaceChronoBle() {
	// 启动 BLE 协议栈（协议层：初始化蓝牙控制器和 GAP 主机层），并设置广播用设备名。
	BLEDevice::init(kDeviceName);

	// 创建 GATT 服务端：本固件从此作为“数据提供方”等待手机连接。
	g_rcBleServer = BLEDevice::createServer();
	// 注册连接/断开事件回调（见上方 ServerCallbacks）。
	g_rcBleServer->setCallbacks(new ServerCallbacks());

	// 默认过滤模式：全部拒发（手机还没点名订阅任何数据前，什么都别推）。
	// Default to deny all mode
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

	// 创建服务(0x1FF8)和它下面的 4 个特征值(0x0001~0x0004)。
	auto* service = createRaceChronoService();
	createCanMainCharacteristic(service);
	createCanFilterCharacteristic(service);
	createGpsMainCharacteristic(service);
	createGpsTimeCharacteristic(service);

	// 启动服务（协议层：正式注册进 GATT 属性表，手机随后可以发现这个服务）。
	service->start();
	// 开始广播，等手机来连。
	startRaceChronoAdvertising();

	ESP_LOGI(TAG, "RaceChrono BLE ready");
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
/**
 * @brief Check if a BLE notification can be sent immediately.
 *
 * This function verifies two conditions before allowing a notify operation:
 *
 * 1. A valid BLE connection is active.
 * 2. The BLE stack has transmit headroom (credits on bluedroid; on NimBLE the
 *    stack silently drops when buffers run out, so it always reports ready).
 *
 * The ESP32 BLE controller limits how many packets can be in-flight at any
 * given time. On the bluedroid stack `esp_ble_get_cur_sendable_packets_num()`
 * exposes the remaining transmit credits; when it reaches zero, additional
 * notifications would fail. The NimBLE stack has no such query and drops
 * excess notifications safely instead.
 *
 * This function is intended to be used as a guard in high-frequency notify
 * tasks (e.g. CAN or GPS streaming) to prevent:
 * - BLE stack errors (e.g. "Unknown connection ID", L2CAP issues)
 * - Overrunning the controller transmit buffer
 *
 * @return true if a notification can be sent right now, false otherwise.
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
    // NimBLE 栈（ESP32-C3/S3 等的 3.x SDK 唯一预编译栈）：没有等价的“剩余配额”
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
 * 参数：无。返回值：新建服务的 BLEService 指针（供后续 createCharacteristic 使用）。
 */
/**
 * @brief Create the primary RaceChrono BLE service.
 *
 * This helper allocates the GATT service that hosts the RaceChrono
 * characteristics used by the mobile app.
 *
 * @return Pointer to the created BLE service.
 */
static BLEService* createRaceChronoService() {
	// 以 16 位 UUID 0x1FF8 在 GATT 表里开一个新服务容器（手机按这个 UUID 定位服务）。
	return g_rcBleServer->createService(BLEUUID(kServiceUuid));
}

/*
 * 【中文说明】创建 CAN 数据主特征值（UUID 0x0001）——CAN 帧数据从这里发给手机。
 *
 * 参数 service：所属的 0x1FF8 服务。
 * 属性位（properties，向手机声明“这个特征值能干什么”的标志位）：
 * - PROPERTY_READ：允许手机主动来“读”当前值（notify 推送之外的补充手段）；
 * - PROPERTY_NOTIFY：允许固件主动“推送”新值给手机——本项目发数据的主要方式。
 * BLE2902 描述符：协议标准的 CCCD（Client Characteristic Configuration Descriptor，客户端配置
 * 描述符）。手机订阅 notify 时写它，BLE 库据此知道“这台手机要听推送”。
 * 最后写入 4 字节全 0 初始值，让特征值在真实数据发出前就有确定内容。
 */
/**
 * @brief Create the RaceChrono CAN main characteristic.
 *
 * This characteristic is used for RaceChrono data notifications. It is
 * configured with READ and NOTIFY properties and initialised with a small
 * zeroed value so the attribute exists with known contents before the first
 * real payload is sent.
 *
 * @param service The RaceChrono BLE service that will own the characteristic.
 */
static void createCanMainCharacteristic(BLEService* service) {
	// UUID 0x0001，属性位 = 可读(READ) | 可推送(NOTIFY)：声明这个特征值“既能被读、又能被推送”。
	g_rcBleMainChar = service->createCharacteristic(
		BLEUUID(kCanMainCharUuid),
		BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
	// 挂上 BLE2902 描述符（协议标准的 CCCD 客户端配置描述符）：手机靠它订阅/退订本特征值的 notify。
	g_rcBleMainChar->addDescriptor(new BLE2902());

	// 4 字节全 0 占位初始值：保证真正发数前特征值内容确定（真实载荷是 13 字节，见 rc_ble_helper.cpp）。
	uint8_t initValue[4] = {0, 0, 0, 0};
	g_rcBleMainChar->setValue(initValue, sizeof(initValue));
}

/*
 * 【中文说明】创建 CAN 过滤特征值（UUID 0x0002）——手机往这里“写”订阅命令。
 *
 * 参数 service：所属的 0x1FF8 服务。
 * 属性位只有 PROPERTY_WRITE（只可写）：方向与 0x0001 相反，是手机→固件的命令通道。
 * 写入内容由 FilterCallbacks::onWrite 处理。
 */
/**
 * @brief Create the RaceChrono CAN filter characteristic.
 *
 * RaceChrono writes filter commands to this characteristic to describe which
 * CAN identifiers it wants to receive and at what interval.
 *
 * @param service The RaceChrono BLE service that will own the characteristic.
 */
static void createCanFilterCharacteristic(BLEService* service) {
	// UUID 0x0002，属性位 = 只可写(WRITE)：手机→固件的命令通道，与 0x0001 的方向相反。
	auto* filterChar = service->createCharacteristic(
		BLEUUID(kCanFilterCharUuid),
		BLECharacteristic::PROPERTY_WRITE);
	// 注册写入回调：手机一写，FilterCallbacks::onWrite 就被触发（解析并入队）。
	filterChar->setCallbacks(new FilterCallbacks());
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
/**
 * @brief Create the RaceChrono GPS main characteristic.
 *
 * Per the RaceChrono BLE DIY API, UUID 0x0003 exposes GPS position and motion
 * data. This characteristic must support READ and NOTIFY so the app can both
 * poll and receive pushed updates for the latest GPS sample.
 *
 * The payload is 20 bytes and contains sync bits and time-from-hour, fix
 * quality and satellite count, latitude, longitude, altitude, speed, bearing,
 * HDOP, and VDOP.
 *
 * @param service The RaceChrono BLE service that will own the characteristic.
 */
static void createGpsMainCharacteristic(BLEService* service) {
	// UUID 0x0003，属性位 = 可读 | 可推送（协议要求两者都支持：手机可单次读，也可订阅持续推送）。
	g_rcBleGpsMainChar = service->createCharacteristic(
		BLEUUID(kGpsMainCharUuid),
		BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
	// 挂 CCCD 描述符，手机可订阅 notify。
	g_rcBleGpsMainChar->addDescriptor(new BLE2902());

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
/**
 * @brief Create the RaceChrono GPS time characteristic.
 *
 * Per the RaceChrono BLE DIY API, UUID 0x0004 exposes the GPS date and hour
 * packed together with the same 3-bit sync counter used by the GPS main
 * characteristic. This characteristic must support READ and NOTIFY.
 *
 * The payload is 3 bytes wide and is initialized to zero so the characteristic
 * exists with deterministic contents before valid GPS time is encoded.
 *
 * @param service The RaceChrono BLE service that will own the characteristic.
 */
static void createGpsTimeCharacteristic(BLEService* service) {
	// UUID 0x0004，属性位 = 可读 | 可推送。
	g_rcBleGpsTimeChar = service->createCharacteristic(
		BLEUUID(kGpsTimeCharUuid),
		BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
	// 挂 CCCD 描述符，手机可订阅 notify。
	g_rcBleGpsTimeChar->addDescriptor(new BLE2902());

	// 3 字节全 0 占位初始值（真实载荷布局见 rc_ble_helper.cpp 的 buildRcGpsTimePayload）。
	uint8_t initValue[3] = {0x00, 0x00, 0x00};
	g_rcBleGpsTimeChar->setValue(initValue, sizeof(initValue));
}

/*
 * 【中文说明】开始 BLE 广播(advertising)。
 *
 * 广播 = 设备在未连接状态下周期性对外发送的小数据包，内容含设备名和服务 UUID 列表，
 * 手机靠它“发现”本设备。这里把 0x1FF8 服务 UUID 加进广播包——
 * RaceChrono App 扫描时按这个 UUID 过滤，就能认出本设备并发起连接。
 */
/**
 * @brief Start BLE advertising for the RaceChrono service.
 *
 * This makes the device discoverable to the RaceChrono mobile app using the
 * service UUID configured for the DIY BLE device profile.
 */
static void startRaceChronoAdvertising() {
	// 拿到全局广播对象。
	auto* advertising = BLEDevice::getAdvertising();
	// 把服务 UUID 0x1FF8 写进广播内容：App 扫描时按它认出本设备。
	advertising->addServiceUUID(BLEUUID(kServiceUuid));
	// 正式开始周期性广播。
	BLEDevice::startAdvertising();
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
/**
 * @brief Select the next active requested PID using round-robin traversal.
 *
 * Iterates over the requested PID list starting from the current cursor
 * position and returns the first PID marked as active. The search wraps
 * around the list to ensure fair distribution across all requested PIDs.
 *
 * This function does not perform any timing or interval checks. It simply
 * selects the next active PID in a best-effort manner.
 *
 * The internal mutex is held during traversal to ensure a consistent view
 * of the requested PID list when accessed from multiple tasks.
 *
 * @param requestedPidCursor   In/out cursor for round-robin traversal. Will
 *                             be advanced to the next position after a PID
 *                             is selected.
 * @param outRequestedPid      Output copy of the selected requested PID.
 * @param outRequestedPidIndex Output index of the selected PID within the list.
 *
 * @return true if an active PID was found, false if none are active or the
 *         list is empty.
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
/**
 * @brief Take a thread-safe snapshot of the current filter configuration.
 *
 * This copies the current filter state (allow-all mode, interval, and
 * requested PID list) into caller-provided buffers. The copy is performed
 * under a mutex to ensure a consistent view of the state without requiring
 * the caller to hold the lock.
 *
 * This is typically used by the notify task to obtain a stable view of
 * filter configuration for a single iteration, avoiding prolonged lock
 * holding while processing or transmitting data.
 *
 * @param outAllowAll            Output flag indicating allow-all mode.
 * @param outAllowAllIntervalMs  Output interval for allow-all mode.
 * @param outRequestedPids       Output array to receive requested PID entries.
 * @param outRequestedPidCount   Output number of valid requested PIDs.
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
