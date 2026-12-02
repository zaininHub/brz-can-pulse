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
#define OIL_SENSOR_CAN_ID 0x7E0

#if ENABLE_OIL_SENSOR

// 启动采样任务（内部创建 2 个 FreeRTOS 任务：40Hz 采样 + 20Hz 注入）。
// 在 setup() 中调用一次。
void startOilSensorTasks();

#endif // ENABLE_OIL_SENSOR
