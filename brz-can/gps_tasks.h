/*
 * gps_tasks.h — GPS 后台任务的启动接口与优先级常量
 *
 * 数据流角色：主流程(brz-can.ino 的 setup)调用 startGpsTasks() 后，gps_tasks.cpp
 * 会创建一个专职 FreeRTOS 任务：从串口读 GPS 数据→TinyGPSPlus 解析→写入
 * gps_cache.cpp 的缓存；缓存再由 rc_ble_tasks.cpp 经 BLE 发给手机。串口与
 * 解析器本体由 gps.h/gps.cpp 提供。
 *
 * 本文件用到的概念：
 * - FreeRTOS 任务：类似“线程”的最小调度单位，各带独立栈，由调度器轮流执行；
 *   ESP32-S3 有两个核，任务可固定(pin)到某一核上；优先级数字越大越优先。
 * - UBaseType_t / BaseType_t：FreeRTOS 自定义的整数类型(用于优先级、核编号、
 *   返回值)，不直接用 int 是为了让代码在不同位宽平台上宽度一致。
 */
#pragma once
#include <freertos/FreeRTOS.h>

// GPS 读取任务的优先级：FreeRTOS 中数字越大越优先(0 最低，属于空闲任务)。
// 6 属中高——读串口要跟上 10Hz(每秒 10 条语句)的数据流，不能被慢任务饿死。
constexpr UBaseType_t PRIO_GPS_READ = 6;

/**
 * @brief 启动 GPS 后台读取任务(实现见 gps_tasks.cpp)。
 * @param xCoreID 任务固定运行的 CPU 核编号(ESP32-S3 为 0 或 1)。
 */
void startGpsTasks(BaseType_t xCoreID);
