/* gauge_ui.cpp — 412×412 圆屏仪表布局（LVGL v8）。
 *
 * 布局（自上而下）：
 *   [LINK OK / LINK LOST]   顶部小字：链路状态
 *   [转速弧 0-8000]         大弧占屏中上；红线区(≥7000)弧色变红
 *   [挡位大字 + rpm 数字]   弧心
 *   [水温 | 油温]           中下两侧
 *   [车速大字 km/h]         底部上方
 *   [报警横幅]              最底部：WARN 橙条 / CRIT 红条 / LINK LOST 红条
 *
 * 数据语义（与 telemetry_proto.h 哨兵约定一致）：
 *   温度 0x7FFF / 车速 0xFFFF / 挡位 0xFF = 该通道没数据 → 显示 "--"。
 *   链路断开：全部数值冻结为 "--"、转速弧归零、横幅显示 LINK LOST——
 *   对车手来说「数据没了」必须比「数据没变」更显眼。
 */
#include <lvgl.h>
#include "gauge_ui.h"
#include "link_rx.h"

using namespace telemetry_proto;

// ---- 字号软回退：lv_conf.h 里没开的大字号自动退回 14 号（能编，字小）----
// 想要大字：libraries/lvgl/src/lv_conf.h 把 MONTSERRAT_20/24/36/48 的 0 改 1。
#if LV_FONT_MONTSERRAT_48
#define FONT_XL &lv_font_montserrat_48
#else
#define FONT_XL &lv_font_montserrat_14
#endif
#if LV_FONT_MONTSERRAT_36
#define FONT_L &lv_font_montserrat_36
#else
#define FONT_L &lv_font_montserrat_14
#endif
#if LV_FONT_MONTSERRAT_24
#define FONT_M &lv_font_montserrat_24
#else
#define FONT_M &lv_font_montserrat_14
#endif
#if LV_FONT_MONTSERRAT_20
#define FONT_S &lv_font_montserrat_20
#else
#define FONT_S &lv_font_montserrat_14
#endif
#define FONT_XS &lv_font_montserrat_14

// ---- 配色（LVGL 格式 0xRRGGBB）----
static const lv_color_t COL_BG      = lv_color_hex(0x000000);
static const lv_color_t COL_TEXT    = lv_color_hex(0xE0E0E0);
static const lv_color_t COL_DIM     = lv_color_hex(0x606060);
static const lv_color_t COL_ACCENT  = lv_color_hex(0x00C8C8); // 转速弧常态：青
static const lv_color_t COL_REDLINE = lv_color_hex(0xE00000); // 转速弧红线：红
static const lv_color_t COL_WARN    = lv_color_hex(0xC07000); // WARN 横幅：橙
static const lv_color_t COL_CRIT    = lv_color_hex(0xC00000); // CRIT/断链横幅：红
static const lv_color_t COL_OK      = lv_color_hex(0x00B000); // LINK OK：绿
static const lv_color_t COL_ARC_BG  = lv_color_hex(0x202028);

// 转速弧红线：7000rpm ≈ 断油 8100 的 86%（ZD8 走街设定，改这里即可）
static const uint16_t REDLINE_RPM = 7000;
static const uint16_t ARC_RPM_MAX = 8000; // 弧量程（显示封顶，数据本身可到 16383）

// ---- 控件句柄 ----
static lv_obj_t* s_arcRpm   = nullptr;
static lv_obj_t* s_lblGear  = nullptr;
static lv_obj_t* s_lblRpm   = nullptr;
static lv_obj_t* s_lblSpeed = nullptr;
static lv_obj_t* s_lblWater = nullptr;
static lv_obj_t* s_lblOil   = nullptr;
static lv_obj_t* s_lblLink  = nullptr;
static lv_obj_t* s_banner   = nullptr;
static lv_obj_t* s_lblBanner = nullptr;

// ---- 变更检测缓存：seq 变了才逐项比对，逐项变了才动控件 ----
static uint32_t s_seq = 0;
static uint16_t s_cRpm = 0xFFFF;
static uint16_t s_cSpeed = 0xFFFF;
static int16_t  s_cWater = 0x7FFF;
static int16_t  s_cOil   = 0x7FFF;
static uint8_t  s_cGear  = 0xFF;
static bool     s_cLinkUp = true;    // 初始值故意与快照默认 false 不同 → 首帧必刷
static bool     s_cBannerOn = true;  // 同上
static uint8_t  s_cBannerKey = 0xFF; // (level, id) 组合键，变了才改横幅文字/颜色

// ---- 小工具：建一个文本控件 ----
static lv_obj_t* makeLabel(lv_obj_t* parent, const lv_font_t* font,
                           lv_color_t color, lv_align_t align,
                           lv_coord_t x, lv_coord_t y, const char* text) {
	lv_obj_t* l = lv_label_create(parent);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, color, 0);
	lv_label_set_text(l, text);
	lv_obj_align(l, align, x, y);
	return l;
}

// ---- 横幅：level=0 隐藏；否则按级别上色并显示文本 ----
static void setBanner(bool on, uint8_t level, const char* text) {
	if (!on) {
		if (s_cBannerOn) {
			lv_obj_add_flag(s_banner, LV_OBJ_FLAG_HIDDEN);
			s_cBannerOn = false;
		}
		return;
	}
	if (!s_cBannerOn || s_cBannerKey != level) {
		lv_obj_set_style_bg_color(s_banner, level == LEVEL_CRIT ? COL_CRIT : COL_WARN, 0);
		if (text) lv_label_set_text(s_lblBanner, text);
		lv_obj_clear_flag(s_banner, LV_OBJ_FLAG_HIDDEN);
		s_cBannerOn = true;
		s_cBannerKey = level;
	} else if (text) {
		lv_label_set_text(s_lblBanner, text); // 同级不同值（温度爬升）也要更新数字
	}
}

void gaugeUiInit() {
	lv_obj_t* scr = lv_scr_act();
	lv_obj_set_style_bg_color(scr, COL_BG, 0);

	// ---- 转速弧（无旋钮纯指示）----
	s_arcRpm = lv_arc_create(scr);
	lv_obj_set_size(s_arcRpm, 292, 292);
	lv_obj_align(s_arcRpm, LV_ALIGN_CENTER, 0, -34);
	lv_arc_set_rotation(s_arcRpm, 135);
	lv_arc_set_bg_angles(s_arcRpm, 0, 270);
	lv_arc_set_range(s_arcRpm, 0, ARC_RPM_MAX);
	lv_arc_set_value(s_arcRpm, 0);
	lv_obj_remove_style(s_arcRpm, NULL, LV_PART_KNOB);          // 不要旋钮
	lv_obj_clear_flag(s_arcRpm, LV_OBJ_FLAG_CLICKABLE);         // 不可点
	lv_obj_set_style_arc_width(s_arcRpm, 16, LV_PART_MAIN);
	lv_obj_set_style_arc_width(s_arcRpm, 16, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(s_arcRpm, COL_ARC_BG, LV_PART_MAIN);
	lv_obj_set_style_arc_color(s_arcRpm, COL_ACCENT, LV_PART_INDICATOR);
	lv_obj_set_style_arc_rounded(s_arcRpm, true, LV_PART_INDICATOR);

	// ---- 弧心：挡位大字 + rpm 数字 ----
	s_lblGear = makeLabel(scr, FONT_XL, COL_TEXT, LV_ALIGN_CENTER, 0, -64, "N");
	s_lblRpm  = makeLabel(scr, FONT_S,  COL_DIM,  LV_ALIGN_CENTER, 0, 0, "0 rpm");

	// ---- 水温 / 油温 ----
	s_lblWater = makeLabel(scr, FONT_S, COL_TEXT, LV_ALIGN_CENTER, -112, 112, "W --");
	s_lblOil   = makeLabel(scr, FONT_S, COL_TEXT, LV_ALIGN_CENTER,  112, 112, "O --");

	// ---- 车速 ----
	s_lblSpeed = makeLabel(scr, FONT_L, COL_TEXT, LV_ALIGN_CENTER, -20, 168, "--");
	makeLabel(scr, FONT_XS, COL_DIM, LV_ALIGN_CENTER, 52, 182, "km/h");

	// ---- 链路状态 ----
	s_lblLink = makeLabel(scr, FONT_XS, COL_DIM, LV_ALIGN_TOP_MID, 0, 22, "LINK --");

	// ---- 报警横幅（最底部通栏）----
	s_banner = lv_obj_create(scr);
	lv_obj_set_size(s_banner, 380, 46);
	lv_obj_align(s_banner, LV_ALIGN_BOTTOM_MID, 0, -8);
	lv_obj_set_style_bg_color(s_banner, COL_CRIT, 0);
	lv_obj_set_style_bg_opa(s_banner, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(s_banner, 0, 0);
	lv_obj_set_style_radius(s_banner, 8, 0);
	lv_obj_clear_flag(s_banner, LV_OBJ_FLAG_SCROLLABLE);
	s_lblBanner = makeLabel(s_banner, FONT_M, lv_color_hex(0xFFFFFF),
	                        LV_ALIGN_CENTER, 0, 0, "");
	lv_obj_add_flag(s_banner, LV_OBJ_FLAG_HIDDEN); // 初始隐藏
	s_cBannerOn = false;
}

// ---- 把哨兵值翻译成显示文本的几个小帮手 ----
static const char* gearText(uint8_t gear) {
	if (gear == 0xFF) return "--";       // 没数据
	if (gear == 0)    return "N";        // 空挡
	static char buf[2];
	buf[0] = static_cast<char>('0' + (gear > 9 ? 9 : gear));
	buf[1] = '\0';
	return buf;                           // 1~6：直接显示数字
}

static void tempText(char* out, size_t cap, char prefix, int16_t tempC) {
	if (tempC == 0x7FFF) snprintf(out, cap, "%c --", prefix);
	else                 snprintf(out, cap, "%c %d", prefix, static_cast<int>(tempC));
}

void gaugeUiRefresh() {
	LinkSnapshot s = linkRxGetSnapshot();
	if (s.seq == s_seq) return; // 数据没变：直接走人（空闲零重绘的关键）
	s_seq = s.seq;

	// ---- 链路状态 ----
	if (s.linkUp != s_cLinkUp) {
		s_cLinkUp = s.linkUp;
		if (s.linkUp) {
			lv_label_set_text(s_lblLink, "LINK OK");
			lv_obj_set_style_text_color(s_lblLink, COL_OK, 0);
		} else {
			lv_label_set_text(s_lblLink, "LINK LOST");
			lv_obj_set_style_text_color(s_lblLink, COL_CRIT, 0);
		}
	}

	// ---- 断链：数值全部置为「没数据」，转速弧归零 ----
	uint16_t rpm   = s.linkUp ? s.tel.rpm       : 0;
	uint16_t speed = s.linkUp ? s.tel.speedKmh  : 0xFFFF;
	int16_t  water = s.linkUp ? s.tel.waterTempC : 0x7FFF;
	int16_t  oil   = s.linkUp ? s.tel.oilTempC   : 0x7FFF;
	uint8_t  gear  = s.linkUp ? s.tel.gear       : 0xFF;

	// ---- 转速弧（量程封顶 8000，≥红线变红）----
	if (rpm != s_cRpm) {
		s_cRpm = rpm;
		uint16_t shown = rpm > ARC_RPM_MAX ? ARC_RPM_MAX : rpm;
		lv_arc_set_value(s_arcRpm, shown);
		lv_obj_set_style_arc_color(s_arcRpm, rpm >= REDLINE_RPM ? COL_REDLINE : COL_ACCENT,
		                           LV_PART_INDICATOR);
		char buf[16];
		snprintf(buf, sizeof(buf), "%u rpm", static_cast<unsigned>(rpm));
		lv_label_set_text(s_lblRpm, buf);
	}

	// ---- 挡位 ----
	if (gear != s_cGear) {
		s_cGear = gear;
		lv_label_set_text(s_lblGear, gearText(gear));
	}

	// ---- 温度 ----
	if (water != s_cWater) {
		s_cWater = water;
		char buf[12];
		tempText(buf, sizeof(buf), 'W', water);
		lv_label_set_text(s_lblWater, buf);
	}
	if (oil != s_cOil) {
		s_cOil = oil;
		char buf[12];
		tempText(buf, sizeof(buf), 'O', oil);
		lv_label_set_text(s_lblOil, buf);
	}

	// ---- 车速 ----
	if (speed != s_cSpeed) {
		s_cSpeed = speed;
		char buf[8];
		if (speed == 0xFFFF) snprintf(buf, sizeof(buf), "--");
		else                 snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(speed));
		lv_label_set_text(s_lblSpeed, buf);
	}

	// ---- 报警横幅（优先级：断链 > 报警事件 > 无）----
	if (!s.linkUp) {
		setBanner(true, LEVEL_CRIT, "LINK LOST");
	} else if (s.alarmActive) {
		char buf[32];
		switch (s.alarmId) {
			case ALARM_WATER_TEMP:
				snprintf(buf, sizeof(buf), "水温 %d C", static_cast<int>(s.alarmValue));
				break;
			case ALARM_OIL_TEMP:
				snprintf(buf, sizeof(buf), "油温 %d C", static_cast<int>(s.alarmValue));
				break;
			case ALARM_CAN_TIMEOUT:
				snprintf(buf, sizeof(buf), "CAN 中断 %d ms", static_cast<int>(s.alarmValue));
				break;
			case ALARM_GPS_NO_FIX:
				snprintf(buf, sizeof(buf), "GPS 无定位");
				break;
			default:
				snprintf(buf, sizeof(buf), "报警 id=%u", static_cast<unsigned>(s.alarmId));
				break;
		}
		setBanner(true, s.alarmLevel, buf);
	} else {
		setBanner(false, 0, nullptr);
	}
}
