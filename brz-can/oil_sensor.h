/* oil_sensor.h — 可选外接机油压力/温度传感器的对外接口：编译开关、引脚/CAN 参数、启动函数声明。
 *
 * 数据流角色：BRZ 原厂 CAN 总线上没有连续机油压力信号（背景见下方大段注释），本模块
 * 另辟一路：ADC 采样外接传感器的两路模拟电压 → 换算成压力(psi)/温度(℃) → 打包成
 * CAN 帧 0x7E0 写进 can_frame_cache（can_frame_cache.cpp）→ 由 rc_ble_tasks.cpp 的
 * CAN 推送任务与其他真实 CAN 数据一起经 BLE 发给手机 RaceChrono。实现全在 oil_sensor.cpp。
 *
 * 本文件用到的概念：
 * - 编译开关/条件编译：#define ENABLE_OIL_SENSOR 0/1 配合 #if ENABLE_OIL_SENSOR ...
 *   #endif，让整块代码在关闭时完全不参与编译（不占 Flash/RAM，也不需要传感器硬件）。
 *   外层的 #ifndef/#define/#endif 三连是标准写法：允许编译命令用 -DENABLE_OIL_SENSOR=1
 *   覆盖这里的默认值 0。
 * - #pragma once：头文件防重复包含（同 rc_ble_tasks.h）。
 * - GPIO：General Purpose Input/Output，芯片的通用引脚；这里把两个排针引脚配成
 *   模拟输入，接传感器的信号线。
 * - ADC（模数转换 Analog-to-Digital Converter）：把引脚上的连续电压读成离散整数；
 *   ESP32-S3 是 12 位 ADC：0-4095 线性对应 0-3.3V。
 * - CAN 帧 0x7E0：本模块伪造的 CAN 报文"通道号"（标准帧 11 位 ID），RaceChrono 靠
 *   它区分机油数据与车辆原生数据。
 */
#pragma once
#include <stdint.h>

// ============================================================================
// 可选：外接机油压力 / 温度传感器模块（Bosch PST-F1 类压温一体传感器）
// ============================================================================
// 背景：2022+ BRZ/GR86（FA24）原厂只有机油压力 *开关*（25240KA041，接近零压
// 才亮警告灯），CAN 总线上没有连续的机油压力值。想要真实压力曲线，需要外接
// 传感器。本模块就是为此准备的可选通道：
//   - 压力信号（0.5–4.5V，经板外分压后 0.32–2.88V）→ 一个排针 ADC 引脚
//   - 温度信号（NTC + 6.8k 上拉分压）        → 另一个排针 ADC 引脚
//   - 采样结果打包成 CAN 帧 0x7E0（标准帧，4 字节）注入本地帧缓存，
//     随其余车辆 CAN 数据一起通过 BLE 发给 RaceChrono。
//
// 上游来源：DinoLeung/can-pulse（GPL-3.0）src/sensor_tasks.cpp + lib/sensor_math，
// 数值模型（分压比、量程、Steinhart-Hart 系数）原样移植，勿随意改数。
//
// 开启方法（接线图、分压参数、RaceChrono 通道配置）见仓库 README：
//   《可选：外接机油压力 / 温度传感器》
// ============================================================================

// 编译开关：1 = 启用外接机油传感器；0（默认）= 完全不参与编译，零开销
#ifndef ENABLE_OIL_SENSOR
#define ENABLE_OIL_SENSOR 0
#endif

// 传感器信号接入的 GPIO。本板（微雪 ESP32-S3-RS485-CAN，16MB OPI PSRAM）
// 的 GPIO33-37 被 OPI PSRAM 占用，禁止使用；ADC1 引脚为 GPIO1-10。
// GPIO1/2 被 GPS 占用，故默认选 8/9。接线前请对照板子原理图确认排针丝印。
#define OIL_PRESSURE_PIN 8    // 压力信号输入（经 5.6k/10k 分压后约 0.32-2.88V）
#define OIL_TEMPERATURE_PIN 9 // 温度信号输入（NTC 下端，6.8k 上拉至 3.3V）

// CAN 帧参数（与上游一致：标准帧 0x7E0，DLC=4）
// DLC = Data Length Code，CAN 帧"本帧携带几字节数据"的字段；4 字节 = 压力 2 字节 + 温度 2 字节。
#define OIL_SENSOR_CAN_ID 0x7E0

// 下面这块（启动函数的声明）只在开关为 1 时参与编译：开关为 0 时连声明都没有，
// 谁误调用 startOilSensorTasks() 会直接编译报错——好过静默不工作。
#if ENABLE_OIL_SENSOR

// 启动采样任务（内部创建 2 个 FreeRTOS 任务：40Hz 采样 + 20Hz 注入）。
// 在 setup() 中调用一次。
// 参数：无；返回值：无。创建完任务立即返回，任务在后台常驻运行；实现见 oil_sensor.cpp。
void startOilSensorTasks();

#endif // ENABLE_OIL_SENSOR
