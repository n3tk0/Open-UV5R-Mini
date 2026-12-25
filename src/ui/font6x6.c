/* Original UI+ compact text. Built-in supporting font; no static RAM. */
#include "ui/font6x6.h"
#include "ui/font.h"
#include "driver/st7735s.h"
#include "app/monitor.h"
#include "ui/font6x6.inc"

uint8_t UI_PrintString6x6(const char *str, uint8_t x, uint8_t y, uint16_t fg, uint16_t bg)
{
	if (y + UI_FONT6X6_HEIGHT > LCD_HEIGHT)
		return x;
	while (*str && x + UI_FONT6X6_WIDTH <= LCD_WIDTH) {
		unsigned char c = FONT_Next(&str);
#if MON_ENABLE
		/* The monitor's 6px columns still match; its 8px shadow height is safe in these spaced rows. */
		MON_Char(FONT_Plain(c), x, y, 1);
#endif
		ST7735S_SetWindow(x, y, UI_FONT6X6_WIDTH, UI_FONT6X6_HEIGHT);
		for (unsigned row = 0; row < UI_FONT6X6_HEIGHT; row++)
			for (unsigned col = 0; col < UI_FONT6X6_WIDTH; col++)
				ST7735S_PushPixel(row < 5 && col < 5 && (font6x6[FONT_Index(c)][row] & (0x10u >> col)) ? fg : bg);
		ST7735S_End();
		x += UI_FONT6X6_WIDTH;
	}
	return x;
}

uint8_t UI_PrintBadge6x6(const char *str, uint8_t x, uint8_t y, uint16_t fg, uint16_t fill, uint16_t around)
{
	unsigned n = 0;
	if (y + 7u > LCD_HEIGHT)
		return x;
	n = FONT_Length(str);
	if (x + n * UI_FONT6X6_WIDTH + 3u > LCD_WIDTH)
		return x;
	if (!n)
		return x;
	uint8_t w = (uint8_t)(n * UI_FONT6X6_WIDTH + 3u);
	ST7735S_FillRect(x, y, w, 7, fill);
	UI_PrintString6x6(str, (uint8_t)(x + 2u), (uint8_t)(y + 1u), fg, fill);
	ST7735S_FillRect(x, y, 1, 1, around);
	ST7735S_FillRect((uint8_t)(x + w - 1u), y, 1, 1, around);
	ST7735S_FillRect(x, (uint8_t)(y + 6u), 1, 1, around);
	ST7735S_FillRect((uint8_t)(x + w - 1u), (uint8_t)(y + 6u), 1, 1, around);
	return (uint8_t)(x + w);
}
