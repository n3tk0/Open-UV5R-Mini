/* Open-UV5R-Mini: the radio's menu for an app (SYS_FEATURE_MENU), for a launcher with a menu of its own
 * (docs/HOME-APPS.md). The settings are the ones the web page's settings tab changes (app/remset.h): one way to
 * list and write them. The scan is the main screen's. */
#ifndef APP_MENU_H
#define APP_MENU_H

#include <stdbool.h>
#include <stdint.h>

/* A setting. KIND: SETK_LIST (a choices, b the one set, -1 none; put its number), SETK_TEXT, SETK_NUM, SETK_DEC,
 * SETK_STEP (put "+" or "-"). */
enum { SETK_LIST, SETK_TEXT, SETK_NUM, SETK_DEC, SETK_STEP };
typedef struct {
	const char *name, *value;
	uint8_t     kind;
	int         a, b;
	char        buf[32];                 /* for value */
} SetRow_t;

#define MENU_FEATURE_REV 2u

typedef struct {
	uint16_t size, rev;
	int         (*sections)(void);
	int         (*row)(int sec, int r);                      /* the id of its r-th setting; -1 after the last */
	bool        (*get)(int id, SetRow_t *o);                 /* false: not in this radio */
	const char *(*option)(int id, int k, char b[24]);        /* the k-th choice of a list setting */
	/* 0, or why not. REGION, TX LOCK and HOME APP are refused: those stay with whoever holds the radio. */
	const char *(*put)(int id, const char *v);
	/* The main screen's scan on the selected side: 1 up, -1 down (started, or turned and off a signal it stopped
	 * on), 0 stop. It ends when the app closes. */
	void        (*scan)(int dir);
	int         (*scanning)(void);                           /* 0 no, 1 scanning, 2 stopped on a signal */
	bool        (*is_home)(void);                            /* the open app is the home app */
	/* The key lock (* held does the same): 1 lock, 0 unlock, -1 only read. -> whether it is on. While it is, only
	 * PTT and * held reach anything. */
	int         (*keylock)(int set);
	/* The squelch open for as long as the key that was just pressed stays down. Call it from the key handler. */
	void        (*monitor)(void);
	/* Take the person into the radio's own menu: the section by its name ("APPS", "CHANNEL", "SYSTEM", ...) and, in it,
	 * the row of a setting id from row(), or -1 for the first row. Then return APPS_EXIT from the key handler: the
	 * app closes and the menu opens there; leaving the menu goes on as from any menu (back to the home app, for a home
	 * app). Not to REGION, TX LOCK or HOME APP. false: nothing is done. */
	bool        (*open)(const char *section, int id);
	/* Revision 2: the DTMF heard on receive, as the main screen's bottom line shows it (up to 16 characters: 0-9, A-D,
	 * *, #), "" once the stock hang time has passed (setting 0x39: min(n, 7) + 3 s) or before any. A PTT-ID heard,
	 * for instance; LOCKEE shows it. */
	const char *(*dtmf)(void);
} MenuFeature_t;

const char *APP_MenuPut(int id, const char *v);
void        APP_Scan(int dir);
int         APP_Scanning(void);
bool        APP_IsHome(void);
int         APP_KeyLock(int set);
void        APP_Monitor(void);
bool        APP_MenuOpen(const char *section, int id);
const char *APP_Dtmf(void);

#endif
