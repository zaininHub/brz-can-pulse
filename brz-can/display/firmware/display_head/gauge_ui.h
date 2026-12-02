/* gauge_ui.h — 报警屏 LVGL 仪表界面。
 *
 * 线程约定：全部 LVGL 调用只发生在 loop()（loopTask）里；
 * gaugeUiRefresh() 从 link_rx 取快照、做变更检测，数据没变就零重绘。
 */
#pragma once

// 构建全部控件。必须在 Lvgl_Init() 之后、loop() 之前调用一次。
void gaugeUiInit();

// 每轮 loop() 调用：取最新快照，有变化才重绘（空闲时约等于零开销）。
void gaugeUiRefresh();
