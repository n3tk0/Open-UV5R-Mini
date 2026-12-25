/* Original UI+ glyphs and a built-in channel-name renderer. */
#include "ui/font9x12.h"
#include "ui/font.h"
#include "driver/st7735s.h"
#include "app/monitor.h"
#include "ui/font9x12.inc"

void UI_PrintWindow9x12(const char *str, uint8_t x, uint8_t y, uint8_t width, unsigned offset,
                      uint16_t fg, uint16_t bg)
{
	if (!width || x >= LCD_WIDTH || y + UI_FONT9X12_HEIGHT > LCD_HEIGHT)
		return;
	if (x + width > LCD_WIDTH)
		width = LCD_WIDTH - x;
	unsigned len = FONT_Length(str), first = offset / 9u;
	unsigned char cells[LCD_WIDTH / 9u + 2u];   /* the characters in the window */
	const char *s = str;
	for (unsigned i = 0; i < first && *s; i++)
		(void)FONT_Next(&s);
	for (unsigned i = 0; i < sizeof cells; i++)
		cells[i] = *s ? FONT_Next(&s) : ' ';
#if MON_ENABLE
	MON_Clear(x, y, width, UI_FONT9X12_HEIGHT);
	/* Only complete glyphs belong in the monitor's coarser text shadow. */
	for (unsigned i = (offset + 8u) / 9u; i < len && (i + 1u) * 9u <= offset + width; i++)
		MON_Char(FONT_Plain(cells[i - first]), x + i * 9u - offset, y, 1);
#endif
	ST7735S_SetWindow(x, y, width, UI_FONT9X12_HEIGHT);
	for (unsigned row = 0; row < UI_FONT9X12_HEIGHT; row++)
		for (unsigned col = 0; col < width; col++) {
			unsigned pos = offset + col, cell = pos / 9u, bit = pos % 9u;
			unsigned char c = cell < len ? cells[cell - first] : ' ';
			ST7735S_PushPixel(row < 11u && bit < 8u && (font9x12[FONT_Index(c)][row] & (0x80u >> bit)) ? fg : bg);
		}
	ST7735S_End();
}
