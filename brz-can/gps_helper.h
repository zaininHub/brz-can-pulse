/*
 * gps_helper.h — 数值编码助手的声明：把物理量压进 RaceChrono 协议的定宽整数
 *
 * 数据流角色：gps_cache.cpp 缓存的是浮点物理量(米、km/h、度…)；而 RaceChrono
 * 的 BLE 协议只给每个量 16 位(2 字节)或 8 位(1 字节)整数空间。本文件声明、
 * gps_helper.cpp 实现这批 encodeRcXxx() 编码函数，由 rc_ble_tasks.cpp 打包
 * BLE 数据时调用。原始数据来自 gps_tasks.cpp 解析的 NMEA 卫星语句。
 *
 * 本文件用到的概念：
 * - 位压缩编码：常用“最高位当格式开关、低位装数值”的技巧，牺牲精度换量程；
 *   全 1 值(0xFFFF/0xFF)约定表示“无效”。具体规则见 gps_helper.cpp 各函数注释。
 * - uint16_t / uint8_t：恰好 16/8 位宽的无符号整数(0~65535 / 0~255)。BLE 协议
 *   字节流必须严格定宽，所以不用 int 这种“宽度随平台变”的类型。
 * - double / float：双精度/单精度浮点数；0x8000 这类是以 0x 开头的十六进制
 *   字面量(0x8000=二进制 1000…0，即“最高位为 1”)。
 */
#pragma once

#include <cstdlib>
#include <TinyGPSPlus.h>

/**
 * @brief 海拔(单位：米) → RaceChrono 16 位编码；0xFFFF 表示无效。规则见 gps_helper.cpp。
 */
uint16_t encodeRcGpsAltitude(double meters);
/**
 * @brief 速度(单位：km/h) → RaceChrono 16 位编码；0xFFFF 表示无效。规则见 gps_helper.cpp。
 */
uint16_t encodeRcGpsSpeed(double kmh);
/**
 * @brief 航向(单位：度，0~360，正北为 0) → RaceChrono 16 位编码；0xFFFF 表示无效。
 */
uint16_t encodeRcGpsBearing(double degrees);
/**
 * @brief DOP 精度因子(无量纲，越小越准) → RaceChrono 8 位编码；0xFF 表示无效。
 */
uint8_t encodeRcGpsDop(float dop);
/**
 * @brief TinyGPS 定位质量枚举 → RaceChrono 2 位定位质量码(0~3)。详见 gps_helper.cpp。
 */
uint8_t encodeRcFixQuality(TinyGPSLocation::Quality q);
