/* Open-UV5R-Mini: the apps (MENU -> APPS), after the ones in F4HWN's UV-K5 firmware. Each is its own file and its own
 * switch in features.mk (Sean, 2026-11-24: every app can be left out of the build):
 *
 *   ENABLE_APP_SPECTRUM  app/spectrum.c  the band around the VFO frequency, from the BK4819's RSSI
 *   ENABLE_APP_METER     app/meter.c     signal meter for fox hunting: level, S-units, peak, history, tick sound
 *   ENABLE_APP_CHANNELS  app/chbook.c    the channel list with names; MENU picks one
 *   ENABLE_APP_SYSINFO   app/sysinfo.c   battery, calibration, flash, channels, TX lock, uptime, build (opened
 *                                        from MENU -> ABOUT with 1, not listed under APPS)
 *   ENABLE_APP_APRS      app/aprs.c      APRS: heard stations, our position beacon
 *   ENABLE_APP_SUBGHZ    app/subghz.c    315/433 MHz remote controls, receive only
 *   ENABLE_APP_SNAKE     app/snake.c     a snake game
 *   ENABLE_APP_WATERFALL app/waterfall.c   WATERFALL: the band over time as colours, around the VFO
 *   ENABLE_APP_FREQLIST  app/freqlist.c    FREQ LIST: well-known frequencies, MENU tunes the VFO there
 *   ENABLE_APP_MARINE    app/marine.c      MARINE: the VHF marine channels, receive only
 *   ENABLE_APP_TIMER     app/timer.c       TIMER: stopwatch and countdown
 *   ENABLE_APP_HAMREF    app/hamref.c      HAM REF: phonetic alphabet, Q codes, RST and Morse to look up
 *   ENABLE_APP_MORSE     app/morseapp.c  Morse: read what is heard, send typed text, practice
 *   ENABLE_APP_FM        app/fmradio.c   FM broadcast radio (needs JieLi's libraries, features.mk)
 *   ENABLE_APP_BTSCAN    app/btscan.c    BLE devices nearby (needs a Bluetooth backend that scans; bt/bt.h)
 *   ENABLE_APP_BTINFO    app/btinfo.c    what the Bluetooth backend can do, the radio's BT address, BTIF
 *   ENABLE_APP_BTBEACON  app/btbeacon.c  the radio's own BLE beacon: name, iBeacon or Eddystone URL
 *   ENABLE_APP_TEXT      app/text.c      text messages (5RM and UV-K5 packets)
 *   ENABLE_APP_FINDHUB   app/findhub.c   a tracker in Google's Find Hub network, also in the background
 *   ENABLE_APP_BTSERIAL  app/btserial.c  a terminal on the Bluetooth serial link
 *   ENABLE_APP_BTCHIRP   app/btchirp.c   CHIRP programming over the Bluetooth serial link
 *
 * app.c opens an app from the menu (or an = key action), hands it every key and calls its tick every APP_TICK_MS
 * while it is open. PTT closes it first. Drawing goes through ui/screen_apps.c (or the menu screen). */
#ifndef APP_APPS_H
#define APP_APPS_H

#include <stdbool.h>
#include <stdint.h>
#include "driver/keyboard.h"
#include "radio/radio.h"

#ifndef APP_SPECTRUM_ENABLE
#define APP_SPECTRUM_ENABLE 1
#endif
#ifndef APP_METER_ENABLE
#define APP_METER_ENABLE 1
#endif
#ifndef APP_CHANNELS_ENABLE
#define APP_CHANNELS_ENABLE 1
#endif
#ifndef APP_SYSINFO_ENABLE
#define APP_SYSINFO_ENABLE 1
#endif
#ifndef APP_SNAKE_ENABLE
#define APP_SNAKE_ENABLE 1
#endif
#ifndef APP_APRS_ENABLE
#define APP_APRS_ENABLE 1
#endif
#ifndef APP_SUBGHZ_ENABLE
#define APP_SUBGHZ_ENABLE 1
#endif
#ifndef APP_MORSE_ENABLE
#define APP_MORSE_ENABLE 1
#endif
#ifndef APP_FCOPY_ENABLE
#define APP_FCOPY_ENABLE 1
#endif
#ifndef APP_WEATHER_ENABLE
#define APP_WEATHER_ENABLE 1
#endif
#ifndef APP_HEARD_ENABLE
#define APP_HEARD_ENABLE 1
#endif
#ifndef APP_WATERFALL_ENABLE
#define APP_WATERFALL_ENABLE 1
#endif
#ifndef APP_FREQLIST_ENABLE
#define APP_FREQLIST_ENABLE 1
#endif
#ifndef APP_MARINE_ENABLE
#define APP_MARINE_ENABLE 1
#endif
#ifndef APP_TIMER_ENABLE
#define APP_TIMER_ENABLE 1
#endif
#ifndef APP_HAMREF_ENABLE
#define APP_HAMREF_ENABLE 1
#endif
#ifndef APP_BTSCAN_ENABLE
#define APP_BTSCAN_ENABLE 1
#endif
#ifndef APP_BTINFO_ENABLE
#define APP_BTINFO_ENABLE 1
#endif
#ifndef APP_BTBEACON_ENABLE
#define APP_BTBEACON_ENABLE 1
#endif
#ifndef APP_FINDHUB_ENABLE
#define APP_FINDHUB_ENABLE 1
#endif
#ifndef APP_TEXT_ENABLE
#define APP_TEXT_ENABLE 1
#endif
#ifndef APP_BTSERIAL_ENABLE
#define APP_BTSERIAL_ENABLE 1
#endif
#ifndef APP_BTCHIRP_ENABLE
#define APP_BTCHIRP_ENABLE 1
#endif
#ifndef APP_FM_ENABLE
#define APP_FM_ENABLE 0
#endif

typedef enum {
	APPS_STAY = 0,                       /* still open */
	APPS_EXIT,                           /* back to the menu */
	APPS_TUNE,                           /* back to the main screen, the VFO tuned to gAppsTune */
	APPS_CHANNEL,                        /* back to the main screen on channel gAppsChannel (0-based) */
	APPS_RELOAD,                         /* stay open; the channels and settings changed (BT CHIRP): load them again */
} AppsResult_t;

typedef struct {
	const char  *name;                   /* the menu row */
	void         (*enter)(void);
	AppsResult_t (*key)(KEY_Code_t k);   /* a key press */
	AppsResult_t (*tick)(bool full);     /* every APP_TICK_MS; full = draw everything */
	void         (*leave)(void);
	bool         ptt_tunes;              /* PTT transmits on gAppsTune (the spectrum's centre), on the selected side */
	bool         ptt_stays;              /* PTT transmits on the selected side and the app stays open */
	const char  *help;                   /* the key help page (lamp held): lines of up to 21 characters, "\n" between */
	bool         (*busy)(void);          /* 0, or: in the middle of something, so dual watch waits (MORSE); FIND HUB: its
	                                      * background tick */
} AppDef_t;

/* app.c's services for the apps: the selected side, changed as the main screen's keys would (channel mode with the
 * channel's tones and shift, or the VFO), so PTT transmits on what the app shows */
bool        APP_ChannelMode(void);
int         APP_Channel(void);              /* 0-based, -1 in VFO mode */
const char *APP_ChannelName(void);          /* "" if none */
uint32_t    APP_FmKhz(void);                /* the FM radio's saved station, kHz; 0 = none */
uint8_t     APP_FmVolume(void);             /* its saved volume 0-15; above 15 = none */
void        APP_SetFm(uint32_t khz, uint8_t vol);   /* saved once it stays the same a few seconds */
void        APP_AprsConf(uint8_t out[10]);   /* the APRS settings, packed (radio/aprs.h) */
void        APP_SetAprsConf(const uint8_t in[10]);
void        APP_HoldSaves(bool on);         /* the app has the VFO on its own frequency: don't save it meanwhile */
void        APP_SetChannelMode(bool mr);
void        APP_Step(int dir);              /* next / previous channel, or one frequency step */
bool        APP_TuneChannel(int n);         /* false: an empty slot */
bool        APP_TuneFreq(uint32_t f);       /* VFO mode; false: outside 18-660 and 840-1300 MHz */
const char *APP_TxRefused(void);            /* why the last PTT was refused, or 0 */
/* APP_TX_CABLE: a cable session is there (the serial guard confirms bytes that are more than isolated contact noise).
 * APP_TX_SERIAL: bytes just came in and are not yet qualified, so an app waits them out (app/serialguard.h). */
typedef enum { APP_TX_OK = 0, APP_TX_UPDATING, APP_TX_BUSY, APP_TX_BATTERY, APP_TX_LOCK, APP_TX_CABLE,
               APP_TX_SERIAL } AppTxRefusal_t;
AppTxRefusal_t APP_TxRefusal(void);        /* why an app may not key the radio now (app/rf.c asks) */
char        APP_Side(void);                 /* the selected side, 'A' or 'B' */
const Vfo_t *APP_Vfo(void);                 /* its VFO (gVfo is the other side's while dual watch looks there) */
void        APP_OwnSide(void);              /* back on the selected side: before an app transmits by itself */
bool        APP_CopySave(uint32_t f, uint16_t tone, int ch);   /* FREQ COPY: into the VFO (ch -1) or channel ch */

/* receptions of half a second and more, newest first (HEARD) */
#define HEARD_MAX 7
typedef struct {
	uint32_t freq, end, len_ms;             /* 10 Hz; gAppsUptimeMs when it ended; how long */
	int16_t  ch;                            /* 0-based, -1 = a frequency */
	uint8_t  side;                          /* 0 A, 1 B */
} Reception_t;
bool        APP_Heard(int i, Reception_t *h);   /* false: no such one */
void        APP_HeardClear(void);

/* TIMER's two clocks, handed to the system at every change so they go on and show in the top bar with the app closed:
 * which 0 = stopwatch, 1 = countdown. Running (on) since `from` (gAppsUptimeMs), `sum` ms before that; the countdown is
 * `total` ms long and starts again by itself if `again`. The system beeps at its end. */
typedef struct {
	uint32_t from, sum, total;
	uint8_t  on, again;
} AppTimer_t;
/* From a mode (gAppMode): a line on the main screen's bottom for 8 s, as other radios show an APRS station or who talks; 21
 * characters, in capitals. The same for every mode: what was heard, short ("TG 1201 FROM 4417", "W1AW-9 12.3MI NE"). */
void APP_ModeSay(const char *text, uint16_t color);
void APP_Notify(void);                   /* an app has news: the screen on, the green LED three times fast, and the envelope in the top bar
                                          * until it is opened, if it runs in the background */
/* From an app's leave(): it goes on in the background. tick(true) each tick, tick(false) when Bluetooth or the scratch RAM is needed by
 * others: let go of it. Up to 256 bytes of RAM are kept aside; nothing that interrupts use may be there (gBtRaw.own). An app with more keeps its
 * RAM where it is, and ends (tick(false)) when an app that uses the same RAM opens. One that is to stay running has
 * #define APP_RESIDENT 1: its RAM is its own (module/map.h MAP_RES_RAM, a system with classic Bluetooth), up to 12 KB,
 * and no other app opening ends it. It must not take the scratch RAM, which the others use. Opened again: enter(), with the RAM as it
 * was. false: it can't */
bool APP_Background(void (*tick)(bool run));
/* The open app and power-on: set 1 = start me in the background then (one app at a time), 0 = no longer, -1 = only ask.
 * Returns bit 0: that is set for this app; bit 1: this enter() is that start, with no screen: connect, then leave. The
 * system calls enter() and leave(); an app that wants to go on calls APP_Background in leave(), as always. */
int  APP_AtBoot(int set);
void APP_BackgroundEnd(void);            /* the system: the scratch RAM or the app itself goes */
const AppDef_t *APP_BackgroundDef(void); /* the system: the app going on in the background, or 0 */
void APP_Evicted(const AppDef_t *a);     /* the system: the run slot (module/shelf.h) is about to be written, and it is in there */
/* DTMF D, three digits, D, heard on the main screen opens the ptt_stays app whose name makes those digits (app.c app_code; textcore.c sends it) */
void        APP_TimerSet(uint8_t which, const AppTimer_t *t);
bool        APP_TimerGet(uint8_t which, AppTimer_t *t);   /* the clocks as the system has them; an app opened again adopts them */

/* Set by app.c for the apps to read */
extern bool     gAppsFlashOk;            /* the external flash answered (channels can be read) */
extern uint32_t gAppsUptimeMs;           /* since power-on */
/* Set by an app before it returns APPS_TUNE / APPS_CHANNEL (and kept current by a ptt_tunes app) */
extern uint32_t gAppsTune;
/* While an app that offers a mode (MOD_F_MODE) is entered as that mode: the main screen's frequency (10 Hz); else 0. Its enter()
 * then readies the mode and its leave() calls APP_Background; tick(false) ends the mode. Its RAM stays in place meanwhile (the
 * main screen has no app), so interrupts may use it, and it ends before any app opens. */
extern uint32_t gAppMode;
extern uint32_t gAppModeIdx;             /* ... and which of its modes (0 the first; #define APP_MODES "A,B" names them) */
extern int      gAppsChannel;

#if APP_SPECTRUM_ENABLE
extern const AppDef_t APP_SPECTRUM;
#endif
#if APP_METER_ENABLE
extern const AppDef_t APP_METER;
#endif
#if APP_CHANNELS_ENABLE
extern const AppDef_t APP_CHANNELS;
#endif
#if APP_SYSINFO_ENABLE
extern const AppDef_t APP_SYSINFO;
#endif
/* features.mk ENABLE_DEBUGGING: bring-up aids (FM debug lines, cable monitor, cable log); crash readouts stay */
#ifndef DEBUGGING
#define DEBUGGING 0
#endif
/* with DEBUGGING built in, MENU -> ABOUT switches it on and off while the radio runs (kept with the settings; on until first set) */
extern bool gDebug;
#define DEBUG_ON (DEBUGGING && gDebug)
#if APP_FM_ENABLE
extern const AppDef_t APP_FM;
/* Development: power on straight into the FM radio (receiver started), with the cable monitor waiting for the PC
 * (platform/jl_sdk/fmrx.c), so the FM bring-up needs no key presses; a crash restarts the radio into it again. */
#ifndef FM_DEV_AUTOSTART
#define FM_DEV_AUTOSTART 0
#endif
#endif
#if APP_APRS_ENABLE
extern const AppDef_t APP_APRS;
#endif
#if APP_SUBGHZ_ENABLE
extern const AppDef_t APP_SUBGHZ;
#endif
#if APP_MORSE_ENABLE
extern const AppDef_t APP_MORSE;
#endif
#if APP_FCOPY_ENABLE
extern const AppDef_t APP_FCOPY;
#endif
#if APP_WEATHER_ENABLE
extern const AppDef_t APP_WEATHER;
#endif
#if APP_HEARD_ENABLE
extern const AppDef_t APP_HEARD;
#endif
#if APP_SNAKE_ENABLE
extern const AppDef_t APP_SNAKE;
#endif
#if APP_WATERFALL_ENABLE
extern const AppDef_t APP_WATERFALL;
#endif
#if APP_FREQLIST_ENABLE
extern const AppDef_t APP_FREQLIST;
#endif
#if APP_MARINE_ENABLE
extern const AppDef_t APP_MARINE;
#endif
#if APP_TIMER_ENABLE
extern const AppDef_t APP_TIMER;
#endif
#if APP_HAMREF_ENABLE
extern const AppDef_t APP_HAMREF;
#endif
#if APP_BTSCAN_ENABLE
extern const AppDef_t APP_BTSCAN;
#endif
#if APP_BTINFO_ENABLE
extern const AppDef_t APP_BTINFO;
#endif
#if APP_BTBEACON_ENABLE
extern const AppDef_t APP_BTBEACON;
#endif
#define FINDHUB_LEN 64u
extern uint32_t gFindHub[FINDHUB_LEN / 4u];   /* FIND HUB's own, kept while the radio is on (it runs in the background) */
#if APP_FINDHUB_ENABLE
extern const AppDef_t APP_FINDHUB;
#endif
#if APP_TEXT_ENABLE
extern const AppDef_t APP_TEXT;
#endif
#if APP_BTSERIAL_ENABLE
extern const AppDef_t APP_BTSERIAL;
#endif
#if APP_BTCHIRP_ENABLE
extern const AppDef_t APP_BTCHIRP;
#endif

/* "145.520" (MHz, 3 decimals) from 10 Hz units; returns the end */
char *APPS_FormatMhz(char *b, uint32_t f);
/* decimal, no padding, a '-' for negatives; returns the end */
char *APPS_PutInt(char *b, int v);

#endif
