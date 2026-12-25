/* Open-UV5R-Mini: the main screen (layout in ui/screen_main.h). */
#include "ui/screen_main.h"
#include "driver/st7735s.h"
#include "ui/helper.h"
#include "ui/icons.h"
#include "ui/status.h"
#include "ui/theme.h"
#include "ui/userfont.h"
#include "ui/font9x12.h"
#include "ui/font.h"
#include "ui/font6x6.h"

#define BAR_H     11u
#define PANEL_Y0  13u
#define PANEL_H   48u
#define PANEL_GAP 3u
#define BOTTOM_Y  116u
/* one side only: where its rows are, from SINGLE_Y */
#define SINGLE_Y    20u
#define SINGLE_BIG  26u
#define SINGLE_TAGS 52u

static UiMain_t s_shown;

/* the firmware has no C library: memcpy and memset only (driver/mem.c) */
static int differ(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a != *b;
}

char *UI_FormatFreq(char *b, uint32_t f)
{
	uint32_t mhz = f / 100000u, rest = f % 100000u;
	char *p = b;

	if (mhz >= 1000)                     /* "1296.5000": still 9 characters */
		*p++ = (char)('0' + mhz / 1000);
	*p++ = mhz >= 100 ? (char)('0' + mhz / 100 % 10) : ' ';
	*p++ = (char)('0' + mhz / 10 % 10);
	*p++ = (char)('0' + mhz % 10);
	*p++ = '.';
	for (uint32_t d = 10000u; d > (mhz >= 1000 ? 1u : 0u); d /= 10)
		*p++ = (char)('0' + rest / d % 10);
	*p = 0;
	return b;
}

/* ------------------------------------------------------------------------------------------- status bar */
/* A tag: text in a filled pill, 9 pixels high, the corners rounded off; the value goes inside with its label
 * ("CT 88.5"), so a tag reads as one thing (Sean, 2026-11-24: values outside the bubbles looked odd). Returns the x
 * after it and a 3-pixel gap. */
static uint8_t pill_on(uint8_t x, uint8_t y, const char *text, uint16_t fill, uint16_t around)
{
	uint8_t n = (uint8_t)FONT_Length(text), w;

	w = (uint8_t)(6 * n + 3);
	if (x + w > LCD_WIDTH)
		return x;
	ST7735S_FillRect(x, y, w, 9, fill);
	UI_PrintString(text, (uint8_t)(x + 2), (uint8_t)(y + 1), COLOR_BG, fill, 1);
	ST7735S_FillRect(x, y, 1, 1, around);
	ST7735S_FillRect((uint8_t)(x + w - 1), y, 1, 1, around);
	ST7735S_FillRect(x, (uint8_t)(y + 8), 1, 1, around);
	ST7735S_FillRect((uint8_t)(x + w - 1), (uint8_t)(y + 8), 1, 1, around);
	return (uint8_t)(x + w + 3);
}

static uint8_t pill(uint8_t x, uint8_t y, const char *text, uint16_t fill)
{
	return pill_on(x, y, text, fill, COLOR_BG);
}

static void flag_icon(const Icon_t *icon, uint8_t x, bool on, uint16_t color)
{
	if (on)
		UI_DrawIcon(icon, x, 1, color, COLOR_BAR);
	else
		ST7735S_FillRect(x, 1, icon->w, icon->h, COLOR_BAR);
}

static void draw_battery(const UiMain_t *v)
{
	UiStatus_t s = { .battery = v->battery, .battery_low = v->battery_low, .battery_hide = v->battery_hide,
	                 .timer = v->timer };

	for (unsigned i = 0; i < sizeof s.battery_text; i++)
		s.battery_text[i] = v->battery_text[i];
	UI_DrawBattery(&s);                  /* the same as on every other screen (ui/status.c) */
}

static void draw_status(const UiMain_t *v, bool full)
{
	const UiMain_t *o = &s_shown;

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, BAR_H, COLOR_BAR);
	}
	/* F at the far left, as on every screen (ui/status.h) */
	if (full || v->fkey != o->fkey)
		UI_DrawFKey(v->fkey);
	/* no volume: the radio has a knob; squelch is each side's, in its tags. Dual watch as a tag */
	if (full || v->dual_watch != o->dual_watch) {
		if (v->dual_watch)
			pill_on(12, 1, "DW", COLOR_INFO, COLOR_BAR);
		else
			ST7735S_FillRect(12, 1, 15, 9, COLOR_BAR);
	}
	/* the icons sit left of x 102 so a battery percentage ("100%", from x 103) has room */
	if (full || v->scan != o->scan || v->scan_hold != o->scan_hold)
		flag_icon(&ICON_STATUS_SCAN, 58, v->scan, v->scan_hold ? COLOR_RX : COLOR_WARN);
	if (full || v->lamp != o->lamp || v->strobe != o->strobe)
		flag_icon(&ICON_STATUS_LAMP, 69, v->lamp, v->strobe ? COLOR_TX : COLOR_WARN);
	if (full || v->warning != o->warning)
		flag_icon(&ICON_STATUS_WARNING, 80, v->warning, COLOR_TX);
	if (full || v->locked != o->locked)
		flag_icon(&ICON_STATUS_LOCK, 92, v->locked, COLOR_WARN);
	if (full || v->battery != o->battery || v->battery_low != o->battery_low || v->battery_hide != o->battery_hide
	    || v->timer != o->timer || differ(v->battery_text, o->battery_text))
		draw_battery(v);
}

/* ------------------------------------------------------------------------------------------- side panels */
static uint8_t panel_y(uint8_t side) { return (uint8_t)(PANEL_Y0 + side * (PANEL_H + PANEL_GAP)); }

static void draw_meter(uint8_t y, int8_t lit, uint8_t state)
{
	if (lit < 0) {
		ST7735S_FillRect(104, y, 22, 9, COLOR_BG);
		return;
	}
	for (int i = 0; i < UI_METER_BARS; i++) {
		uint8_t h = (uint8_t)(3 + i), x = (uint8_t)(105 + 3 * i);
		uint16_t c = i < lit ? (state == UI_STATE_TX ? COLOR_TX : COLOR_RX) : COLOR_FAINT;
		if (h < 9)
			ST7735S_FillRect(x, y, 2, (uint8_t)(9 - h), COLOR_BG);
		ST7735S_FillRect(x, (uint8_t)(y + 9 - h), 2, h, c);
	}
}



/* the time since the last reception goes where the icon and the meter are, while there is nothing to show there */
static bool ago(const UiSide_t *s) { return s->since[0] && s->state == UI_STATE_IDLE && s->meter <= 0; }

static void draw_ago(const UiSide_t *s, uint8_t y)
{
	char b[7] = "      ";
	unsigned n = 0;

	while (s->since[n])
		n++;
	for (unsigned i = 0; i < n; i++)
		b[6u - n + i] = s->since[i];
	UI_PrintString(b, 91, y, s->since_new ? COLOR_RX : COLOR_DIM, COLOR_BG, 1);
}

static uint16_t freq_color(const UiSide_t *s, bool active)
{
	if (s->state == UI_STATE_TX)
		return COLOR_TX;
	if (s->state == UI_STATE_RX)
		return COLOR_RX;
	return active ? COLOR_TEXT : COLOR_DIM;
}

static unsigned length(const char *s) { return FONT_Length(s); }

static uint8_t compact_tag(const char *s, uint8_t x, uint8_t y, uint16_t color, uint8_t limit, uint8_t gap)
{
	char b[22];
	unsigned n = 0;
	while (s[n] && n < sizeof b - 1 && x + (n + 1u) * UI_FONT6X6_WIDTH + 3u <= limit) {
		b[n] = s[n];
		n++;
	}
	b[n] = 0;
	return (uint8_t)(UI_PrintBadge6x6(b, x, y, COLOR_BG, color, COLOR_BG) + gap);
}

static void draw_tags(const UiSide_t *s, uint8_t y, bool active)
{
	uint16_t c = active ? COLOR_INFO : COLOR_DIM;
	const char *mode = s->wfm ? "WFM" : s->mode[0] ? s->mode : s->am > 1 ? "USB" : s->am ? "AM" : "FM";
	char tone[18], sq[4] = "SQ0", *p = tone;
	uint8_t x = 2, gap = 3, sq_x = LCD_WIDTH - 21;
	unsigned w;

	/* "CT 88.5"; a DCS code already says what it is ("D023N"), and so does a split "88.5/D023N" */
	if (s->tone_kind != UI_TONE_NONE) {
		const char *q = s->tone;
		bool split = false;
		for (const char *r = q; *r; r++)
			split |= *r == '/';
		if (s->tone_kind == UI_TONE_CTCSS && !split) {
			*p++ = 'C'; *p++ = 'T'; *p++ = ' ';
		}
		while (*q && p < tone + sizeof tone - 1)
			*p++ = *q++;
	}
	*p = 0;
	sq[2] = (char)('0' + s->squelch % 10u);
	/* the squelch stays at the right. A long pair of tones leaves less room: the tags move together, and the squelch
	 * is only its digit */
	w = 2u + 6u * length(mode) + 6u;
	if (!s->wfm)
		w += 24u;
	if (s->shift)
		w += 12u;
	if (tone[0])
		w += 6u * length(tone) + 6u;
	if (!s->wfm && w > sq_x) {
		gap = 1;
		sq_x = LCD_WIDTH - 9;
	}

	ST7735S_FillRect(0, y, LCD_WIDTH, 9, COLOR_BG);
	if (s->name_freq) {
		uint8_t limit = s->wfm ? LCD_WIDTH : (uint8_t)(sq_x - 2u);
		y += 2u;
		x = compact_tag(mode, 2, y, c, limit, gap);
		if (!s->wfm) {
			x = compact_tag(s->narrow ? "N" : "W", x, y, c, limit, gap);
			x = compact_tag(s->high_power ? "H" : "L", x, y,
			                active && s->high_power ? COLOR_WARN : c, limit, gap);
		}
		if (s->shift)
			x = compact_tag(s->shift > 0 ? "+" : "-", x, y, c, limit, gap);
		if (tone[0])
			compact_tag(tone, x, y, c, limit, gap);
		if (!s->wfm)
			UI_PrintBadge6x6(sq_x == LCD_WIDTH - 9 ? sq + 2 : sq, sq_x, y, COLOR_BG, c, COLOR_BG);
		return;
	}
	x = (uint8_t)(pill(x, y, mode, c) - 3 + gap);
	if (!s->wfm) {                       /* WFM is receive only: no power letter, and no squelch */
		x = (uint8_t)(pill(x, y, s->narrow ? "N" : "W", c) - 3 + gap);
		x = (uint8_t)(pill(x, y, s->high_power ? "H" : "L", active && s->high_power ? COLOR_WARN : c) - 3 + gap);   /* power as a letter */
	}
	if (s->shift)
		x = (uint8_t)(pill(x, y, s->shift > 0 ? "+" : "-", c) - 3 + gap);
	if (tone[0])
		pill(x, y, tone, c);
	if (!s->wfm)
		pill(sq_x, y, sq_x == LCD_WIDTH - 9 ? sq + 2 : sq, active ? COLOR_TEXT : COLOR_DIM);
}

/* A receive-only channel: a pixel "TX" crossed out in red, left of the big name or frequency. Two 1-bit icons of one
 * size (assets/icons/notx_*.txt), drawn as one so that each has its own colour. The big line then starts at NOTX_X,
 * which still holds its 9 characters. */
#define NOTX_X 15u

static void draw_no_tx(uint8_t y)
{
	const Icon_t *t = &ICON_NOTX_TEXT, *x = &ICON_NOTX_CROSS;
	uint8_t stride = (uint8_t)((t->w + 7u) / 8u);

	ST7735S_SetWindow(1, y, t->w, t->h);
	for (uint8_t row = 0; row < t->h; row++)
		for (uint8_t col = 0; col < t->w; col++) {
			unsigned i = row * stride + col / 8u, bit = 7u - col % 8u;
			ST7735S_PushPixel(x->bits[i] >> bit & 1u ? COLOR_TX : t->bits[i] >> bit & 1u ? COLOR_TEXT : COLOR_BG);
		}
	ST7735S_End();
}

/* Stable scanning heading, the selected display content, and real list progress.
 * Compact text fits the full channel name. Only the active panel changes; RX/hold uses draw_side. */
static bool scan_panel(const UiMain_t *v, uint8_t n)
{
	return v->active == n && v->scan && !v->scan_hold && v->side[n].state == UI_STATE_IDLE && !v->entry[0];
}

static void scan_text(const char *text, uint8_t x, uint8_t y, uint16_t color)
{
	UI_PrintString6x6(text, x, y, color, COLOR_BG);
}

static void draw_scan(const UiMain_t *v, uint8_t n, bool full)
{
	const UiSide_t *s = &v->side[n], *o = &s_shown.side[n];
	uint8_t y = v->single ? SINGLE_Y : panel_y(n);
	uint8_t detail = v->single ? 43u : 26u, progress = v->single ? 72u : 40u;
	char b[12], count[8];
	if (full) {
		UI_DrawIcon(n ? &ICON_SIDE_B : &ICON_SIDE_A, 2, (uint8_t)(y + 1), COLOR_ACCENT, COLOR_BG);
		if (!v->single)
			ST7735S_FillRect(0, (uint8_t)(y + PANEL_H - 1), LCD_WIDTH, 1, COLOR_ACCENT);
		UI_PrintWindow9x12("SCANNING", 10, (uint8_t)(y + (v->single ? 23u : 12u)), 72, 0, COLOR_TEXT, COLOR_BG);
	}
	if (full || differ(s->label, o->label))
		UI_PrintPadded(s->label, 14, (uint8_t)(y + 2), COLOR_TEXT, COLOR_BG, 12);
	if (full || s->freq != o->freq || s->name_freq != o->name_freq || differ(s->big, o->big)) {
		/* Two 6px rows, 8px apart; stop before the progress row. */
		ST7735S_FillRect(0, (uint8_t)(y + detail), LCD_WIDTH, 8u + UI_FONT6X6_HEIGHT, COLOR_BG);
		scan_text(s->big[0] ? s->big : UI_FormatFreq(b, s->freq), 10, (uint8_t)(y + detail), COLOR_TEXT);
		if (s->name_freq)
			scan_text(UI_FormatFreq(b, s->freq), 10, (uint8_t)(y + detail + 8), COLOR_DIM);
	}
	if (full || v->scan_pos != s_shown.scan_pos || v->scan_total != s_shown.scan_total) {
		ST7735S_FillRect(0, (uint8_t)(y + progress), LCD_WIDTH, UI_FONT6X6_HEIGHT, COLOR_BG);
		if (v->scan_total) {
			const char *p = UI_FormatDec(b, v->scan_pos, v->scan_pos >= 100 ? 3 : v->scan_pos >= 10 ? 2 : 1);
			unsigned at = 0;
			while (*p && at < 3) count[at++] = *p++;
			count[at++] = '/';
			p = UI_FormatDec(b, v->scan_total, v->scan_total >= 100 ? 3 : v->scan_total >= 10 ? 2 : 1);
			while (*p && at < sizeof count - 1) count[at++] = *p++;
			count[at] = 0;
			scan_text(count, (uint8_t)(126u - at * 6u), (uint8_t)(y + progress), COLOR_INFO);
			unsigned lit = (unsigned)v->scan_pos * 20u / v->scan_total;
			for (unsigned i = 0; i < 20; i++)
				ST7735S_FillRect((uint8_t)(10 + i * 3), (uint8_t)(y + progress + 3), 2, 3,
				                 i < lit ? COLOR_ACCENT : COLOR_FAINT);
		}
	}
}

#if CHANNEL_NAMES16
static uint32_t s_scroll_start;
static uint8_t s_scroll_offset, s_font_revision;
static bool s_scroll_changed;
unsigned UI_NameWindowOffset(unsigned len, unsigned cell, unsigned window, uint32_t elapsed_ms)
{
	if (!cell || !window || len * cell <= window) return 0;
	unsigned end = len * cell - window, steps = (end + cell - 1u) / cell;
	uint32_t end_at = 3000u + (steps - 1u) * 350u;
	if (elapsed_ms < 3000u || elapsed_ms >= end_at + 3000u) return 0;
	unsigned offset = (1u + (elapsed_ms - 3000u) / 350u) * cell;
	return offset < end ? offset : end;
}

static unsigned name_window(uint8_t x)
{
	unsigned w = LCD_WIDTH - x - 2u;
	return w < 113u ? w : 113u;
}
/* An installed NAME font of any size is used; with none, the built-in 9x12. Its own cell is the scroll step. */
static uint8_t name_height(void)
{
	return UFONT_Ready() ? UFONT_Height() : 12u;
}

static void draw_name(const char *s, uint8_t x, uint8_t y, uint16_t color, bool active)
{
	unsigned off = active ? s_scroll_offset : 0;
	if (UFONT_Ready())
		UFONT_PrintWindow(s, x, y, (uint8_t)name_window(x), off, color, COLOR_BG);
	else UI_PrintWindow9x12(s, x, y, (uint8_t)name_window(x), off, color, COLOR_BG);
}
#else
#define s_scroll_changed false
#endif

static void draw_side(const UiMain_t *v, uint8_t n, bool full)
{
	const UiSide_t *s = &v->side[n], *o = &s_shown.side[n];
	bool active = v->active == n, was = s_shown.active == n;
	bool typing = active && v->entry[0], typed = was && s_shown.entry[0];
	uint8_t y = v->single ? SINGLE_Y : panel_y(n);
	uint8_t big = v->single ? SINGLE_BIG : 14u, tags = v->single ? SINGLE_TAGS : 35u;
	char b[12];
	bool layout_changed = s->name_freq != o->name_freq || s->channel_name != o->channel_name;

	bool scanning = scan_panel(v, n), scanned = scan_panel(&s_shown, n);
	if (scanning != scanned) {
		ST7735S_FillRect(0, y, LCD_WIDTH, v->single ? PANEL_Y0 + 2 * PANEL_H + PANEL_GAP - 1 - y : PANEL_H, COLOR_BG);
		full = true;
	}
	if (scanning) {
		draw_scan(v, n, full);
		return;
	}

	if (full || active != was) {
		UI_DrawIcon(n ? &ICON_SIDE_B : &ICON_SIDE_A, 2, (uint8_t)(y + 1), active ? COLOR_ACCENT : COLOR_DIM, COLOR_BG);
		if (!v->single)
			ST7735S_FillRect(0, (uint8_t)(y + PANEL_H - 1), LCD_WIDTH, 1, active ? COLOR_ACCENT : COLOR_BAR);
	}
	if (full || active != was || layout_changed || differ(s->label, o->label)) {
		if (s->name_freq) {
			ST7735S_FillRect(14, (uint8_t)(y + 2), 72, 8, COLOR_BG);
			UI_PrintString6x6(s->label[0] ? s->label : "VFO", 14, (uint8_t)(y + 3), COLOR_DIM, COLOR_BG);
		} else
		UI_PrintPadded(s->label[0] ? s->label : "VFO", 14, (uint8_t)(y + 2), active ? COLOR_TEXT : COLOR_DIM, COLOR_BG, 12);
	}
	bool a = ago(s), changed = full || a != ago(o);
	if (changed)
		ST7735S_FillRect(91, (uint8_t)(y + 1), 37, 9, COLOR_BG);
	if (a && (changed || differ(s->since, o->since) || s->since_new != o->since_new))
		draw_ago(s, (uint8_t)(y + 2));
	if (!a && (changed || s->state != o->state)) {
		if (s->state == UI_STATE_IDLE)
			ST7735S_FillRect(92, (uint8_t)(y + 1), 9, 9, COLOR_BG);
		else
			UI_DrawIcon(s->state == UI_STATE_TX ? &ICON_STATE_TX : &ICON_STATE_RX, 92, (uint8_t)(y + 1),
			            s->state == UI_STATE_TX ? COLOR_TX : COLOR_RX, COLOR_BG);
	}
	if (!a && (changed || s->meter != o->meter || s->state != o->state))
		draw_meter((uint8_t)(y + 1), s->meter, s->state);

	bool text_changed = (active && s_scroll_changed) || full || typed != typing || active != was || s->freq != o->freq
	                    || differ(s->big, o->big) || s->state != o->state || s->rx_only != o->rx_only || layout_changed;
	if (!full && (layout_changed || ((s->name_freq || s->channel_name) && typed != typing)))
		ST7735S_FillRect(0, (uint8_t)(y + 11), LCD_WIDTH, (uint8_t)(tags - 11), COLOR_BG);
	if (!typing && s->name_freq) {
		if (text_changed) {
			uint8_t bx = s->rx_only ? NOTX_X : 10u;
#if CHANNEL_NAMES16
			uint8_t height = name_height();
#else
			bool font = UFONT_Ready() && length(s->big) * UFONT_Width() <= (unsigned)LCD_WIDTH - bx;
			uint8_t height = font ? UFONT_Height() : 12u;
#endif
			uint8_t ny = v->single ? big - 3u : (uint8_t)(13u - (height > 12u ? height - 12u : 0u));
			ST7735S_FillRect(0, (uint8_t)(y + 11), LCD_WIDTH, (uint8_t)(tags - 11), COLOR_BG);
			if (s->rx_only) draw_no_tx((uint8_t)(y + ny + 2));
#if CHANNEL_NAMES16
			draw_name(s->big, bx, (uint8_t)(y + ny), freq_color(s, active), active);
#else
			if (font) UFONT_Print(s->big, bx, (uint8_t)(y + ny), freq_color(s, active), COLOR_BG, 12);
			else UI_PrintWindow9x12(s->big, bx, (uint8_t)(y + ny), (uint8_t)(LCD_WIDTH - bx), 0, freq_color(s, active), COLOR_BG);
#endif
			UI_PrintString6x6(UI_FormatFreq(b, s->freq), bx, (uint8_t)(y + ny + height + 2), COLOR_DIM, COLOR_BG);
		}
	} else if (typing) {
		if (!full && !typed && (o->rx_only
#if CHANNEL_NAMES16
		    || o->channel_name
#endif
		    ))
			ST7735S_FillRect(0, (uint8_t)(y + big), LCD_WIDTH, 14, COLOR_BG);
		if (full || !typed || layout_changed || differ(v->entry, s_shown.entry))
			UI_PrintString(v->entry, 10, (uint8_t)(y + big), COLOR_WARN, COLOR_BG, 2);
	} else if (text_changed) {
		uint8_t bx = s->rx_only ? NOTX_X : 10u;
		const char *t = s->big[0] ? s->big : UI_FormatFreq(b, s->freq);
		if (!full)                           /* the lowest row of a name that was on two lines */
			ST7735S_FillRect(0, (uint8_t)(y + big + 14), LCD_WIDTH, 1, COLOR_BG);
		if (!full && (s->rx_only != o->rx_only
#if CHANNEL_NAMES16
		    || typed
#endif
		    ))                               /* the big line starts somewhere else: all of it cleared */
			ST7735S_FillRect(0, (uint8_t)(y + big), LCD_WIDTH, 14, COLOR_BG);
		if (s->rx_only)
			draw_no_tx((uint8_t)(y + big + 1));   /* the middle of the 14-pixel line */
		unsigned len = length(t);
#if CHANNEL_NAMES16
		if (s->channel_name && s->big[0]) {
			ST7735S_FillRect(bx, (uint8_t)(y + big), (uint8_t)(LCD_WIDTH - bx), 14, COLOR_BG);
			draw_name(t, bx, (uint8_t)(y + big + (14u - name_height()) / 2u), freq_color(s, active), active);
		} else {
#endif
		if (!full && s->big[0] && UFONT_Ready() && len * UFONT_Width() > LCD_WIDTH - bx - 2u)
			ST7735S_FillRect(bx, (uint8_t)(y + big), (uint8_t)(LCD_WIDTH - bx), 14, COLOR_BG);   /* a wide font name before */
		if (s->big[0] && UFONT_Ready() && len * UFONT_Width() <= LCD_WIDTH - bx - 2u) {
			/* a channel's name in its installed font: the whole 14-pixel line from bx, so a longer name from
			 * before leaves nothing of itself */
			ST7735S_FillRect(bx, (uint8_t)(y + big), (uint8_t)(LCD_WIDTH - bx), 14, COLOR_BG);
			UFONT_Print(t, bx, (uint8_t)(y + big + (14u - UFONT_Height()) / 2u), freq_color(s, active), COLOR_BG,
			            (uint8_t)len);
		} else if (s->channel_name) {
			ST7735S_FillRect(bx, (uint8_t)(y + big), (uint8_t)(LCD_WIDTH - bx), 14, COLOR_BG);
			UI_PrintWindow9x12(t, bx, (uint8_t)(y + big + 1u), (uint8_t)(LCD_WIDTH - bx), 0, freq_color(s, active), COLOR_BG);
		} else if (len <= 9) {                  /* large, 9 characters */
			char p[10];
			unsigned i = 0;
			for (; i < 9 && t[i]; i++)
				p[i] = t[i];
			for (; i < 9; i++)
				p[i] = ' ';
			p[9] = 0;
			UI_PrintString(p, bx, (uint8_t)(y + big), freq_color(s, active), COLOR_BG, 2);
		} else {
			/* too long for large: two lines of small text, split at the space nearest the middle (dropped), or
			 * half way through a name with no space */
			char l1[13], l2[13];
			unsigned cut = (len + 1) / 2, skip = 0, i;
			for (unsigned d = 0; d <= len / 2; d++) {
				if (cut >= d && cut - d > 0 && t[cut - d] == ' ') { cut -= d; skip = 1; break; }
				if (cut + d < len && t[cut + d] == ' ') { cut += d; skip = 1; break; }
			}
			for (i = 0; i < cut && i < 12; i++)
				l1[i] = t[i];
			l1[i] = 0;
			for (i = 0; cut + skip + i < len && i < 12; i++)
				l2[i] = t[cut + skip + i];
			l2[i] = 0;
			ST7735S_FillRect(bx, (uint8_t)(y + big), 108, 14, COLOR_BG);
			UI_PrintString(l1, bx, (uint8_t)(y + big), freq_color(s, active), COLOR_BG, 1);
			UI_PrintString(l2, bx, (uint8_t)(y + big + 8), freq_color(s, active), COLOR_BG, 1);
		}
#if CHANNEL_NAMES16
		}
#endif
	}
	if (full || active != was || layout_changed || s->am != o->am || s->narrow != o->narrow || s->wfm != o->wfm || s->high_power != o->high_power
	    || s->squelch != o->squelch
	    || differ(s->mode, o->mode)
	    || s->shift != o->shift || s->tone_kind != o->tone_kind || differ(s->tone, o->tone))
		draw_tags(s, (uint8_t)(y + tags), active);
}

/* The microphone meter: in the empty part of the bottom line, centred between the end of the text and the right edge
 * (the text is at most 14 characters while it is on). Green, then yellow from two thirds, red from five sixths. */
#define MIC_SEGS UI_MIC_SEGS
static uint8_t mic_x(const char *text)
{
	unsigned n = FONT_Length(text);

	return (uint8_t)(6u * n + (LCD_WIDTH - 6u * n - MIC_SEGS * 3u) / 2u);
}

static void draw_mic(int8_t lit, uint8_t x0)
{
	for (int i = 0; i < MIC_SEGS; i++) {
		uint16_t c = i >= lit ? COLOR_FAINT : i * 6 >= MIC_SEGS * 5 ? COLOR_TX : i * 3 >= MIC_SEGS * 2 ? COLOR_WARN : COLOR_RX;
		ST7735S_FillRect((uint8_t)(x0 + 3 * i), BOTTOM_Y + 2, 2, 7, c);
	}
}

/* ------------------------------------------------------------------------------------------- whole screen */
void UI_MainDraw(const UiMain_t *v, bool full)
{
#if CHANNEL_NAMES16
	const UiSide_t *a = &v->side[v->active], *old = &s_shown.side[s_shown.active];
	bool font_changed = s_font_revision != UFONT_Revision();
	s_font_revision = UFONT_Revision();
	if (font_changed) full = true;
	bool reset = full || v->active != s_shown.active || v->single != s_shown.single
	             || a->freq != old->freq || differ(a->label, old->label) || differ(a->big, old->big)
	             || a->name_freq != old->name_freq || a->channel_name != old->channel_name || a->rx_only != old->rx_only || v->entry[0] || v->scan || a->state == UI_STATE_TX;
	if (reset) s_scroll_start = v->now_ms;
	unsigned offset = 0;
	unsigned cell = UFONT_Ready() ? UFONT_Width() : 9u;
	if (!reset && a->channel_name) offset = UI_NameWindowOffset(length(a->big), cell, name_window(a->rx_only ? NOTX_X : 10u),
	                                        v->now_ms - s_scroll_start);
	s_scroll_changed = offset != s_scroll_offset;
	s_scroll_offset = (uint8_t)offset;

#endif
	/* the one side shown has changed, or the layout has: everything again */
	if (v->single != s_shown.single || (v->single && v->active != s_shown.active))
		full = true;
	if (full)
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
	draw_status(v, full);
	if (v->single) {
		if (full)                            /* the line over the bottom text, where side B's panel ends */
			ST7735S_FillRect(0, PANEL_Y0 + 2 * PANEL_H + PANEL_GAP - 1, LCD_WIDTH, 1, COLOR_BAR);
		draw_side(v, v->active, full);
	} else {
		draw_side(v, 0, full);
		draw_side(v, 1, full);
	}
	bool text = full || differ(v->bottom, s_shown.bottom) || v->bottom_color != s_shown.bottom_color;
	if (text)
		UI_PrintPadded(v->bottom, 0, BOTTOM_Y + 2, v->bottom_color, COLOR_BG, 21);
	if (v->mic && (text || v->mic != s_shown.mic))
		draw_mic((int8_t)(v->mic - 1), mic_x(v->bottom));
	else if (!v->mic && s_shown.mic && !text)
		ST7735S_FillRect(mic_x(s_shown.bottom), BOTTOM_Y + 2, MIC_SEGS * 3, 7, COLOR_BG);
	s_shown = *v;
}
