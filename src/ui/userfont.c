/* Open-UV5R-Mini: a channel name in an installed bitmap font. See ui/userfont.h. */
#include "ui/userfont.h"
#include "ui/font.h"
#include "app/monitor.h"
#include "driver/extflash.h"
#include "driver/st7735s.h"
#include "ui/theme.h"

/* The active slot's header, and nothing else: a glyph is read from the flash as it is drawn, so a font costs the
 * image 32 bytes of .bss rather than up to 1920. */
static uint8_t s_hdr[UFONT_HEADER];
#if CHANNEL_NAMES16
static uint8_t s_revision;
uint8_t UFONT_Revision(void) { return s_revision; }
#endif

/* The system font: the active slot's 64 glyphs, at most 6 bytes each (the height is at most 8, so a column is one
 * byte), 384 bytes, and its place and size. UI_PrintString draws a character from here, with no flash read. */
static uint8_t s_sys[UFONT_SYS_W * UFONT_COUNT];
static uint8_t s_sys_slot;               /* 0: the built-in font */
static uint8_t s_sys_w, s_sys_h;

static uint16_t crc16(uint16_t crc, const uint8_t *p, unsigned n)
{
	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
	}
	return crc;
}

static uint32_t slot_base(unsigned slot)
{
	return EXTFLASH_FONT_LO + (slot - 1u) * UFONT_SLOT_SIZE;
}

/* The 32-byte header at base, checked as ui/userfont.h says. The CRC covers the glyphs too, so they are read here,
 * a little at a time: the font itself is never kept. */
static bool header_ok(const uint8_t *b, uint32_t base)
{
	uint8_t  chunk[32];
	unsigned w, h, bpc, n, at, end;

	if (b[0] != 'F' || b[1] != 'N' || b[2] != 'T' || b[3] != '1')
		return false;
	w = b[4];
	h = b[5];
	if (w < 1 || w > 15 || h < 1 || h > 14)
		return false;
	if ((b[6] | b[7] << 8) != UFONT_FIRST || (b[8] | b[9] << 8) != UFONT_COUNT)
		return false;
	bpc = (h + 7u) / 8u;
	if (b[10] != bpc || UFONT_HEADER + w * bpc * UFONT_COUNT > UFONT_SLOT_SIZE)
		return false;
	/* the name: printable, then a zero and only zeros */
	for (n = 0; n < UFONT_NAME_LEN && b[14 + n]; n++)
		if (b[14 + n] < 0x20 || b[14 + n] > 0x7E)
			return false;
	if (n == UFONT_NAME_LEN)
		return false;
	for (; n < UFONT_NAME_LEN; n++)
		if (b[14 + n])
			return false;

	end = UFONT_HEADER + w * bpc * UFONT_COUNT;
	uint16_t crc = crc16(0, b, 30);
	for (at = UFONT_HEADER; at < end; at += sizeof chunk) {
		n = end - at < sizeof chunk ? end - at : (unsigned)sizeof chunk;
		EXTFLASH_Read(base + at, chunk, n);
		crc = crc16(crc, chunk, n);
	}
	return crc == (uint16_t)(b[30] | b[31] << 8);
}

static void name_of(const uint8_t *b, char name[17])
{
	unsigned n = 0;

	for (; n < UFONT_NAME_LEN && b[14 + n]; n++)
		name[n] = (char)b[14 + n];
	name[n] = 0;
}

bool UFONT_SlotInfo(unsigned slot, char name[17], uint8_t *w, uint8_t *h)
{
	uint8_t b[UFONT_HEADER];

	if (slot < 1 || slot > UFONT_SLOTS)
		return false;
	EXTFLASH_Read(slot_base(slot), b, sizeof b);
	if (!header_ok(b, slot_base(slot)))
		return false;
	if (name)
		name_of(b, name);
	if (w)
		*w = b[4];
	if (h)
		*h = b[5];
	return true;
}

bool UFONT_Reload(void)
{
#if CHANNEL_NAMES16
	s_revision++;
#endif
	unsigned slot = THEME_FontGet();

	if (slot < 1 || slot > UFONT_SLOTS) {
		s_hdr[0] = 0;
		return false;
	}
	EXTFLASH_Read(slot_base(slot), s_hdr, sizeof s_hdr);
	if (header_ok(s_hdr, slot_base(slot)))
		return true;
	s_hdr[0] = 0;
	return false;
}

void UFONT_Init(void)
{
	(void)UFONT_Reload();
}

bool UFONT_SysReload(void)
{
	unsigned slot = THEME_SysFontGet();
	char     name[17];
	uint8_t  w, h;

	s_sys_slot = 0;
	if (slot < 1 || slot > UFONT_SLOTS)
		return false;
	/* the slot's own check (magic, size, CRC), then the cell a menu row has: 6 x 8 */
	if (!UFONT_SlotInfo(slot, name, &w, &h) || w > UFONT_SYS_W || h > UFONT_SYS_H)
		return false;
	EXTFLASH_Read(slot_base(slot) + UFONT_HEADER, s_sys, (uint32_t)w * UFONT_COUNT);
	s_sys_slot = (uint8_t)slot;
	s_sys_w = w;
	s_sys_h = h;
	return true;
}

void UFONT_SysInit(void)
{
	(void)UFONT_SysReload();
}

bool UFONT_SysReady(void)
{
	return s_sys_slot != 0;
}

uint8_t UFONT_SysWidth(void)
{
	return s_sys_slot ? s_sys_w : 0;
}

uint8_t UFONT_SysHeight(void)
{
	return s_sys_slot ? s_sys_h : 0;
}

const uint8_t *UFONT_SysGlyph(unsigned c, uint8_t *w, uint8_t *h)
{
	if (!s_sys_slot)
		return 0;
	if (c >= 'a' && c <= 'z')
		c -= 'a' - 'A';
	if (c < UFONT_FIRST || c >= UFONT_FIRST + UFONT_COUNT)
		c = '?';
	if (w)
		*w = s_sys_w;
	if (h)
		*h = s_sys_h;
	return s_sys + (c - UFONT_FIRST) * s_sys_w;
}

bool UFONT_Ready(void)
{
	return s_hdr[0] == 'F';
}

uint8_t UFONT_Width(void)
{
	return UFONT_Ready() ? s_hdr[4] : 0;
}

uint8_t UFONT_Height(void)
{
	return UFONT_Ready() ? s_hdr[5] : 0;
}

uint8_t UFONT_Print(const char *s, uint8_t x, uint8_t y, uint16_t fg, uint16_t bg, uint8_t max_chars)
{
	uint8_t  glyph[15 * 2];
	unsigned w = s_hdr[4], h = s_hdr[5], bpc = s_hdr[10];
	uint32_t at;

	if (!UFONT_Ready())
		return x;
	at = slot_base(THEME_FontGet()) + UFONT_HEADER;
	while (*s && max_chars--) {
		unsigned c = (unsigned char)FONT_Plain(FONT_Next(&s));   /* no accents in a font of one's own */

		if (x + w > LCD_WIDTH || y + h > LCD_HEIGHT)
			break;
		EXTFLASH_Read(at + (c - UFONT_FIRST) * w * bpc, glyph, w * bpc);
#if MON_ENABLE
		MON_Char((char)c, x, y, 1);      /* what the screen says, for the PC (!screen) */
#endif
		ST7735S_SetWindow(x, y, (uint8_t)w, (uint8_t)h);
		for (unsigned row = 0; row < h; row++)
			for (unsigned col = 0; col < w; col++)
				ST7735S_PushPixel((glyph[col * bpc + row / 8u] >> (row % 8u)) & 1u ? fg : bg);
		ST7735S_End();
		x = (uint8_t)(x + w);
	}
	return x;
}

uint8_t UFONT_PrintWindow(const char *s, uint8_t x, uint8_t y, uint8_t width, unsigned offset,
                          uint16_t fg, uint16_t bg)
{
	uint8_t glyph[15 * 2];
	if (!UFONT_Ready() || x >= LCD_WIDTH || y >= LCD_HEIGHT) return x;
	unsigned w = s_hdr[4], h = s_hdr[5], bpc = s_hdr[10];
	if (y + h > LCD_HEIGHT) return x;
	unsigned end = x + width;
	if (end > LCD_WIDTH) end = LCD_WIDTH;
	while (*s && offset >= w) { (void)FONT_Next(&s); offset -= w; }
	uint32_t at = slot_base(THEME_FontGet()) + UFONT_HEADER;
	while (*s && x < end) {
		unsigned c = (unsigned char)FONT_Plain(FONT_Next(&s));
		unsigned n = w - offset;
		if (n > end - x) n = end - x;
		EXTFLASH_Read(at + (c - UFONT_FIRST) * w * bpc, glyph, w * bpc);
#if MON_ENABLE
		MON_Char((char)c, x, y, 1);
#endif
		ST7735S_SetWindow(x, y, (uint8_t)n, (uint8_t)h);
		for (unsigned row = 0; row < h; row++)
			for (unsigned col = offset; col < offset + n; col++)
				ST7735S_PushPixel((glyph[col * bpc + row / 8u] >> (row % 8u)) & 1u ? fg : bg);
		ST7735S_End();
		x = (uint8_t)(x + n);
		offset = 0;
	}
	return x;
}
