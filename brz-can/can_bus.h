/* can_bus.h — CAN 总线初始化接口（只声明 initCanBus()，实现在 can_bus.cpp）。
 *
 * 数据流角色：整条链路「车辆 CAN 总线 → can_bus → can_tasks → can_frame_cache → rc_ble_tasks → BLE → 手机」的第一环。
 * initCanBus() 负责把 ESP32-S3 芯片内置的 CAN 控制器配置好并启动，
 * 之后 can_tasks.cpp 里的收帧任务才能通过 twai_receive() 从总线上取帧。
 *
 * 本文件用到的单片机概念（更完整的解释见 can_bus.cpp）:
 * - TWAI：乐鑫给芯片内置 CAN 控制器起的名字（Two-Wire Automotive Interface，两线车载接口），
 *   协议上兼容 CAN 2.0；在乐鑫芯片上用 CAN 就得用它提供的 twai_* 系列 API。
 * - CAN 总线：汽车上各电脑（ECU）共享的一对差分线（CAN_H/CAN_L），所有节点往同一根线广播报文，
 *   靠报文 ID 区分每帧数据的含义（转速、车速……各有专属 ID）。
 * - LISTEN_ONLY（只听模式）：硬件保证本节点绝不主动发任何电平——不回应答、不发报文、不发错误帧，
 *   就算固件崩溃也不会干扰原车总线。这是外接设备敢挂上车总线的安全前提。
 * - #pragma once：编译预处理指令，保证本头文件在同一编译单元里只被包含一次，避免「重复定义」编译错误。
 */
#pragma once
#include <driver/twai.h>

// Waveshare ESP32-S3-RS485-CAN board.
// On-board isolated CAN transceiver wired to the ESP32-S3 TWAI controller:
//   TWAI TX -> GPIO15, TWAI RX -> GPIO16.
// Initialized in LISTEN_ONLY mode: the device only receives frames and can
// never disturb the vehicle bus (no ACKs, no transmissions, no error frames).
// 中文说明：初始化 CAN 总线（板载隔离收发器 + 芯片内置 TWAI 控制器），配置细节（引脚、波特率、只听模式）见 can_bus.cpp。
// 参数：无。返回值：true = 初始化成功，收帧任务可以开始取帧；false = 失败（驱动安装或启动出错），调用方应停止后续流程。
// 整个固件只在启动阶段调用一次。
bool initCanBus();
