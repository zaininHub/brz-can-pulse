/* oil_sensor.cpp — 机油传感器实现：ADC 采样 → 接入自动识别 → 物理量换算 → 注入 CAN 帧缓存。
 *
 * 数据流位置：传感器两路模拟电压（压力 0.32-2.88V 分压 / 温度 NTC 分压）→ GPIO8/9 的
 * ADC → 【接入自动识别】（没接传感器时读数呈哨兵态，状态机据此判定，见 oil_sensor.h
 * 的 OilChannelPresence）→ 换算成 0.1psi / 0.1℃ 定标的整数 → 打包 4 字节小端 →
 * updateCanFrameCache() 写进 can_frame_cache（can_frame_cache.cpp）→ rc_ble_tasks.cpp
 * 的 CAN 推送任务原样发给手机 RaceChrono。两路都未接入时【完全不注入 0x7E0】，
 * RaceChrono 里干脆没有这个通道的数据——这就是"没接也不影响正常运行"。
 * 数值模型移植自上游 DinoLeung/can-pulse（GPL-3.0，见下方大段注释）。
 *
 * 本文件用到的概念（oil_sensor.h 文件头已有编译开关/ADC/GPIO 简介）：
 * - FreeRTOS 周期任务：两个常驻任务各自 while(true){ 干活; vTaskDelay(周期); }——
 *   vTaskDelay 让出 CPU 睡固定时长（醒来时刻会有轻微漂移）；要严格等间隔可用
 *   vTaskDelayUntil（本文件未用）。周期 25ms=40Hz 采样、50ms=20Hz 上报。
 * - pdMS_TO_TICKS：毫秒 → FreeRTOS 心跳节拍(tick) 的换算宏，vTaskDelay 只认 tick。
 * - xTaskCreatePinnedToCore：创建任务并"钉"在指定核（core）上。ESP32-S3 双核：
 *   核 0 常跑 WiFi/蓝牙协议栈，核 1 跑应用；钉核避免任务在核间迁移带来的时序抖动。
 * - 任务栈 3072：任务独享的 3KB 内存，供局部变量/函数调用使用，太小会栈溢出。
 * - volatile：采样任务写、上报任务读的共享变量必须加；禁止编译器把读取优化成
 *   寄存器缓存，保证每次都读到最新写入值。
 * - static（文件级）：函数/变量仅本编译单元（本 .cpp）可见。
 * - 小端字节序 little-endian：多字节整数"低字节在前"地放进字节流；手机端 RaceChrono
 *   用 bytesToIntLe/bytesToUIntLe 公式解码（配套公式见 README）。
 * - Steinhart-Hart 方程：NTC 热敏电阻"阻值→温度"的三系数经验公式，在
 *   readTemperatureC10() 处有详细解释。
 */
#include "oil_sensor.h"

#if ENABLE_OIL_SENSOR

// ============================================================================
// 外接机油压力 / 温度传感器 —— 数值模型移植自 DinoLeung/can-pulse (GPL-3.0)
//   上游文件：src/sensor_tasks.cpp、lib/sensor_math（PST-F1 子板标定参数）
//
// 与上游的两处差异（都有意为之）：
//  1. 上游把传感器帧经 MCP2515 发到物理 CAN2（writeCan2）；本板没有 CAN2，
//     改为 updateCanFrameCache() 注入本地帧缓存，走同一条 BLE 通道。
//  2. 上游按大端打包 16 位值；RaceChrono 自定义通道公式写小端
//     （bytesToIntLe/bytesToUIntLe）更顺手也更不易错，故这里改小端打包，
//     对应公式见 README《可选：外接机油压力 / 温度传感器》。
// ============================================================================

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>
#include <esp_log.h>
#include <driver/gpio.h>

#include "can_frame_cache.h"

// 日志标签：接入/断开各打一条日志，串口监视器按 "oil" 过滤即可看到。
static const char *TAG = "oil";

// ---- 接入自动识别状态机（规则见 oil_sensor.h 的 OilChannelPresence）----
// 两路通道各养一个状态机；采样任务独写、上报任务只读 connected 位（bool 原子）。
static OilChannelPresence g_pressurePresence;
static OilChannelPresence g_tempPresence;

// ---- 标定常量（与上游 lib/sensor_math 完全一致，对应 Bosch PST-F1 子板）----

// 压力通道：传感器输出 0.5V@0bar → 4.5V@10bar（线性），板上经 5.6k(上)/10k(下)
// 电阻分压后进 ADC。DIVIDER_RATIO = 10/(5.6+10)。
// ADC 满量程参考电压：ESP32-S3 的 ADC 以 3.3V 为满幅（需配合 11dB 衰减档，见 sampleOilSensorTask）。
constexpr float VREF = 3.3f;
// 12 位 ADC：一次采样输出 0-4095 的整数（2^12−1），线性对应 0-3.3V 输入电压。
constexpr float ADC_MAX = 4095.0f; // 12 位 ADC
constexpr float DIVIDER_RATIO = 10.0f / (5.6f + 10.0f);
constexpr float OFFSET_VOLTAGE = 0.5f;
constexpr float FULL_SCALE_VOLTAGE = 4.5f;
// 压力斜率：10 bar 量程 ÷ (4.5−0.5)V 的 4V 跨度 = 2.5 bar/V，即传感器输出每高 1V 多 2.5 bar。
constexpr float SENSITIVITY = 10.0f / (FULL_SCALE_VOLTAGE - OFFSET_VOLTAGE); // bar / V
constexpr float PSI_PER_BAR = 14.5038f;

// 温度通道：NTC 传感器下端接地，6.8k 电阻上拉至 3.3V。
// Steinhart-Hart 系数对应 PST-F1 的 NTC（44kΩ@-40℃ → 58Ω@150℃）。
constexpr float NTC_R_TOP = 6800.0f;
constexpr float SH_A = 0.0012885499f;
constexpr float SH_B = 2.6171841707e-04f;
constexpr float SH_C = 1.6110455605e-07f;

// ---- 采样 / 发送节奏（与上游一致：40Hz 采样，20Hz 上报）----
// pdMS_TO_TICKS(毫秒)：把毫秒换算成 FreeRTOS 心跳节拍(tick)，vTaskDelay 只吃 tick。
// 25ms 周期 = 每秒采样 40 次（40Hz）；50ms = 每秒上报 20 次（20Hz）。
constexpr TickType_t SAMPLE_PERIOD_TICKS = pdMS_TO_TICKS(25);
constexpr TickType_t TRANSMIT_PERIOD_TICKS = pdMS_TO_TICKS(50);

// ADC 读数无效时上报的哨兵值：INT16_MAX × 0.1 = 3276.7，
// 在 RaceChrono 里会显示为一个明显异常值（方便发现断线/未接传感器），
// 而不是一个看似合理的 0。
constexpr int16_t INVALID_SENTINEL = INT16_MAX;

// 采样任务与上报任务之间的共享值（0.1 单位定标；上游同名变量语义）
// volatile：跨任务共享、随时被采样任务改写，必须禁掉寄存器缓存式优化。
// 名字里的"10"后缀 = 0.1 定标：int16_t 存"实际值×10"（如 652 表示 65.2 psi），
// 整数传递避免在共享变量上引入浮点。
static volatile int16_t g_oilPressurePsi10 = INVALID_SENTINEL;
static volatile int16_t g_oilTempC10 = INVALID_SENTINEL;

// 前向声明：先声明"下面有这两个任务函数"，startOilSensorTasks() 才能引用（同 rc_ble_tasks.cpp）。
static void sampleOilSensorTask(void*);
static void transmitOilSensorTask(void*);

/* 创建采样与上报两个 FreeRTOS 任务，随后立即返回（任务后台常驻）。在 setup() 中调用。
 * 参数：无；返回值：无。
 * 与 rc_ble_tasks.cpp 的 xTaskCreate 相比多了最后一个参数"核号"（所以叫
 * xTaskCreatePinnedToCore）：末尾的 0 = 把任务钉在核 0 上运行，不允许调度器在双核间
 * 迁移——采样节奏更稳，核 1 留给 Arduino 主 loop() 等应用逻辑。栈 3072 字节、
 * 优先级 3（低于 CAN 收发(5)/GPS(6)，传感器数据不需要抢占总线任务）。
 */
void startOilSensorTasks() {
	// 优先级 3：低于 CAN 收发(5)/GPS(6)，传感器数据不需要抢占总线任务
	xTaskCreatePinnedToCore(sampleOilSensorTask, "Oil_Sample", 3072, NULL, 3, NULL, 0);
	xTaskCreatePinnedToCore(transmitOilSensorTask, "Oil_Tx", 3072, NULL, 3, NULL, 0);
}

/* 读一次机油压力，换算成"0.1 psi"定标的整数。
 * 参数：无（引脚号用 oil_sensor.h 的 OIL_PRESSURE_PIN = GPIO8）。
 * 返回值：压力×10（如 652 = 65.2 psi）；引脚悬空/对地短路/超量程时返回哨兵值 32767。
 * 换算链条（PST-F1 类线性压力传感器：0.5V=0bar → 4.5V=10bar，板上 5.6k/10k 分压）：
 *   ADC 读数 ×(3.3V/4095) 得引脚电压 → ÷分压比 DIVIDER_RATIO 还原传感器输出电压 →
 *   减 0.5V 零点偏置、乘斜率 SENSITIVITY(2.5 bar/V) 得 bar → ×14.5038 换 psi →
 *   ×10 四舍五入取整。
 */
static int16_t readPressurePsi10() {
	uint32_t adc = analogRead(OIL_PRESSURE_PIN);
	if (adc == 0 || adc >= ADC_MAX) {
		// 悬空 / 对地短路 / 超量程 —— 上报哨兵值而不是换算出假的 0 bar
		return INVALID_SENTINEL;
	}
	const float vAdc = (float)adc * (VREF / ADC_MAX);
	const float vSensor = vAdc / DIVIDER_RATIO; // 还原分压前的传感器输出
	const float bar = (vSensor - OFFSET_VOLTAGE) * SENSITIVITY;
	const float psi = bar * PSI_PER_BAR;
	return (int16_t)roundf(psi * 10.0f);
}

/* 读一次油温，换算成"0.1 ℃"定标的整数。
 * 参数：无；返回值：温度×10（如 235 = 23.5℃；异常时返回哨兵值 32767）。
 * 原理：温度来自 NTC 热敏电阻（温度越高、阻值越低），它与 6.8k 上拉电阻组成分压器。
 * 先由分压公式反推 NTC 当前阻值 rNtc = 6800 × vAdc/(3.3−vAdc)，再用 Steinhart-Hart
 * 经验公式把阻值映射为开尔文温度 1/T = A + B·ln(rNtc) + C·(ln rNtc)^3（A/B/C 即上方
 * SH_A/SH_B/SH_C，为该 NTC 的出厂标定系数），最后 −273.15 转成摄氏度。
 */
static int16_t readTemperatureC10() {
	uint32_t adc = analogRead(OIL_TEMPERATURE_PIN);
	if (adc == 0 || adc >= ADC_MAX) {
		return INVALID_SENTINEL;
	}
	const float vAdc = (float)adc * (VREF / ADC_MAX);
	// NTC 在下端、6.8k 上拉在顶端：rNtc = R_TOP * vAdc / (VREF - vAdc)
	const float rNtc = NTC_R_TOP * (vAdc / (VREF - vAdc));
	const float lnR = logf(rNtc);
	const float invT = SH_A + SH_B * lnR + SH_C * lnR * lnR * lnR;
	const float tempC = (1.0f / invT) - 273.15f;
	return (int16_t)roundf(tempC * 10.0f);
}

/* 采样任务（40Hz，钉在核 0）：把两路传感器各读一次，喂给接入识别状态机，
 * 写进 volatile 共享变量供上报任务取用；接入/断开翻转时各打一条日志。
 * 参数：pvParameters —— xTaskCreatePinnedToCore 传入的通用参数，本任务不用，(void) 消警告。
 * 返回值：无（while(true) 常驻）。
 */
static void sampleOilSensorTask(void* pvParameters) {
	(void)pvParameters;
	// ADC 初始化（只需做一次）：分辨率设 12 位 → analogRead 返回 0-4095，与 ADC_MAX 一致。
	analogReadResolution(12);
	// 输入衰减设为 11dB：ESP32 的 ADC 默认量程只有约 1.1V，加 11dB 衰减后才能量到
	// 0-3.3V 满幅（两个引脚都要设，否则电压被"削顶"、读数不准）。
	analogSetPinAttenuation(OIL_PRESSURE_PIN, ADC_11db);
	analogSetPinAttenuation(OIL_TEMPERATURE_PIN, ADC_11db);
	// 两脚内部下拉：传感器整套未装（连外围电阻网络都没焊）时引脚悬空，悬空 ADC
	// 读数飘在中间 → 状态机会误判"已接入"、往 RaceChrono 送随机垃圾通道；下拉把
	// 悬空稳到 0V → adc=0 → 哨兵 → 正确判"未接入"。装了传感器后信号源阻抗
	// （压力传感器缓冲输出 ≪ 45k；NTC 拓扑里 6.8k 上拉压制 45k 下拉，电压偏移
	// 约 4%，台架标定时一并核对）远大于下拉影响，读数基本不受影响。
	// 【注意顺序】必须放在 analogSetPinAttenuation 之后：它内部会重配引脚模式、
	// 清掉 pinMode() 设的上下拉（实测验证过）。这里用 IDF 原生 gpio API 直接写
	// 使能寄存器，不再被 Arduino 层的引脚重配覆盖。
	// 【已知限制（裸板实测 2026-12-03）】S3 的 ADC 引脚在模拟功能下内部下拉极弱，
	// 只能把悬空引脚压到约 0.4V（adc≈500）而不是 0——恰与压力传感器 0 bar 信号
	// 下限（0.32V）重叠，所以裸板（传感器整套未焊）仍会误判"已接入"。悬空态与
	// 真实 0 压力信号物理上不可区分，彻底解决需要硬件到货后加"读数稳定度"判据
	// 再标定；下拉的收益是裸板读数稳定在低幅区，不会随机飘出 2.5V+ 假高压。
	gpio_pulldown_en((gpio_num_t)OIL_PRESSURE_PIN);
	gpio_pulldown_en((gpio_num_t)OIL_TEMPERATURE_PIN);

	while (true) {
		// 40Hz 采样循环：把两路传感器各读一次，喂给接入识别状态机，写进
		// volatile 共享变量供上报任务取用；接入/断开翻转时各打一条日志。
		const int16_t psi10 = readPressurePsi10();
		const int16_t tempC10 = readTemperatureC10();
		// 喂状态机：读数不是哨兵值就算"有效"。feed() 返回 true=状态刚翻转，
		// 各打一条日志（上线/下线终身各一次的量级，不刷屏）。
		if (g_pressurePresence.feed(psi10 != INVALID_SENTINEL)) {
			ESP_LOGI(TAG, "压力通道%s", g_pressurePresence.connected ? "已接入" : "已断开");
		}
		if (g_tempPresence.feed(tempC10 != INVALID_SENTINEL)) {
			ESP_LOGI(TAG, "温度通道%s", g_tempPresence.connected ? "已接入" : "已断开");
		}
		g_oilPressurePsi10 = psi10;
		g_oilTempC10 = tempC10;
		vTaskDelay(SAMPLE_PERIOD_TICKS);
	}
}

/* 上报任务（20Hz，钉在核 0）：每 50ms 把共享变量里的最新压力/温度打包成 4 字节，
 * 以 CAN 帧 0x7E0（标准帧，DLC=4）注入 can_frame_cache；此后它与真实车辆 CAN 帧走
 * 同一条 BLE 通道（由 rc_ble_tasks.cpp 的 CAN 推送任务发出），手机按帧 ID 区分。
 * 【两路都未接入时直接跳过注入】——不给 RaceChrono 送哨兵值假数据，通道在手机上
 * 就是"没有数据"，而不是一条 3276.7 的异常线。
 * 参数：pvParameters 不用；返回值：无（while(true) 常驻）。
 * 4 字节布局（小端=低字节在前，配套 README 里的 RaceChrono 小端解码公式）：
 *   data[0..1] = 压力×10（int16），data[2..3] = 温度×10（int16）。
 */
static void transmitOilSensorTask(void* pvParameters) {
	(void)pvParameters;
	// 4 字节 CAN 数据缓冲（{0} 清零），每轮重填。
	uint8_t data[4] = {0};

	while (true) {
		// 接入门禁：两路都未接入 → 这一拍什么都不发（采样任务还在跑，随时监测
		// 传感器是否被接上，接上后约 125ms 内本任务自动开始注入）。
		if (!g_pressurePresence.connected && !g_tempPresence.connected) {
			vTaskDelay(TRANSMIT_PERIOD_TICKS);
			continue; // continue=直接跳回 while 开头进入下一轮
		}
		// 小端打包（注意：上游是大端；此处与 README 里的 RaceChrono 公式配套）
		// 先把两个 volatile 值拷进局部变量再拆字节：每个值只读一次内存，且保证拆出的
		// 两个字节来自同一时刻的同一份数据。未接入的那一路保持哨兵值 32767
		// （×0.1=3276.7，RaceChrono 图上一眼可辨），只送真实的那一路。
		const int16_t psi10 = g_oilPressurePsi10;
		const int16_t tempC10 = g_oilTempC10;
		// 拆字节（& 0xFF 取低 8 位；>> 8 右移 8 位后再取高 8 位）：低字节在前 = 小端。
		data[0] = (uint8_t)(psi10 & 0xFF);
		data[1] = (uint8_t)((uint16_t)psi10 >> 8);
		data[2] = (uint8_t)(tempC10 & 0xFF);
		data[3] = (uint8_t)((uint16_t)tempC10 >> 8);

		// 注入帧缓存：isExtended=false=标准帧（11 位 ID）、dlc=4=带 4 字节数据；
		// 返回值（是否成功写入）此处忽略——缓存满时丢一次也无妨，下一轮会再次更新。
		updateCanFrameCache(OIL_SENSOR_CAN_ID, /*isExtended=*/false, /*dlc=*/4, data);
		vTaskDelay(TRANSMIT_PERIOD_TICKS);
	}
}

/* ---- 接入状态查询（声明见 oil_sensor.h）----
 * 采样任务写 connected、这里读：单字节 bool 读取在 ESP32 上是原子的，
 * 不需要再加锁；读到的是"某一瞬间的状态"，对状态查询场景足够。
 */
bool oilPressureSensorConnected() { return g_pressurePresence.connected; }
bool oilTemperatureSensorConnected() { return g_tempPresence.connected; }

#endif // ENABLE_OIL_SENSOR
