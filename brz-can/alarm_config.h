/* alarm_config.h — 报警与报警屏链路的全部可调参数（唯一集中地）。
 *
 * 为什么集中：阈值要不要改、引脚要不要换、某个功能要不要临时关掉，
 * 都只动这一个文件，然后重新编译烧录主板即可；逻辑代码不碰。
 *
 * 修改纪律（对应方案书 §4.1）：
 *   - 阈值初值是 FA24 赛道经验值，上车实测后在这里调；
 *   - 回滞量（*_CLEAR_*）保持「比触发值低一截」，防止数值在阈值附近抖动时
 *     报警反复开关（专业说法叫迟滞/hysteresis）。
 */
#pragma once

// ---- 功能总开关（1=编译进固件，0=整个模块不存在）----
#ifndef ENABLE_ALARM
#define ENABLE_ALARM 1            // 报警判定 + 蜂鸣 + 事件帧
#endif
#ifndef ENABLE_DISPLAY_LINK
#define ENABLE_DISPLAY_LINK 1     // UART 遥测链路（报警屏的数字来源）
#endif
#ifndef ENABLE_ALARM_SOUND
#define ENABLE_ALARM_SOUND 1      // 主板 MAX98357 外放蜂鸣（赛道主声音通道）
#endif

// ---- UART 链路（主板侧引脚；屏板侧固定 RX=GPIO6 / TX=GPIO7，见屏板 README）----
// 主板空闲脚核对记录：GPIO15/16=CAN、1/2=GPS、8/9=机油(可选)、33-37=PSRAM、
// 43/44=USB 调试、0/3/45/46=strapping、19/20=USB——17/18 全部避开，安全。
#define TELEMETRY_LINK_UART_NUM 2      // 用 Serial2（UART2 外设，Serial0 留给 USB 调试）
#define TELEMETRY_LINK_TX_PIN  17      // 主板 TX17 → 屏板 RX6
#define TELEMETRY_LINK_RX_PIN  18      // 主板 RX18 ← 屏板 TX7（当前协议主板只发不收，预留）
#define TELEMETRY_LINK_BAUD    460800  // 遥测量级仅 KB/s，留足余量
#define TELEMETRY_LINK_PERIOD_MS 66    // 遥测周期 ≈15Hz（仪表流畅的最低实用值）
#define TELEMETRY_LINK_TASK_CORE 1     // 与 GPS 任务同核（核1）；BLE 任务不钉核不受影响

// ---- 报警屏心跳看门狗 ----
#define TELEMETRY_HEARTBEAT_PERIOD_MS 1000 // 主板 1Hz 心跳
#define SCREEN_LINK_TIMEOUT_MS 3000        // 屏板 3 秒收不到任何帧 → LINK LOST（方案书 §4.2）

// ---- 报警阈值（单位见名；初值=FA24 赛道经验值，实测后调）----
// 水温：FA24 正常巡航 88~98℃，赛道持续高负载会爬到 100 出头。
#define ALARM_WATER_TEMP_WARN_C   105
#define ALARM_WATER_TEMP_CRIT_C   115
#define ALARM_WATER_TEMP_CLEAR_C  102  // 解除回滞：降到此值以下才退出 WARN
#define ALARM_WATER_TEMP_CRIT_CLEAR_C 110 // CRIT 退到 WARN 的门槛（只能降级到 WARN，见 alarm_engine.h）

// 机油温度：brz-tune 的驾驶纪律红线是「>120℃ 必须收油」（油变稀 → 油压掉）。
// 屏上 Warn=120℃（黄屏，对应红线）/ Crit=130℃（红屏，极限区警报）；140℃ 以上属极端区，只出现在注释里。
#define ALARM_OIL_TEMP_WARN_C   120
#define ALARM_OIL_TEMP_CRIT_C   130
#define ALARM_OIL_TEMP_CLEAR_C  116
#define ALARM_OIL_TEMP_CRIT_CLEAR_C 124

// CAN 链路年龄（最新一帧 0x40 距现在多久）：正常 10ms 量级。
#define ALARM_CAN_AGE_WARN_MS 500
#define ALARM_CAN_AGE_CRIT_MS 2000
#define ALARM_CAN_AGE_CLEAR_MS 300   // 低于此值才算真正恢复

// GPS：上电热身期不报（冷启动最长 2 分钟），热身后仍无定位持续 10 秒才报 WARN。
#define ALARM_GPS_WARMUP_MS    120000
#define ALARM_GPS_NOFIX_AFTER_MS 10000

// ---- 主板蜂鸣（MAX98357 I2S 小功放 → 3W 喇叭）----
// 主板空闲脚避开记录同上：11/12/13 均空闲且远离 CAN/GPS 走线。
#define ALARM_SOUND_I2S_BCLK_PIN 11
#define ALARM_SOUND_I2S_LRC_PIN  12
#define ALARM_SOUND_I2S_DOUT_PIN 13
#define ALARM_SOUND_SAMPLE_HZ    16000  // I2S 采样率（蜂鸣音质无所谓，16k 够）
#define ALARM_WARN_FREQ_HZ       2000   // Warn 音调：2kHz 两短鸣
#define ALARM_CRIT_FREQ_HZ       2400   // Crit 音调：2.4kHz 急促连鸣
#define ALARM_WARN_BEEP_ON_MS    150    // Warn 单响时长
#define ALARM_WARN_BEEP_OFF_MS   150    // Warn 停顿（两短 = ON OFF ON）
#define ALARM_CRIT_BEEP_ON_MS    120    // Crit 连鸣节奏
#define ALARM_CRIT_BEEP_OFF_MS   80
#define ALARM_SOUND_TASK_CORE    1      // 蜂鸣任务放核 1（与报警判定同核，量都很轻）

// ---- 任务优先级（FreeRTOS 数字越大越优先；CAN 收帧是最高优先级业务）----
// 报警/遥测都是「慢逻辑」，故意排最低档，绝不与 CAN 收帧、BLE 发送抢 CPU。
#define PRIO_ALARM_TASK      1
#define PRIO_TELEMETRY_TASK  1
#define PRIO_ALARM_SOUND_TASK 1
