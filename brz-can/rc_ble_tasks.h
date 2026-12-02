/* rc_ble_tasks.h — RaceChrono 蓝牙发送任务的启动入口与 3 个任务优先级常量（仅声明，无实现）。
 *
 * 数据流角色：CAN/GPS 数据此刻已分别躺在 can_frame_cache（can_frame_cache.cpp 维护）
 * 与 gps_cache（gps_cache.cpp 维护）两块共享缓存里；本模块（实现见 rc_ble_tasks.cpp）
 * 负责"定时取缓存 → 打包成 RaceChrono DIY BLE 协议报文 → 经 BLE notify 推给手机"。
 * 打包/解析的字节细节在 rc_ble_helper.cpp，BLE 服务器与特征的搭建在 rc_ble.cpp。
 * 对外只有两样东西：启动函数 startRaceChronoTasks() 和 3 个任务优先级常量。
 *
 * 本文件用到的概念：
 * - FreeRTOS 任务：固件里的并发执行单元（类似轻量级线程），由 xTaskCreate 创建，
 *   FreeRTOS 调度器决定哪个任务何时在哪个核上运行（ESP32-S3 有两个核）。
 * - 任务优先级 UBaseType_t：FreeRTOS 的优先级类型（无符号整数），数字越大越优先
 *   抢到 CPU；下面 3 个常量就是给 3 个任务排"谁更重要"。
 * - constexpr：编译期常量，可理解为带类型检查的 #define，不占运行时内存。
 * - #pragma once：防止头文件被重复包含（等价于传统 include guard 写法）。
 */
#pragma once
#include <freertos/FreeRTOS.h>

// 3 个任务的优先级（数字越大越优先被调度，高优先级可抢占低优先级任务的 CPU）：
// GPS 推送(4) > CAN 推送(3) > CAN 过滤请求处理(2)。理由：GPS 的时刻信息直接影响
// RaceChrono 计时精度，给最高；过滤请求任务几乎全程阻塞等队列、不占 CPU，给最低也不误事。
constexpr UBaseType_t PRIO_BLE_GPS_NOTIFY = 4;
constexpr UBaseType_t PRIO_BLE_CAN_NOTIFY = 3;
constexpr UBaseType_t PRIO_BLE_CAN_FILTER = 2;

/* 启动 RaceChrono 相关的全部 3 个 FreeRTOS 任务：CAN 过滤请求处理、CAN 数据推送、
 * GPS 数据推送（各自职责见 rc_ble_tasks.cpp 文件头）。
 * 参数：无；返回值：无。函数创建完任务立即返回，任务随后在后台常驻运行；
 * 在 brz-can.ino 的 setup() 里调用一次即可。
 */
void startRaceChronoTasks();