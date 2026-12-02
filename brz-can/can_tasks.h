/* can_tasks.h — CAN 收帧任务层的对外接口。
 *
 * 数据流角色：链路「车辆 CAN 总线 → can_bus → can_tasks → can_frame_cache → rc_ble_tasks → BLE → 手机」的第二环。
 * 本文件对外只暴露两样东西：收帧任务的优先级常量 PRIO_CAN_READ 和启动函数 startCanTasks()。
 * 启动顺序：brz-can.ino（Arduino 工程入口，相当于 main）在 setup() 里调用 startCanTasks() →
 * 它先初始化 can_frame_cache，再创建 can_tasks.cpp 里实现的收帧任务；任务死循环 twai_receive() 收帧并写入最新帧缓存。
 *
 * 本文件用到的单片机概念：
 * - FreeRTOS：ESP32-S3 出厂自带的实时操作系统，能并发跑多个「任务」（极轻量的线程）；
 *   本项目靠它同时处理 CAN 收帧、GPS 解析、BLE 通信。
 * - 任务（task）：一个带独立栈空间、永不返回的死循环函数，交给调度器并发调度；xTaskCreatePinnedToCore() 负责创建。
 * - 任务优先级（UBaseType_t 类型）：数字越大越优先占用 CPU。CAN 收帧是整条数据链的入口、丢帧不可逆，
 *   所以定为 5（高于 BLE 打包等后台任务）——宁可手机等一等，不能丢车上来的帧。
 * - BaseType_t / UBaseType_t：FreeRTOS 自带的整数类型，宽度随平台而变，不要想当然当成 int。
 */
#pragma once
#include <freertos/FreeRTOS.h>

// CAN 收帧任务的优先级：FreeRTOS 里数值越大越优先。收帧是数据链入口、丢帧不可逆，所以给较高优先级 5。
constexpr UBaseType_t PRIO_CAN_READ = 5;

// 创建并启动 CAN 收帧任务（实现见 can_tasks.cpp：先 initCanFrameCache() 备好缓存，再创建永久运行的收帧任务）。
// 参数 xCoreID：把任务「钉」在哪个 CPU 核上运行。ESP32-S3 有两个核（0 和 1）；钉住固定核可避免任务在核间漂移，时序更稳定。
// 返回值：无（void）。
void startCanTasks(BaseType_t xCoreID);