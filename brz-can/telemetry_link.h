/* telemetry_link.h — 主板 → 报警屏的 UART 单向链路（遥测/报警/心跳三合一发送口）。
 *
 * 数据流角色：can_frame_cache 的最新值 ──(15Hz)──> 打成 FRAME_TELEMETRY 帧
 * 写入 UART2(TX=GPIO17)；报警跳变时 alarm.cpp 调 telemetryLinkSendAlarmEvent()
 * 插发 FRAME_ALARM_EVENT；另有 1Hz FRAME_HEARTBEAT 给屏板当「主板还活着」的心跳。
 *
 * 硬件：3.3V TTL 直连屏板（双方同为 3.3V 逻辑，无需电平转换）；
 * 同一根 4 芯线里的 5V/GND 负责给屏板供电（方案书 §2.2/§5）。
 * 屏板侧引脚：RX=GPIO6 / TX=GPIO7（TX 线当前不接，协议预留）。
 */
#pragma once
#include <stdint.h>
#include "telemetry_proto.h"

// 初始化 UART2 并启动遥测发送任务（brz-can.ino 的 setup() 调一次）。
void startTelemetryLinkTasks(int xCoreID);

// 发送一帧报警事件（alarm.cpp 在状态跳变时调用；非阻塞，帧长固定 11 字节）。
void telemetryLinkSendAlarmEvent(const telemetry_proto::AlarmEventPayload& event);
