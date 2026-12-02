/* alarm_sound.h — 主板蜂鸣：MAX98357 I2S 小功放输出正弦「哔」声（赛道主声音通道）。
 *
 * 为什么声音放主板：报警的决策与发声同体——就算报警屏那条 UART 线被压断、
 * 屏板死机，水温爆表时蜂鸣器照样响（方案书 §11 的核心设计原则）。
 *
 * 接线（见 alarm_config.h）：ESP32-S3 I2S → MAX98357A → 3W 喇叭（驾驶位出风口）。
 * MAX98357 是纯数字功放：I2S 三根线（BCLK/LRC/DIN）直入，板上自带 D 类放大，
 * 不需要主板再接任何模拟器件。
 */
#pragma once
#include <stdint.h>
#include "telemetry_proto.h"

// 初始化 I2S 外设并创建蜂鸣任务（alarm.cpp 初始化时调用一次）。
void startAlarmSoundTask(int xCoreID);

// 请求播放一段与级别对应的报警音（非阻塞：任务里异步放完即止）。
// 参数 level：telemetry_proto::LEVEL_WARN（两短鸣）/ LEVEL_CRIT（急促连鸣）。
// 普通报警跳变播 2 轮即停；CRIT 长鸣 3 秒后自动停。
void alarmSoundTrigger(uint8_t level);
