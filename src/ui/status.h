/* Open-UV5R-Mini: the top bar every screen shares (Sean, 2026-11-27: "all apps should have a fairly similar display,
 * battery in the top right, function indicator to the left").
 *
 *   x 1-9      F, when the function key (#) is on; else an envelope (a message in an app in the background) or Bluetooth's sign
 *   x 12-      the screen's title
 *   ... -99    the screen's own short text, right-aligned, cut if it would run into the title
 *   x 101-127  the battery: the icon with its bars, or "84%" / "4.1V", as chosen in the menu; or a running timer's time
 *
 * A call heard while an app is open takes the whole bar over (Sean, 2026-11-29): green, "A: NAME" or "B: 462.6875", its
 * strength in bars at the right, nothing else; red while answering it. The screen's own bar is kept and drawn again
 * when `call` is empty.
 *
 * The app fills gUiStatus each tick. UI_TitleBar draws the whole bar; UI_StatusRefresh draws again only the F and
 * battery that changed since, and only while a bar drawn by UI_TitleBar is on screen (UI_StatusHide forgets it,
 * for screens with no bar). The main screen draws its own bar with UI_DrawFKey and UI_DrawBattery. */
#ifndef UI_STATUS_H
#define UI_STATUS_H

#include <stdbool.h>
#include <stdint.h>

enum { UI_F_NONE, UI_F_KEY, UI_F_NEWS, UI_F_BT, UI_F_BT_WAITS, UI_F_PHONES, UI_F_PHONES_WAITS };   /* F on; a message; Bluetooth linked, on */

typedef struct {
	uint8_t fkey;                    /* the place on the left: UI_F_ */
#define UI_CHARGING 8                /* with the bars */
	int8_t  battery;                 /* 0..4 bars, -1 unknown */
	bool    battery_low, battery_hide;   /* hide: the blink when low */
	char    battery_text[6];         /* "84%", "4.1V" or a timer's "12:34" instead of the icon; "" = the icon */
	uint16_t timer;                  /* 0, or battery_text is a timer's time, in this colour */
	char    call[17];                /* a call over the bar; "" = none */
	int8_t  call_bars;               /* its strength, 0..UI_CALL_BARS */
	bool    call_tx;                 /* answering it */
	bool    locked;                  /* the key lock: a padlock left of the battery */
} UiStatus_t;

extern UiStatus_t gUiStatus;

#define UI_CALL_BARS    7
#define UI_BAR_H        11u
#define UI_BAR_RIGHT_END 99u             /* a screen's right text ends before this */

void UI_TitleBar(const char *title, const char *right);
void UI_TitleRight(const char *right, uint16_t color);   /* the right text again, the rest left as it is */
void UI_StatusRefresh(void);
void UI_StatusHide(void);

void UI_DrawFKey(uint8_t what);
void UI_DrawBattery(const UiStatus_t *s);

#endif
