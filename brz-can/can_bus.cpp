/* can_bus.cpp — CAN 总线（TWAI 控制器）的初始化实现。
 *
 * 数据流角色：链路「车辆 CAN 总线 → can_bus → can_tasks → can_frame_cache → rc_ble_tasks → BLE → 手机」的最前端。
 * initCanBus() 只负责把硬件配好（收发引脚、500 kbit/s 波特率、只听模式、全放行过滤）并启动控制器；
 * 真正收帧的是 can_tasks.cpp 里的 readCan1EnqueueTask()，它调用 twai_receive() 从本文件配置好的驱动接收队列里取帧。
 *
 * 本文件用到的单片机概念：
 * - TWAI（Two-Wire Automotive Interface）：乐鑫对芯片内置 CAN 控制器的叫法。标准用法三步走：
 *   twai_driver_install() 装驱动（分配内存、按配置初始化）→ twai_start() 启动 → twai_receive()/twai_transmit() 收发。
 * - CAN 收发器（transceiver）：把 ESP32 引脚上的 3.3V 逻辑信号翻译成 CAN_H/CAN_L 差分电平的芯片；
 *   微雪 ESP32-S3-RS485-CAN 板载了一颗隔离型收发器，固定接到 GPIO15（发）/GPIO16（收）。
 * - 波特率（bitrate）：总线每秒传送的位数。同一条总线上所有节点速率必须完全一致，否则帧校验必错、什么都收不到；
 *   2022 款起的 GR86/BRZ 原车 CAN 总线是 500 kbit/s。
 * - 驱动接收队列 rx_queue：TWAI 驱动在内存里开的中转缓冲区。硬件收到一帧先塞进队列，任务稍后再取走——
 *   万一任务那一瞬间没在等，帧也不会直接丢。
 * - 硬件过滤器（acceptance filter）：CAN 控制器可以按报文 ID 只放行部分帧。本设备选全放行，
 *   「用户想看哪些 ID」交给手机端 RaceChrono 通过 BLE 过滤特征（0x0002，定义见 rc_ble.h）动态决定，改过滤不用重刷固件。
 * - ESP_LOGE / ESP_LOGI：乐鑫日志宏，E=错误、I=信息，输出自带级别和时间戳，比 printf 好排查问题。
 */
#include "can_bus.h"
#include "esp_log.h"

static const char *TAG = "can_bus";
// 日志标签 TAG：ESP_LOGx 宏输出时标明这条日志来自哪个模块，方便在串口监视器里过滤；static 表示仅本文件可见。

// Waveshare ESP32-S3-RS485-CAN: on-board SN65HVD230-style isolated transceiver
// routes the ESP32-S3 TWAI controller to the CAN screw terminal (H/L).
// Confirmed against the vendor GPIO map: TXD2 = GPIO15 (TWAI TX), RXD2 = GPIO16 (TWAI RX).
// CAN 收发引脚：微雪板子的板载收发器出厂就焊死在这两个 GPIO 上（TXD2=GPIO15 发、RXD2=GPIO16 收），不能随意改。
// constexpr = 编译期常量；static = 仅本文件可见；gpio_num_t = 乐鑫表示 GPIO 编号的枚举类型。
static constexpr gpio_num_t CAN_TX_PIN = GPIO_NUM_15;
static constexpr gpio_num_t CAN_RX_PIN = GPIO_NUM_16;

// 2022+ Toyota GR86 / Subaru BRZ (ZN8/ZD8) vehicle buses run at 500 kbit/s.
// 总线波特率：500000 bit/s = 500 kbit/s，必须与车辆总线一致（见上方英文注释）；下面的 TWAI_TIMING_CONFIG_500KBITS() 与它对应。
static constexpr uint32_t CAN_BITRATE = 500000;

bool initCanBus() {
	// 通用配置结构体：装收发引脚、工作模式、接收队列长度等。xxx_DEFAULT 宏先填入官方默认值，下面几行再按本项目需要覆盖。
	// 注意：ESP-IDF 5.5 起 TWAI_GENERAL_CONFIG_DEFAULT 需要 3 个实参（TX 脚 / RX 脚 / 工作模式），
	// 旧版 2 参写法在 3.3.12 板包上编译不过。
	twai_general_config_t generalConfig =
		TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX_PIN, CAN_RX_PIN, TWAI_MODE_LISTEN_ONLY);
	// Listen-only: purely passive tap. The node never ACKs, transmits or
	// generates error frames, so it cannot corrupt the vehicle bus even if
	// the firmware crashes mid-frame.
	// （只听模式已在上面第三个实参里设置：从不 ACK、从不发帧、不发错误帧，固件崩了也污染不了车辆总线。）
	// 驱动接收队列长度：最多先缓存 64 帧。500 kbit/s 下总线帧很密，缓冲给大一点，任务来不及读时不容易丢帧。
	generalConfig.rx_queue_len = 64;

	twai_timing_config_t timingConfig = TWAI_TIMING_CONFIG_500KBITS();

	// Accept every frame: filtering is done by RaceChrono through the BLE
	// filter characteristic (0x0002), not by the CAN controller.
	// 全放行过滤器：CAN 控制器层面不做任何 ID 过滤；「要哪些 ID」由手机端经 BLE 过滤特征（0x0002，见 rc_ble.h）动态决定，改过滤规则不用重刷固件。
	twai_filter_config_t filterConfig = TWAI_FILTER_CONFIG_ACCEPT_ALL();

	// 安装 TWAI 驱动：把三份配置交给驱动，由它分配内部资源（含接收队列）。ESP_OK 是乐鑫 API 表示「成功」的返回值；
	// 不等于 ESP_OK 就记录错误日志并返回 false，让调用方知道初始化失败。
	if (twai_driver_install(&generalConfig, &timingConfig, &filterConfig) != ESP_OK) {
		ESP_LOGE(TAG, "TWAI driver install failed");
		return false;
	}

	// 启动控制器：从这一刻起硬件才真正开始监听总线并往接收队列里塞帧（此前只是「配置好了但还没上班」）。
	if (twai_start() != ESP_OK) {
		ESP_LOGE(TAG, "TWAI start failed");
		return false;
	}

	// 打印成功日志（I=Info 级别）：CAN 已就绪；两个 %d 分别被 CAN_TX_PIN / CAN_RX_PIN（即 15 和 16）替换。
	ESP_LOGI(TAG, "CAN ready (listen-only, 500 kbit/s, TX=%d RX=%d)", CAN_TX_PIN, CAN_RX_PIN);
	return true;
}
