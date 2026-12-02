/* alarm.h — 报警系统主板侧「任务壳」：把 CAN/GPS 缓存的数据喂给 AlarmEngine，
 * 并把跳变事件分发到两个出口（蜂鸣器 + 报警屏 UART 链路）。
 *
 * 数据流角色：
 *   can_frame_cache / g_gpsCacheStore ──(5Hz)──> AlarmEngine 判定
 *       ├─ 状态跳变 → telemetry_link 发 FRAME_ALARM_EVENT 给报警屏
 *       └─ 状态跳变 → alarm_sound 按级别鸣叫（Warn 两短 / Crit 连鸣）
 *
 * 依赖关系：本文件是「胶水层」，真正逻辑在 alarm_engine.h（纯逻辑，有单元测试）；
 * 硬件发声在 alarm_sound.h。整机数据流见 brz-can.ino 顶部注释。
 */
#pragma once
#include <stdint.h>

// 初始化报警模块并启动后台判定任务（brz-can.ino 的 setup() 调一次）。
// 参数 xCoreID：任务钉在哪颗核（传入 alarm_config.h 的 PRIO 对应核号即可）。
void startAlarmTasks(int xCoreID);
