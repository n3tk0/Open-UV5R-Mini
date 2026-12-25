/* Open-UV5R-Mini: the radio application: main screen, frequency entry, menu, PTT.
 *
 * Laid out the way the UV-K5 open firmware splits a radio (a radio core in radio/radio.c, screens drawn from state,
 * keys turned into actions), written fresh for this radio. Not tried on a radio yet. The cable update mode is kept:
 * PTT-A + '=' at power-on, as stock (update/update_radio.c).
 */
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "app/app.h"
#include "app/bcast.h"
#include "driver/crash.h"
#include "app/battery.h"
#include "app/flat.h"
#include "app/apps.h"
#include "app/appdata.h"
#include "app/input.h"
#include "app/io.h"
#include "app/light.h"
#include "app/rf.h"
#include "app/serial.h"
#include "app/serialguard.h"
#include "app/apptx.h"
#include "app/scratch.h"
#include "app/tot.h"
#include "store/calib.h"
#include "store/channels.h"
#include "store/zones.h"
#include "app/keys.h"
#include "app/launch.h"
#include "app/home.h"
#include "app/menu.h"
#include "app/memory.h"
#include "app/zone.h"
#if KEYTEST_ENABLE
#include "app/keytest.h"
#endif
#include "app/monitor.h"
#include "app/audiolink.h"
#include "app/remset.h"
/* The APRS app's settings on the Remote page: in the system, shown when the app is installed (it is in the apps repo since
 * 1.0.18; Sean, 2026-12-03: "we absolutely need app settings in the remote") */
#define APRS_SETTINGS 1
#if MON_ENABLE && APRS_SETTINGS
#include "radio/aprsconf.h"
#endif
#include "driver/uart.h"
#include "app/program.h"
#include "app/version.h"
#include "radio/radio.h"
#include "radio/dualwatch.h"
#include "radio/dtmfseq.h"
#include "radio/morse.h"
#include "radio/scan.h"
#include "radio/scanskip.h"
#include "radio/vox.h"
#include "store/settings.h"
#include "radio/tones.h"
#include "radio/txlock.h"
#include "update/update.h"
#include "app/updater.h"
#include "app/taskman.h"
#include "module/loader.h"
#include "module/shelf.h"
#include "board.h"
#include "bt/bt.h"
#if BT_LE_ENABLE
#include "platform/jl_sdk/bt_le.h"
#endif
#include "driver/adc.h"
#include "driver/bk4819.h"
#include "driver/extflash.h"
#include "store/name.h"
#include "ui/userfont.h"
#include "driver/gpio.h"
#include "driver/io.h"
#include "driver/irq.h"
#include "driver/keyboard.h"
#include "driver/st7735s.h"
#include "driver/backlight.h"
#include "driver/system.h"
#include "driver/wire.h"
#include "driver/uart.h"
#include "ui/helper.h"
#include "ui/textentry.h"
#include "ui/screen_main.h"
#include "ui/screen_help.h"
#include "ui/screen_menu.h"
#include "ui/theme.h"
#include "ui/status.h"
#if APP_FM_ENABLE
#include "platform/jl_sdk/fmrx.h"
#endif
#if APP_FMTX_ENABLE
#include "platform/jl_sdk/fmtx.h"
#define POWER_SWITCH_OFF() (FMTX_IsOpen() ? FMTX_PowerSense() : GPIO_CheckBit(PIN_POWER_SENSE))
#else
#define POWER_SWITCH_OFF() GPIO_CheckBit(PIN_POWER_SENSE)
#endif
#if APP_FM_ENABLE
#endif


typedef enum { SCREEN_MAIN, SCREEN_MENU, SCREEN_ABOUT, SCREEN_APP, SCREEN_HELP } Screen_t;

static Screen_t s_screen;
static bool     s_redraw = true;         /* whole screen */

/* Something shown changed. The main screen draws only what differs from what it shows (UI_MainDraw), so it needs no
 * full redraw, which used to wipe the whole screen for a lamp icon or for each dual-watch hop (Sean, 2026-11-27). The
 * menu compares too, but over fewer things (UI_MenuDraw), so it is asked here to draw the whole screen. */
static void changed(void)
{
	if (s_screen != SCREEN_MAIN)
		s_redraw = true;
}
#define LAMP_STROBE_MS 500u          /* strobe half-period: a guess, the stock rate is not read yet */
static uint8_t  s_lamp_mode;             /* 0 off, 1 on, 2 strobe (stock flashlight key) */
static uint16_t s_lamp_ms;
/* The function key (#, as the UV-K5's F; Sean, 2026-11-27): a tap switches F on and off, shown at the left of every
 * top bar. On the main screen F then a key does what holding that key does, and F goes off; in an app F then UP / DOWN
 * stand for # and * (the apps' second pair). F is for one key, then off, on every screen (Sean, 2026-11-27). */
static bool     s_fkey;
static char     s_entry[8];              /* digits typed, MHz then the decimals (up to 5: 10 Hz, "462.5625") */
static uint32_t s_entry_t;               /* gAppsUptimeMs of the last digit: 3 decimals or more finish after a pause */
static uint8_t  s_entry_len;
static uint8_t  s_entry_dot;             /* * typed: how many of them are the MHz; 0: three */
static uint8_t  s_menu_sel, s_menu_edit;
uint16_t gAppTickMs = 10;               /* app/app.h APP_TICK_MS */
static uint16_t s_off_ticks, s_batt_ticks;   /* in ms */
static uint32_t s_light_ms, s_tx_ms;     /* backlight on for, transmitting for */
static uint32_t s_idle_ms;                /* main screen with no key, for auto lock */
static uint32_t s_menu_ms;                /* menu with no key, for the menu time-out */
static bool     s_light_on = true;
static bool     s_mr;                    /* channel mode */
static int      s_ch = -1;               /* channel slot shown, 0-based */
static char     s_ch_name[CHANNEL_NAME_MAX + 1u];
static bool     s_xf_ok;                 /* external flash answered */
static bool     s_ptt_down;
static bool     s_ptt_armed;             /* both PTTs released since power-on before either works */
#if INPUT_ENABLE
static uint32_t s_ptt_filtered;         /* voice debounce state, also used to keep handoffs muted during CW waits */
#endif
static KEY_Code_t s_key_held;           /* the key down now (key_event; defined there) */
static bool s_home_skip, s_home_ask, s_app_scan;
static int8_t  s_go_sec = -1;           /* the menu section an app asked to be taken to, and the row in it */
static uint8_t s_go_row;    /* EXIT held at power-on, or it did not load; "SET AS HOME?" shown */
static uint8_t  s_awake_led;            /* AWAKE LED: 1 blinks the green LED for 50 ms every 5 s while awake (asleep it is the red one, always); saved in bit 6 of EXT_SLEEP */
static bool     s_awake_blink;          /* the blink is lit now: the tick that finds the radio busy puts it out */
static uint8_t  s_mic_on = 1;            /* MIC METER: 1 shows the bar and reads the chip for it, 0 neither; saved in bit 7 of EXT_SLEEP (inverted) */
static uint8_t  s_mic;                   /* the microphone level while transmitting after the gain, in quarter segments (0..48), falling slowly */
static uint32_t s_trx_ms;                /* how long the radio has been transmitting, or receiving with squelch open */
static uint8_t  s_tot_left_s;            /* seconds before the TX time-out ends this transmission, in the last 10 */
static uint8_t  s_am_fix = 1;            /* MENU -> AM FIX (radio.c) */
static uint8_t  s_lock_ptt;              /* the key lock also locks PTT (MENU -> LOCK PTT) */
#define PTT_LOCKED (s_lock_ptt && gStock.raw[SET_KEY_LOCK] && !s_ptt_down)
static bool     s_boot_eq;               /* switched on with = held */
static bool     s_duty_on;               /* the receiver's duty cycle is running (battery save or sleep) */
static uint8_t  s_batt_show;             /* 0 icon, 1 percent, 2 volts; saved in gStock.ext[EXT_BATT] */
static const char *s_note;              /* a message on the bottom line for a few seconds (saving, loading) */
static uint16_t s_note_color;
static uint32_t s_note_ms;

static void note(const char *text, uint16_t color)
{
	s_note = text;
	s_note_color = color;
	s_note_ms = 4000u;
}

/* apps.h: what a mode heard, on the main screen's bottom line for 8 s (as other radios show an APRS station or a talkgroup) */
void APP_ModeSay(const char *text, uint16_t color)
{
	static char t[22];
	unsigned i = 0;

	while (text && text[i] && i < sizeof t - 1u) {
		t[i] = text[i] >= 'a' && text[i] <= 'z' ? (char)(text[i] - 32) : text[i];
		i++;
	}
	t[i] = 0;
	note(t, color);
	s_note_ms = 8000u;
}
static uint16_t s_tail_ms;     /* transmit still on after PTT was let go */
static bool     s_eot;         /* the down code is being sent after PTT was let go */
#if RADIO_ENABLE_TX
/* A transmission that VOX started (vox_tick). In .ram2 (.bss is full), which is not cleared at start-up: APP_Init
 * clears it. */
static bool s_vox_tx __attribute__((section(".ram2.vox")));
#endif

/* PTT-ID: the up (bit 0) or down (bit 1) code if the channel (in VFO mode setting 0x0B) and the ANI block both ask
 * for it (stock 0x01E507B0 / 0x01E508C2: channel byte 13 bit, then the ANI byte 6 bit). Stock does something else when the channel asks and
 * the ANI byte doesn't (a group call path, not followed here). */
/* Which codes a transmission on this side sends: bit 0 the up code, bit 1 the down code. Stock (sub_01E3F9D0) takes a
 * channel's own PTT-ID in channel mode and the menu's only in VFO mode, so the menu setting did nothing on a channel
 * whose PTT-ID was left OFF (every channel of a CPS-written list). Here the menu's applies everywhere, and a channel
 * can add to it. A code needs the ANI block's bit too, and the code itself. */
static uint8_t ptt_id_bits(const Vfo_t *vf, bool mr)
{
	uint8_t mode = (uint8_t)(((mr ? vf->ptt_id : 0u) | gStock.raw[SET_PTT_ID]) & gStock.ani[6] & 3u);

	if (gStock.up_code[0] > 15u)
		mode &= (uint8_t)~1u;
	if (gStock.down_code[0] > 15u)
		mode &= (uint8_t)~2u;
	return mode;
}

static bool ptt_id_start(uint8_t bit)
{
	const uint8_t *codes = bit == 1 ? gStock.up_code : gStock.down_code;

	if (!(ptt_id_bits(&gVfo, s_mr) & bit))
		return false;
	return DTMFSEQ_Start(codes, bit == 1 ? DTMFSEQ_WaitMs(gStock.raw[0x0C]) : 0, DTMFSEQ_TimeMs(gStock.ani[7]),
	                     DTMFSEQ_TimeMs(gStock.ani[8]));
}

/* transmit end, the stock order: roger, tail tone, then 400 ms more (sub_01E4DCC2). The roger plays on radio.c's
 * tick and starts the tail tone itself when it ends; the transmission lasts the roger's time longer. */
static void tx_release(void)
{
	bool roger = gStock.raw[SET_ROGER] && RADIO_Roger(gStock.raw[SET_STE] != 0);

	if (!roger && gStock.raw[SET_STE])
		RADIO_TxTail();
	s_tail_ms = (uint16_t)(RADIO_TX_TAIL_MS + (roger ? 2u * RADIO_ROGER_NOTE_MS : 0u));
}

static void ptt_id_tick(void)
{
	int c = DTMFSEQ_Tick(APP_TICK_MS);

	if (c >= 0)
		RADIO_TxTone((uint8_t)c, (gStock.raw[SET_DTMF_MON] & 2u) != 0);
	else if (c == DTMFSEQ_GAP)
		RADIO_TxToneSilence();
	else if (c == DTMFSEQ_DONE) {
		RADIO_TxToneOff();
		if (s_eot) {
			s_eot = false;
			tx_release();
		}
	}
}

/* The two sides, A and B, as stock has them. gVfo, s_mr, s_ch and s_ch_name are the active side's working copy;
 * s_side[] holds both and is brought up to date before the other side is tuned. */
typedef struct {
	Vfo_t vfo;
	bool  mr;
	int   ch;
	char  name[CHANNEL_NAME_MAX + 1u];
} Side_t;
static Side_t   s_side[2];
static uint8_t  s_active;                /* 0 = A, 1 = B */

/* Zones (store/zones.h): how many the table has, and each side's, 0 = all channels. UP, DOWN and the channel scan stay
 * in the side's zone; a channel entered by number need not be in it. Kept in bytes 14-16 of MODE_REC. */
static uint8_t  s_zones, s_zone[2];

static unsigned zone_of(unsigned side) { return s_zone[side] <= s_zones ? s_zone[side] : 0u; }

static int ch_next(int n, int dir)       /* CHANNEL_Next, within the active side's zone */
{
	unsigned z = zone_of(s_active);
	int m = z ? ZONES_Next(z - 1u, n, dir) : -1;

	return m >= 0 ? m : CHANNEL_Next(n, dir);   /* a zone with no channel left: all of them */
}

/* Modes of apps (MOD_F_MODE, apps.h gAppMode): each side's, by the app's id and which of its modes (an app may offer up
 * to four, map.h ModHead_t modes): id | index << 8, 0: the chip's own, gVfo.mod. Kept in a record of the external flash
 * (channels.h STORE_LO + 8 * 32: 'M', A's id, B's id, the sum, A's index, B's index). The side's VFO is FM meanwhile.
 * Bytes 6-12 of it: BUTTON MAP's seven keys as a whole byte each (the action + 1, 0 = the default), and 'K' at 13 once they
 * are there (1.0.18): the settings' own bytes have 6 bits for each, which ended app ids at 39. */
#define MODE_REC (STORE_LO + 8u * 32u)
static uint8_t  s_display[2];            /* logical modes; stock display bytes remain 0..2 */
static uint8_t  s_skip_time;             /* 0 session, 1/2/3 = 5/10/15 minutes; MODE_REC 27-28 */
static bool     s_one;                   /* WATCH MODE SINGLE VFO: the main screen shows the active side only (MODE_REC 25) */
static uint16_t s_mode[2];               /* each side's mode now: the VFO's, or its channel's */
static uint16_t s_vfo_mode[2];           /* each side's VFO mode, kept in MODE_REC */
static uint16_t s_dw_said;               /* the mode "DW PAUSED" was said for */
static uint16_t s_mode_run;              /* the mode running now (0: none) */
static uint32_t s_mode_freq, s_mode_try; /* the frequency it runs on; when the last start was tried */
static bool     s_bg_mode;               /* the background app is a mode: its RAM stays in place (no bg_swap) */
static const char *s_mode_why;           /* why the side's mode doesn't run, said last on the main screen (0: it runs) */

/* NAME + FREQ belongs to Open's MODE_REC, never stock's display enum. */
static void display_set(unsigned side, uint8_t mode)
{
	s_display[side] = mode < 4u ? mode : 0u;
	gStock.raw[side ? SET_DISP_B : SET_DISP_A] = mode < 3u ? mode : 0u;
}

/* Old PR builds stored 3 in the stock log. Keep the choice while migrating it.
 * A legacy editor's FREQ/NUMBER selection takes precedence over our saved flag. */
static bool display_load(void)
{
	uint8_t r[3] = {0};
	unsigned flags = 0, kept = 0;
	bool dirty = false;

	if (gAppsFlashOk)
		EXTFLASH_Read(MODE_REC + 29u, r, sizeof r);
	if (r[2] == 'D' && r[0] <= 3u && (unsigned)(r[0] ^ r[1]) == 255u)
		flags = r[0];
	for (unsigned side = 0; side < 2; side++) {
		uint8_t raw = gStock.raw[side ? SET_DISP_B : SET_DISP_A];
		uint8_t mode = raw == 0u && (flags & (1u << side)) ? 3u : raw;
		display_set(side, mode);
		if (s_display[side] == 3u)
			kept |= 1u << side;
		dirty = dirty || raw > 2u;
	}
	return dirty || kept != flags;
}

/* a mode app's modes: how many (1 to 4), each name copied to names[i] (13 bytes each) if names */
static int mode_names(const ModRow_t *r, char (*names)[13])
{
	char b[20];
	int n = 0;

	MODULES_ModeNames(r->id, b);
	for (const char *q = b; *q && n < 4; n++) {
		int i = 0;
		for (; *q; q++)
			if (names && i < 12)
				names[n][i++] = *q;
		if (names)
			names[n][i] = 0;
		q++;
	}
	if (!n && names) {                   /* none given: one, by the app's name */
		int i = 0;
		for (; r->name[i] && i < 12; i++)
			names[0][i] = r->name[i];
		names[0][i] = 0;
	}
	return n ? n : 1;
}

/* the k-th mode of all (id | index << 8), its name in name if name; 0 after the last */
static uint16_t mode_at(int k, char name[13])
{
	ModRow_t r;
	char nm[4][13];

	for (int i = 0; MODULES_Row(i, &r); i++)
		if (r.flags & MOD_F_MODE) {
			int n = mode_names(&r, nm);
			if (k < n) {
				if (name)
					for (int j = 0; j < 13; j++)
						name[j] = nm[k][j];
				return (uint16_t)(r.id | k << 8);
			}
			k -= n;
		}
	return 0;
}

static int mode_count(void)
{
	int n = 0;

	while (mode_at(n, 0))
		n++;
	return n;
}

static int mode_index(uint16_t m)        /* its place in the list; -1: not in this radio (now) */
{
	uint16_t x;

	for (int k = 0; m && (x = mode_at(k, 0)) != 0; k++)
		if (x == m)
			return k;
	return -1;
}

static const char *mode_name(uint16_t m) /* 0: none; the name stays until the next call */
{
	static char name[13];
	int k = mode_index(m);

	return k >= 0 && mode_at(k, name) ? name : 0;
}

static void key_codes(uint8_t c[]);
static void keys_load(const uint8_t c[]);

static void mode_load(void)
{
	uint8_t r[4];

	EXTFLASH_Read(MODE_REC, r, sizeof r);
	uint8_t x[2];

	EXTFLASH_Read(MODE_REC + 4u, x, sizeof x);                      /* which of the app's modes; 0 before 1.0.16 */
	if (r[0] == 'M' && (uint8_t)(r[0] + r[1] + r[2]) == r[3]) {
		s_mode[0] = s_vfo_mode[0] = (uint16_t)(r[1] | (r[1] && x[0] < 4u ? x[0] : 0u) << 8);
		s_mode[1] = s_vfo_mode[1] = (uint16_t)(r[2] | (r[2] && x[1] < 4u ? x[1] : 0u) << 8);
	}
	{
		uint8_t c[7];
		key_codes(c);
		keys_load(c);
	}
	{
		uint8_t v[2];
		EXTFLASH_Read(MODE_REC + 25u, v, sizeof v);
		s_one = v[1] == 'V' && v[0] == 1u;
		EXTFLASH_Read(MODE_REC + 27u, v, sizeof v);
		s_skip_time = v[1] == 'T' && v[0] <= 3u ? v[0] : 0u;
	}
	{
		uint8_t z[3];
		EXTFLASH_Read(MODE_REC + 14u, z, sizeof z);
		if (z[2] == 'Z') {
			s_zone[0] = z[0];
			s_zone[1] = z[1];
		}
	}
}

static bool     s_peek;                  /* dual watch: tuned to the other side for a moment */
static bool     s_peek_held;             /* ... and it opened */
static bool     s_dw_runs;               /* dual watch is on and really watching both sides now */
static Vfo_t    s_vfo_keep[2];           /* each side's VFO while it shows channels: VFO/MR back puts it back (Sean) */
static bool     s_vfo_kept[2];
static void side_save(void);

static char *put_num(char *p, unsigned n)          /* decimal, no padding; returns the end */
{
	char t[6];
	int i = 0;

	do
		t[i++] = (char)('0' + n % 10u);
	while ((n /= 10u) && i < 6);
	while (i)
		*p++ = t[--i];
	return p;
}
static bool     s_tscan;                 /* tone scan running */
static uint16_t s_tscan_last, s_tscan_ms;
static uint8_t  s_tscan_same;
static char     s_dtmf[17];              /* DTMF heard on receive */
static uint8_t  s_dtmf_len;
static uint32_t s_dtmf_ms;
static uint16_t s_call_app;              /* ms left of an app a DTMF code opened, until a key or a message */
static void     call_app(const char *d);
static void     sleep_wake(void);
static void     light_wake(void);
static void     app_close(AppsResult_t r);
static const AppDef_t *s_news;           /* who has a message not seen yet: the top bar's envelope */
static void     tscan_start(void);
static void side_switch(void);
static void dw_end(void);

static char *fmt_step(char *b, uint16_t s)        /* 10 Hz units -> "12.5K", "6.25K", "100K" */
{
	char *p = b, t[6];
	uint32_t whole = s / 100u, frac = s % 100u;
	int n = 0;

	do
		t[n++] = (char)('0' + whole % 10);
	while ((whole /= 10) && n < 5);
	while (n)
		*p++ = t[--n];
	if (frac) {
		*p++ = '.';
		*p++ = (char)('0' + frac / 10);
		if (frac % 10)
			*p++ = (char)('0' + frac % 10);
	}
	*p++ = 'K';
	*p = 0;
	return b;
}

/* DTMF heard: shown above the key help for the stock hang time (setting 0x39: min(n, 7) + 3 s), up to 16 characters
 * as the stock buffer. */
static void dtmf_tick(void)
{
	char c = RADIO_DtmfPoll();
	uint8_t hang = gStock.raw[0x39] > 7 ? 7 : gStock.raw[0x39];

	if (c) {
		if (s_dtmf_len >= 16)
			s_dtmf_len = 0;
		s_dtmf[s_dtmf_len++] = c;
		s_dtmf[s_dtmf_len] = 0;
		s_dtmf_ms = 0;
		if (s_dtmf_len >= 5)
			call_app(s_dtmf + s_dtmf_len - 5);
	} else if (s_dtmf_len && (s_dtmf_ms += APP_TICK_MS) >= (hang + 3u) * 1000u) {
		s_dtmf_len = 0;
		s_dtmf[0] = 0;
	}
}

/* Morse heard on receive (ENABLE_CW_DECODE): read live on the main screen and shown on the bottom line as DTMF is,
 * "CW " and the last 16 characters, for the same hang time. The key is the carrier, or the audio level when the
 * MORSE app is set to TONE (radio/morse.h). A run shows from its third character, so a kerchunk ("E", "T") or
 * noise doesn't; a voice call's carrier is held too long to be Morse. Its state is in .ram2 (.bss is full). */
#ifndef CW_DECODE
#define CW_DECODE 1
#endif
#if CW_DECODE
static struct {
	MorseDec_t d;
	char       text[17];                 /* shown */
	char       pend[8];                  /* a new run, until it has 3 characters */
	uint8_t    len, np, nletters, shorts;
	bool       real;                     /* a letter of three or more elements was in it */
	uint32_t   ms;                       /* since the last character */
	uint16_t   magic;                    /* .ram2 is not cleared at start-up */
} s_cw __attribute__((section(".ram2.cwdec")));

static void cw_put(char c)
{
	if (s_cw.len >= 16u) {               /* full: the line moves left */
		for (uint8_t i = 0; i < 15u; i++)
			s_cw.text[i] = s_cw.text[i + 1];
		s_cw.len = 15;
	}
	s_cw.text[s_cw.len++] = c;
	s_cw.text[s_cw.len] = 0;
}

static void cw_tick(void)
{
	uint8_t hang = gStock.raw[0x39] > 7 ? 7 : gStock.raw[0x39];
	char c = 0;

	if (s_cw.magic != 0x4357u) {
		MORSE_DecReset(&s_cw.d);
		s_cw.shorts = 0;
		s_cw.real = false;
		s_cw.len = s_cw.np = s_cw.nletters = 0;
		s_cw.text[0] = 0;
		s_cw.ms = 0;
		s_cw.magic = 0x4357u;
	}
	if (s_screen == SCREEN_MAIN && RADIO_State() != RADIO_TX)
		/* not what dual watch hears on the other side */
		c = MORSE_DecTick(&s_cw.d, !s_peek && RADIO_CwKey(gMorseSource == MORSE_SRC_TONE, gMorseToneLevel, 0),
		                  APP_TICK_MS);
	else
		MORSE_DecReset(&s_cw.d);
	if (c) {
		/* Noise and fading come out as E, T and I (one or two elements; Sean, 2026-11-28: "cw keeps saying
		 * eeeeee"): a run shows once it has a longer letter, and ends after six short ones in a row. */
		bool real = c != ' ' && c != '*' && MORSE_Len(MORSE_Code(c)) >= 3u;

		s_cw.ms = 0;
		if (real)
			s_cw.shorts = 0;
		else if (c != ' ' && ++s_cw.shorts >= 6u) {
			s_cw.len = s_cw.np = s_cw.nletters = s_cw.shorts = 0;
			s_cw.real = false;
			s_cw.text[0] = 0;
			c = ' ';
		}
		s_cw.real = s_cw.real || real;
		if (s_cw.len)
			cw_put(c);
		else if (c != ' ' || s_cw.np) {
			if (s_cw.np >= sizeof s_cw.pend) {   /* full: the oldest goes */
				for (uint8_t i = 0; i + 1u < sizeof s_cw.pend; i++)
					s_cw.pend[i] = s_cw.pend[i + 1u];
				s_cw.np--;
			}
			s_cw.pend[s_cw.np++] = c;
			if (c != ' ' && s_cw.nletters < 3u)
				s_cw.nletters++;
			if (s_cw.nletters >= 3u && s_cw.real) {
				for (uint8_t i = 0; i < s_cw.np; i++)
					if (s_cw.pend[i] != ' ' || s_cw.len)
						cw_put(s_cw.pend[i]);
				s_cw.np = s_cw.nletters = 0;
			}
		}
	} else if ((s_cw.len || s_cw.np) && (s_cw.ms += APP_TICK_MS) >= (hang + 3u) * 1000u) {
		s_cw.len = s_cw.np = s_cw.nletters = s_cw.shorts = 0;
		s_cw.real = false;
		s_cw.text[0] = 0;
	}
}
static bool cw_shown(void) { return s_cw.len != 0; }
#else
static void cw_tick(void) {}
static bool cw_shown(void) { return false; }
#endif

/* ------------------------------------------------------------------------------------------- main screen
 * Both sides at once (src/ui/screen_main.h): this fills the screen's snapshot from the radio state, and the screen
 * draws what changed. */
static UiMain_t s_view;
static int8_t   s_meter_kept = -1;       /* the active side's meter while dual watch looks at the other side */

/* RSSI to 0..7 bars: about -125 dBm and up, 9 dB a bar. Only while there is a signal (the chip's squelch result,
 * RADIO_Carrier): on a radio (2026-11-24) the noise floor alone lit 2-3 bars, which read as a signal. */
static int8_t meter_bars(void)
{
	int dbm = (int)RADIO_Rssi() / 2 - 160, n = (dbm + 125) / 9;

	if (!RADIO_Carrier())
		return 0;
	return (int8_t)(n < 0 ? 0 : n > UI_METER_BARS ? UI_METER_BARS : n);
}

static void copy_text(char *d, const char *s, unsigned n)
{
	unsigned i = 0;

	for (; i + 1 < n && s[i]; i++)
		d[i] = s[i];
	d[i] = 0;
}

/* Broadcast FM in the VFO (release 1.0.0, ROADMAP 3.13): the WFM bandwidth on a frequency the MCU's FM receiver
 * covers (64-108 MHz) plays there through the MCU's FM receiver instead of the BK4819 (bc_tick). */
static bool bc_mode(const Vfo_t *v)
{
	return APP_FM_ENABLE && v->wfm && v->freq >= BCAST_MIN && v->freq <= BCAST_MAX;
}

static uint32_t since_heard(uint32_t freq, int ch);

/* "42S" under a minute, then "5M", from 100 minutes "2H"; "" = not heard since power-on */
static void since_text(UiSide_t *u, uint32_t freq, int ch)
{
	uint32_t end = since_heard(freq, ch), s = (gAppsUptimeMs - end) / 1000u;
	char *p = u->since;

	u->since_new = end && s < 60u;
	if (end && s < 360000u) {
		p = put_num(p, (unsigned)(s < 60u ? s : s < 6000u ? s / 60u : s / 3600u));
		*p++ = s < 60u ? 'S' : s < 6000u ? 'M' : 'H';
	}
	*p = 0;
}

static void side_view(UiSide_t *u, uint8_t n, const Vfo_t *vf, bool mr, int ch, const char *name)
{
	char b[8], t[8];
	ToneKind_t rk = TONE_Kind(vf->rx_tone), tk = TONE_Kind(vf->tx_tone);
	uint8_t dm = s_display[n];   /* saved: 0 name, 1 frequency, 2 number, 3 name + freq */

	u->freq = vf->freq;
	u->label[0] = u->big[0] = 0;
	u->channel_name = mr && ch >= 0 && (dm == 0 || dm == 3) && name[0];
	u->name_freq = mr && ch >= 0 && dm == 3;
	if (mr && ch >= 0) {
		char *p = u->label;
		const char *d = UI_FormatDec(b, (uint32_t)ch + 1, 3);
		*p++ = 'C'; *p++ = 'H'; *p++ = '-';
		while (*d)
			*p++ = *d++;
		*p++ = ' ';
		copy_text(p, name, (unsigned)(sizeof u->label - (unsigned)(p - u->label)));
		if (u->name_freq) {
			u->label[6] = 0;             /* number above; the full name and frequency have their own rows */
			copy_text(u->big, name[0] ? name : u->label, sizeof u->big);
		} else if (dm == 2)
			copy_text(u->big, u->label, 7);
		else if (dm == 0 && name[0]) {
			/* the name is the big text, so the small line gives the number and frequency: "005 145.520" (MHz,
			 * trailing zeros dropped down to 3 decimals; 12 characters at most) */
			uint32_t f = vf->freq, frac = f % 100000u;
			char *q = u->label;
			const char *d2 = UI_FormatDec(b, (uint32_t)ch + 1, 3);
			int dec = 5;
			while (*d2)
				*q++ = *d2++;
			*q++ = ' ';
			for (const char *m = put_num(t, (unsigned)(f / 100000u)), *s = t; s < m; s++)
				*q++ = *s;
			*q++ = '.';
			while (dec > 3 && frac % 10u == 0) {
				frac /= 10u;
				dec--;
			}
			for (int i = dec - 1; i >= 0; i--) {
				uint32_t p10 = 1;
				for (int j = 0; j < i; j++)
					p10 *= 10u;
				if (q < u->label + sizeof u->label - 1)
					*q++ = (char)('0' + frac / p10 % 10u);
			}
			*q = 0;
			copy_text(u->big, name, sizeof u->big);
		}
		if (zone_of(n)) {                /* in a zone: the number and the zone's name, "005 REPEATER" */
			char z[ZONES_NAME_LEN + 1u];
			const char *d3 = UI_FormatDec(b, (uint32_t)ch + 1, 3);
			char *q = u->label;
			while (*d3)
				*q++ = *d3++;
			*q++ = ' ';
			ZONES_Name(zone_of(n) - 1u, z);
			if (n == s_active && SCAN_Active() && !SCAN_Holding() && RADIO_State() != RADIO_RX_OPEN
			    && RADIO_State() != RADIO_TX && !s_entry_len)
				copy_text(u->label, z, sizeof u->label);
			else
				copy_text(q, z, (unsigned)(sizeof u->label - (unsigned)(q - u->label)));
		}
	}
	u->am = vf->mod == MOD_USB ? 2 : vf->mod == MOD_AM || (vf->mod == MOD_AUTO && vf->freq >= 10800000u && vf->freq < 13600000u);
	u->narrow = vf->narrow || u->am;
	u->wfm = bc_mode(vf);
	{
		const char *m = mode_name(s_mode[n]);
		copy_text(u->mode, m && !u->wfm ? m : "", sizeof u->mode);
	}
	if (u->wfm && !(mr && ch >= 0))      /* the station's RDS name, once heard, where "VFO" would be */
		copy_text(u->label, n == s_active && BCAST_Name() ? BCAST_Name() : "BROADCAST", sizeof u->label);
	u->high_power = vf->power == POWER_HIGH;
	u->rx_only = vf->rx_only;
	u->squelch = vf->squelch;
	u->shift = (int8_t)(!vf->tx_freq || vf->tx_freq == vf->freq ? 0 : vf->tx_freq > vf->freq ? 1 : -1);
	u->tone_kind = UI_TONE_NONE;
	u->tone[0] = 0;
	if (rk != TONE_NONE || tk != TONE_NONE) {
		ToneKind_t k = rk != TONE_NONE ? rk : tk;
		u->tone_kind = k == TONE_CTCSS ? UI_TONE_CTCSS : UI_TONE_DCS;
		if (rk != TONE_NONE && tk != TONE_NONE && vf->rx_tone != vf->tx_tone) {
			char *p = u->tone;
			const char *q = TONE_Format(t, vf->rx_tone);
			while (*q)
				*p++ = *q++;
			*p++ = '/';
			copy_text(p, TONE_Format(t, vf->tx_tone), (unsigned)(sizeof u->tone - (unsigned)(p - u->tone)));
		} else
			copy_text(u->tone, TONE_Format(t, rk != TONE_NONE ? vf->rx_tone : vf->tx_tone), sizeof u->tone);
	}
	u->state = UI_STATE_IDLE;
	u->meter = -1;
	since_text(u, vf->freq, mr ? ch : -1);
}

/* ---- TIMER going on in the background (Sean, 2026-11-29): the app hands over every change (apps.h), and this shows the
 * time in the battery's place on every screen (3 s battery, 5 s timer), beeps at the countdown's end and starts it
 * again. Nothing while the app is not in the radio. */
#define TIMER_ENDED_MS 10000u            /* "0:00" in red this long after the end */
static AppTimer_t s_timer[2];            /* stopwatch, countdown */
static uint16_t   s_timer_end_ms, s_timer_beep_ms;
static uint8_t    s_timer_beeps;

void APP_TimerSet(uint8_t which, const AppTimer_t *v)
{
	if (which > 1u)
		return;
	s_timer[which] = *v;
	if (which)
		s_timer_end_ms = s_timer_beeps = 0;
}

/* The other way: TIMER's RAM is cleared when its app is loaded, so an app opened again takes the clocks back from here. */
bool APP_TimerGet(uint8_t which, AppTimer_t *v)
{
	if (which > 1u || !v)
		return false;
	*v = s_timer[which];
	return true;
}

static uint32_t timer_passed(const AppTimer_t *w) { return w->sum + (w->on ? gAppsUptimeMs - w->from : 0u); }

/* true: the countdown has just ended */
static bool timer_tick(void)
{
	AppTimer_t *c = &s_timer[1];
	bool ended = false;
	uint32_t p = timer_passed(c);

	if (s_timer_end_ms)
		s_timer_end_ms = s_timer_end_ms > APP_TICK_MS ? (uint16_t)(s_timer_end_ms - APP_TICK_MS) : 0;
	if (c->on && c->total && p >= c->total) {
		if (c->again) {
			c->sum = 0;
			c->from = gAppsUptimeMs - p % c->total;
		} else {
			c->sum = c->total;
			c->on = 0;
			s_timer_end_ms = TIMER_ENDED_MS;
		}
		s_timer_beeps = 4;
		s_timer_beep_ms = 0;
		ended = true;
	}
	if (s_timer_beeps && RADIO_State() != RADIO_TX) {
		if (!s_timer_beep_ms) {
			s_timer_beeps--;
			s_timer_beep_ms = 300;
			RADIO_Beep(1200, 150);
		}
		s_timer_beep_ms = s_timer_beep_ms > APP_TICK_MS ? (uint16_t)(s_timer_beep_ms - APP_TICK_MS) : 0;
	}
	return ended;
}

/* the running one's time as the battery's text ("M:SS", "MM:SS", "1H40" from 100 minutes), the countdown first */
static void timer_text(UiStatus_t *v)
{
	const AppTimer_t *w = s_timer[1].on ? &s_timer[1] : &s_timer[0];
	char *p = v->battery_text;
	uint32_t s = timer_passed(w);

	v->timer = 0;
	if (!MODULES_Find(MOD_TIMER))
		return;
	if (s_timer_end_ms) {
		v->timer = COLOR_TX;
		s = 0;
	} else if (w->on && gAppsUptimeMs % 8000u >= 3000u) {
		v->timer = w == &s_timer[1] ? COLOR_WARN : COLOR_INFO;
		if (w == &s_timer[1])            /* what is left, rounded up as the app has it */
			s = s >= w->total ? 0 : w->total - s + 999u;
		s /= 1000u;
	} else
		return;
	if (s >= 6000u) {
		uint32_t m = s / 60u;
		p = put_num(p, (unsigned)(m / 60u % 100u));
		*p++ = 'H';
		*p++ = (char)('0' + m % 60u / 10u);
		*p++ = (char)('0' + m % 60u % 10u);
	} else {
		p = put_num(p, (unsigned)(s / 60u));
		*p++ = ':';
		*p++ = (char)('0' + s % 60u / 10u);
		*p++ = (char)('0' + s % 60u % 10u);
	}
	*p = 0;
}

/* gUiStatus (ui/status.h): F and the battery, for every screen's top bar (the call is call_tick's) */
static void status_fill(void)
{
	UiStatus_t *v = &gUiStatus;
	int lvl = BATTERY_Level();

	v->fkey = s_fkey ? UI_F_KEY : UI_F_NONE;
	v->locked = gStock.raw[SET_KEY_LOCK] != 0;
#if BT_LE_ENABLE
	if (!s_fkey && BTLE_IsOn()) {
		v->fkey = BT_IsConnected() || gBtRaw.links ? UI_F_BT : UI_F_BT_WAITS;
		if (gBtRaw.spare[0] == BT_KIND_PHONES)   /* an app with a headset (classic Bluetooth): the same two states */
			v->fkey = gBtRaw.links ? UI_F_PHONES : UI_F_PHONES_WAITS;
	}
#endif
	if (!s_fkey && s_news && (v->fkey == UI_F_NONE || (gAppsUptimeMs & 1024u)))   /* both: in turn */
		v->fkey = UI_F_NEWS;
	/* a bar for each quarter of the percentage begun, so it agrees with the learned full voltage (app/battery.h) */
	v->battery = (int8_t)(lvl == 0xFF || !BATTERY_Raw() ? -1 : (BATTERY_Percent() + 24) / 25);
	if (BATTERY_Charging() && v->battery >= 0)
		v->battery |= UI_CHARGING;
	v->battery_low = BATTERY_Low() && !BATTERY_Charging();
	v->battery_hide = v->battery_low && s_batt_ticks % 1000u < 500u;
	v->battery_text[0] = 0;
	if (s_batt_show && BATTERY_Raw()) {            /* "84%" or "4.1V" (K5 feature 4.8) */
		char *p = v->battery_text;
		if (s_batt_show == 1) {
			p = put_num(p, BATTERY_Percent());
			*p++ = '%';
		} else {
			uint16_t mv = (uint16_t)(BATTERY_Millivolts() + 50u);
			*p++ = (char)('0' + mv / 1000u % 10u);
			*p++ = '.';
			*p++ = (char)('0' + mv / 100u % 10u);
			*p++ = 'V';
		}
		*p = 0;
	}
	timer_text(v);
}

static void scan_progress(UiMain_t *v);
static void scan_map(void);

static void main_view(UiMain_t *v)
{
	uint8_t other = (uint8_t)(s_active ^ 1u), tuned = (uint8_t)(s_active ^ (s_peek ? 1u : 0u));
	const Side_t *o = &s_side[other];
	RadioState_t st = RADIO_State();
	char b[12];

	/* while dual watch looks at the other side, gVfo is that side's; the active side is in s_side[] */
	side_view(&v->side[s_active], s_active, s_peek ? &s_side[s_active].vfo : &gVfo, s_mr, s_ch, s_ch_name);
	side_view(&v->side[other], other, &o->vfo, o->mr, o->ch, o->name);
	for (unsigned i = 0; RADIO_IsOff() && i < 2u; i++) {   /* safe mode: said where the frequencies were */
		UiSide_t *u = &v->side[i];
		copy_text(u->big, "SAFE MODE", sizeof u->big);
		u->name_freq = u->channel_name = u->rx_only = false;
	}
	v->active = s_active;
	if (!s_peek || s_peek_held) {
		UiSide_t *u = &v->side[tuned];
		u->state = st == RADIO_TX ? UI_STATE_TX : st == RADIO_RX_OPEN ? UI_STATE_RX : UI_STATE_IDLE;
		u->meter = st == RADIO_TX ? UI_METER_BARS : meter_bars();
		if (BCAST_On()) {                /* broadcast FM playing: its own level */
			u->state = UI_STATE_RX;
			u->meter = BCAST_Bars(UI_METER_BARS);
		}
		if (!s_peek)
			s_meter_kept = u->meter;
	} else
		v->side[s_active].meter = s_meter_kept;   /* a 100 ms look at the other side: keep the meter still */

	v->entry[0] = 0;
	if (s_entry_len) {
		unsigned i = 0;
		if (s_mr) {
			v->entry[i++] = 'C'; v->entry[i++] = 'H'; v->entry[i++] = ' ';
			for (int k = 0; k < 3; k++)
				v->entry[i++] = k < s_entry_len ? s_entry[k] : '-';
		} else
			for (int k = 0, m = s_entry_dot ? s_entry_dot : 3, e = s_entry_len > m + 3 ? s_entry_len : m + 3; k < e; k++) {
				if (k == m)
					v->entry[i++] = '.';
				v->entry[i++] = k < s_entry_len ? s_entry[k] : '-';
			}
		while (i < 9)
			v->entry[i++] = ' ';
		v->entry[i] = 0;
	}

	v->dual_watch = s_dw_runs;           /* gone while it is paused (Sean, 2026-11-28) */
	v->single = s_one && !gStock.raw[SET_DUAL_WATCH];
	v->scan = SCAN_Active() || SCAN_Holding();
	v->scan_hold = SCAN_Holding();
	scan_progress(v);
	v->lamp = s_lamp_mode != 0;
	v->strobe = s_lamp_mode == 2;
	v->warning = !CALIB_Present();
	v->locked = gStock.raw[SET_KEY_LOCK] != 0;
	v->fkey = gUiStatus.fkey;            /* status_fill */
	v->battery = gUiStatus.battery;
	v->battery_low = gUiStatus.battery_low;
	v->battery_hide = gUiStatus.battery_hide;
	v->timer = gUiStatus.timer;
	copy_text(v->battery_text, gUiStatus.battery_text, sizeof v->battery_text);

	/* bottom line, most important first */
	v->bottom_color = COLOR_DIM;
	if (TOT_BottomLine(v->bottom, sizeof v->bottom, &v->bottom_color)) {
	} else if (s_note_ms && s_note) {
		copy_text(v->bottom, s_note, sizeof v->bottom);
		v->bottom_color = s_note_color;
	} else if (RADIO_State() == RADIO_TX && RADIO_TxToneOn() && s_key_held == KEY_EQUALS) {
		copy_text(v->bottom, "1750 HZ", sizeof v->bottom);
		v->bottom_color = COLOR_WARN;
	} else if (RADIO_MonitorOn() && RADIO_State() != RADIO_TX) {
		copy_text(v->bottom, "MONITOR", sizeof v->bottom);
		v->bottom_color = COLOR_RX;
	} else if (gVfo.rx_tone && !s_tscan && RADIO_State() != RADIO_TX && RADIO_Carrier()) {
		/* a signal on a channel with a receive tone: say whether its tone matches (open) or not (stays muted) */
		bool ok = RADIO_ToneHeard();
		copy_text(v->bottom, ok ? "TONE OK" : "NO TONE MATCH", sizeof v->bottom);
		v->bottom_color = ok ? COLOR_ACCENT : COLOR_WARN;
	} else if (s_tscan) {
		char *p = v->bottom;
		const char *q = "TONE SCAN ";
		while (*q)
			*p++ = *q++;
		copy_text(p, s_tscan_last ? TONE_Format(b, s_tscan_last) : "...", 8);
		v->bottom_color = COLOR_WARN;
	} else if (RADIO_State() == RADIO_TX && s_tot_left_s) {
		char *p = v->bottom;
		const char *q = "TX ENDS IN ";
		while (*q)
			*p++ = *q++;
		p = put_num(p, s_tot_left_s);
		*p++ = 'S';
		*p = 0;
		v->bottom_color = COLOR_TX;
	} else if ((RADIO_State() == RADIO_TX || RADIO_State() == RADIO_RX_OPEN) && s_trx_ms >= 1000u && !s_dtmf_len && !cw_shown()) {
		/* how long this transmission or reception has gone on: "TX 0:42" */
		uint32_t t = s_trx_ms / 1000u;
		char *p = v->bottom;
		*p++ = RADIO_State() == RADIO_TX ? 'T' : 'R';
		*p++ = 'X';
		*p++ = ' ';
		p = put_num(p, (unsigned)(t / 60u));
		*p++ = ':';
		*p++ = (char)('0' + t % 60u / 10u);
		*p++ = (char)('0' + t % 10u);
		*p = 0;
		v->bottom_color = RADIO_State() == RADIO_TX ? COLOR_TX : COLOR_RX;
	} else if (s_dtmf_len) {
		char *p = v->bottom;
		*p++ = 'D'; *p++ = 'T'; *p++ = 'M'; *p++ = 'F'; *p++ = ' ';
		copy_text(p, s_dtmf, 17);
		v->bottom_color = COLOR_WARN;
#if CW_DECODE
	} else if (s_cw.len) {
		char *p = v->bottom;
		*p++ = 'C'; *p++ = 'W'; *p++ = ' ';
		copy_text(p, s_cw.text, 17);
		v->bottom_color = COLOR_ACCENT;
#endif
	} else if (gStock.raw[0x3A] == 1u) {
		/* VOX keys the radio on any sound (a key beep, a breath): always in sight while on (Sean, 2026-11-27) */
		copy_text(v->bottom, "VOX ON", sizeof v->bottom);
		v->bottom_color = COLOR_WARN;
	} else
		v->bottom[0] = 0;               /* only DTMF and notifications here (Sean, 2026-11-24): no hints */

	/* the microphone meter shares the line with a text of up to 14 characters */
	v->mic = 0;
	if (st == RADIO_TX && s_mic_on) {
		unsigned n = 0, lit;

		while (v->bottom[n])
			n++;
		if (n <= 14) {
			lit = (unsigned)s_mic / 4u;   /* s_mic is in quarter segments */
			v->mic = (uint8_t)(1u + (lit > UI_MIC_SEGS ? UI_MIC_SEGS : lit));
		}
	}
}

/* Sweep and silent candidate checks share one wall-clock cadence. RX, hold, TX, scan start/stop
 * and full redraws bypass it. Reuse the old two-byte draw timer; wrap is unsigned. */
static bool main_draw_due(void)
{
	static uint16_t drawn_at;
	uint16_t now = (uint16_t)SYSTEM_Ms();
	bool scanning = SCAN_Active() && !SCAN_Holding() && RADIO_State() != RADIO_RX_OPEN && RADIO_State() != RADIO_TX;
	bool was = s_view.scan && !s_view.scan_hold && s_view.side[s_view.active].state == UI_STATE_IDLE;
	if (scanning && was && !s_redraw && (uint16_t)(now - drawn_at) < 100u)
		return false;
	drawn_at = now;
	return true;
}

static void draw_main(void)
{
	main_view(&s_view);
#if CHANNEL_NAMES16
	s_view.now_ms = gAppsUptimeMs;
#endif
	UI_MainDraw(&s_view, s_redraw);
}

/* ------------------------------------------------------------------------------------------- menu */
enum { M_AB, M_DW, M_MEM, M_SCAN, M_SCANMODE, M_SQL, M_VOL, M_STEP, M_BW, M_MOD, M_RXTONE, M_TXTONE, M_SHIFT,
       M_OFFSET, M_POWER, M_TSCAN, M_TSCANSAVE, M_CHSAVE, M_CHDEL, M_SCANADD, M_CHNAME, M_FREQ, M_HOME, M_SCANLO /* M_HOME was SCAN FROM and M_SCANLO's id is SCAN FROM again; SCAN TO is new, after ZONE */, M_NAME, M_ZONE, M_SCANHI, M_SET0 };
static const char *const MENU_NAMES[M_SET0] = {
	"A/B", "WATCH MODE", "MEMORY", "SCAN", "SCAN MODE", "SQUELCH", "VOLUME", "STEP", "BANDWIDTH", "MODULATION",
	"RX TONE", "TX TONE", "SHIFT", "OFFSET", "TX POWER", "TONE SCAN", "TSCAN SAVE", "SAVE CH", "DEL CH", "SCAN ADD",
	"CH NAME", "FREQUENCY", "HOME APP", "SCAN FROM", "RADIO NAME", "ZONE", "SCAN TO",
};

/* Settings with a menu row each, kept in one byte: a list of names, or a number shown as add + mul x value with a unit
 * (stock's bytes: values as CHIRP's UV-5R Mini driver has them, settings_obj in chirp/drivers/baofeng_uv17Pro.py).
 * A new one needs a row here (at the end), its M_ name, its place in a section below, and for a byte of our own a
 * place in gStock.ext (save_now, start_from_stock). The menu and the web page's Tools tab (app/remset.h) then have it. */
enum { SET_CHOICES, SET_KEYS, SET_NUMBER, SET_NUMBER_OFF, SET_SIGNED /* the value less .add, shown with its sign */ };
typedef struct {
	const char *name;
	uint8_t    *var;
	union {
		const char *const *list; /* SET_CHOICES or SET_KEYS */
		const char        *unit; /* SET_NUMBER or SET_NUMBER_OFF */
	};
	uint16_t mul, add;
	uint8_t  count, style;
} SetItem_t;
static bool mode_save(void);
static unsigned watch_mode(void);
static const char *const L_ONOFF[] = { "OFF", "ON" };
/* WATCH MODE: the stock setting says whether both sides are watched, s_one whether only one is shown. A system or a
 * programmer that turns dual watch on shows both again: nothing is ever heard from a side that is not on the screen. */
static const char *const L_WATCH[] = { "SINGLE VFO", "SINGLE WATCH", "DUAL WATCH" };
static const char *const L_SKIP_TIME[] = { "SESSION", "5 MIN", "10 MIN", "15 MIN" };
static const char *const L_BACKLIGHT[] = { "ALWAYS", "5S", "10S", "15S", "20S", "30S", "1M", "2M", "5M" };
static const uint16_t BACKLIGHT_S[] = { 0, 5, 10, 15, 20, 30, 60, 120, 300 };   /* seconds, as L_BACKLIGHT */
static const char *const L_BRIGHT[] = { "100%", "50%", "25%", "10%" };
static const char *const L_PTTID[] = { "OFF", "BOT", "EOT", "BOTH" };
static const char *const L_DISP[] = { "NAME", "CH #", "FREQ", "NAME + FREQ" };
static const char *const L_SIDETONE[] = { "OFF", "KEYS", "ID", "BOTH" };
static const char *const L_MENU_EXIT[] = { "5S", "10S", "15S", "20S", "25S", "30S", "35S", "40S", "45S", "50S",
                                           "60S" };
/* What a key of BUTTON MAP does (K5 features 1.13 monitor, 4.18 assignable keys): one of these, or KA_APP0 + an app's id.
 * Saved in 6 bits as the number + 1 (EXT_EQ), so new ones go in at the end, below KA_APP0, and app ids end at 39. The gaps
 * are SPECTRUM, SIG METER, FREQ COPY and WEATHER from before any app could be picked (start_from_stock). MONITOR on a key
 * that is held: open while it is; else on until pressed again. While transmitting, = held always sends 1750 Hz. */
enum { KA_NONE, KA_MONITOR, KA_SCAN, KA_AB, KA_VM, KA_BW, KA_POWER, KA_LAMP, KA_DW, KA_LOCK, KA_SQL_UP = 12, KA_SQL_DOWN,
       KA_REVERSE = 15, KA_TOVFO, KA_TEMP_SKIP = 18, KA_APP0 = 23, KA_MAX = 63 };
static const char *const L_KEYACT[] = { "NONE", "MONITOR", "SCAN", "A/B", "VFO/MR", "W/N", "POWER",
                                        "LAMP", "WATCH MODE", "KEY LOCK",
                                        "SQUELCH +", "SQUELCH -", "REVERSE", "CH TO VFO", "TEMP SKIP" };
static const uint8_t KA_IDS[] = { KA_NONE, KA_MONITOR, KA_SCAN, KA_AB, KA_VM, KA_BW, KA_POWER, KA_LAMP, KA_DW, KA_LOCK,
                                  KA_SQL_UP, KA_SQL_DOWN, KA_REVERSE, KA_TOVFO, KA_TEMP_SKIP };   /* as L_KEYACT */
#define KA_N ((int)sizeof KA_IDS)
enum { K_EQ, K_EQ2, K_EQHOLD, K_LAMP, K_AB, K_VM, K_MENU, K_COUNT };
static uint8_t s_key_act[K_COUNT] = { [K_EQHOLD] = KA_MONITOR, [K_LAMP] = KA_LAMP };
static uint8_t s_key_sub[K_COUNT];       /* a key set to an app: 0 opens it, 1-4 its shortcut (APP_SHORTCUTS) */
static KEY_Code_t s_mon_held = KEY_INVALID;   /* the key MONITOR is open for while held (not =) */
static const char *const L_BATT[] = { "ICON", "PERCENT", "VOLTS" };
/* Sleep, after F4HWN's (SetOff; Sean, 2026-11-24): after this long with no key, signal or transmit (sleep_tick). */
static const char *const L_SLEEP[] = { "OFF", "1 MIN", "5 MIN", "10 MIN", "15 MIN", "30 MIN", "1 HOUR",
                                       "2 HOURS" };
static const uint16_t SLEEP_S[] = { 0, 60, 300, 600, 900, 1800, 3600, 7200 };
#define SLEEP_N       8
#define SLEEP_DEFAULT 6                  /* 1 hour */
/* Battery save (stock's Save Mode, setting 0x01, which CHIRP's UV-5R Mini driver shows as Off/On; the ratios as
 * the UV-K5's BatSav): after 10 s idle on the main screen the receiver listens 100 ms, then is off for n x 100 ms.
 * The ratio is our own byte; the stock byte is kept as on/off. */
static const char *const L_BSAVE[] = { "OFF", "1:1", "1:2", "1:4" };
static const uint8_t BSAVE_OFF[] = { 0, 1, 2, 4 };       /* off time in 100 ms */
static uint8_t s_bsave = 3;              /* 1:4; from the stock byte when ours is not set */
static bool    s_sleep_now;              /* SLEEP NOW chosen: sleep once the keys are let go */
static uint8_t s_sleep_set = SLEEP_DEFAULT;
static uint8_t s_chg_sleep = 1;          /* CHG SLEEP: off, no sleep by itself while it is charged */

static uint8_t s_bt_on;                  /* the remote control's link, for paired phones, from power-on (bg_tick) */
#define RAW(o) &gStock.raw[o]
#define CHOICES(label, value, n, names) \
	{ .name = label, .var = value, .list = names, .count = n, .style = SET_CHOICES }
#define BUTTON(label, key) \
	{ .name = label, .var = &s_key_act[key], .list = L_KEYACT, .count = KA_MAX, .style = SET_KEYS }
#define NUMBER(label, value, n, factor, base, suffix, format) \
	{ .name = label, .var = value, .unit = suffix, .mul = factor, .add = base, .count = n, .style = format }
static const SetItem_t SET_ITEMS[] = {
	CHOICES("BACKLIGHT",  RAW(SET_BACKLIGHT), 9, L_BACKLIGHT),
	CHOICES("BEEP",       RAW(SET_BEEP),      2, L_ONOFF),
	NUMBER("TX TIMEOUT",  RAW(SET_TOT),     13,  15,   0, "S",  SET_NUMBER_OFF),
	CHOICES("BUSY LOCK",  RAW(SET_BCL),       2, L_ONOFF),
	CHOICES("ROGER",      RAW(SET_ROGER),     2, L_ONOFF),
	CHOICES("TAIL ELIM",  RAW(SET_STE),       2, L_ONOFF),
	NUMBER("RPT TAIL",    RAW(SET_RPT_CLEAR), 11, 100, 0, "MS", SET_NUMBER),
	CHOICES("PTT ID",     RAW(SET_PTT_ID),    4, L_PTTID),
	CHOICES("SIDETONE",   RAW(SET_DTMF_MON),  4, L_SIDETONE),
	CHOICES("VOX",        RAW(0x3A),          2, L_ONOFF),
	NUMBER("VOX LEVEL",   RAW(0x02),          9,   1,   1, "",    SET_NUMBER),
	NUMBER("VOX DELAY",   RAW(0x20),         16, 100, 500, "MS",  SET_NUMBER),
	NUMBER("DTMF HOLD",   RAW(0x39),          8,   1,   3, "S",   SET_NUMBER),
	CHOICES("AUTO LOCK",  RAW(SET_AUTO_LOCK), 2, L_ONOFF),
	CHOICES("MENU EXIT",  RAW(0x21),          11, L_MENU_EXIT),
	CHOICES("SHOW A AS",  &s_display[0],       4, L_DISP),             /* name, frequency, number, or name + frequency */
	CHOICES("SHOW B AS",  &s_display[1],       4, L_DISP),
	CHOICES("BATTERY",    &s_batt_show,       3, L_BATT),
	CHOICES("SLEEP",      &s_sleep_set,       SLEEP_N, L_SLEEP),
	CHOICES("BAT SAVE",   &s_bsave,           4, L_BSAVE),
	BUTTON("= PRESS", K_EQ),
	BUTTON("= DOUBLE", K_EQ2),
	BUTTON("= HOLD", K_EQHOLD),
	CHOICES("LOCK PTT",   &s_lock_ptt,        2, L_ONOFF),
	BUTTON("LAMP PRESS", K_LAMP),
	BUTTON("A/B HOLD", K_AB),
	BUTTON("V/M HOLD", K_VM),
	BUTTON("MENU HOLD", K_MENU),
	CHOICES("AM FIX",     &s_am_fix,          2, L_ONOFF),           /* row 28 */
	CHOICES("BLUETOOTH",  &s_bt_on,           2, L_ONOFF),           /* row 29 */
	CHOICES("CHG SLEEP",  &s_chg_sleep,       2, L_ONOFF),           /* row 30 */
	NUMBER("MIC GAIN",    &gRadioMicTrim,    31,   1,  15, "",   SET_SIGNED),   /* row 31: what is sent: -15..+15 chip steps (0.5 dB each) off the calibrated gain */
	CHOICES("MIC METER",  &s_mic_on,          2, L_ONOFF),           /* row 32: the bar on the bottom line while transmitting */
	CHOICES("AWAKE LED",  &s_awake_led,       2, L_ONOFF),           /* row 33: the green LED blinks every 5 s while the radio is awake */
	CHOICES("SKIP TIME",  &s_skip_time,       4, L_SKIP_TIME),       /* row 34: applies to newly skipped entries */
	CHOICES("BRIGHTNESS", &gBacklightLevel,   BACKLIGHT_LEVELS, L_BRIGHT),  /* row 35 */
};
#undef NUMBER
#undef BUTTON
#undef CHOICES
#undef RAW
#define SET_COUNT  ((int)(sizeof SET_ITEMS / sizeof SET_ITEMS[0]))
#define M_SETEND   (M_SET0 + SET_COUNT)  /* first item after the setting bytes */
#define M_BATT     (M_SET0 + 17)
#define M_SLEEP    (M_SET0 + 18)
#define M_BSAVE    (M_SET0 + 19)
#define M_EQ_PRESS (M_SET0 + 20)
#define M_EQ_DBL   (M_SET0 + 21)
#define M_EQ_HOLD  (M_SET0 + 22)
#define M_LOCKPTT  (M_SET0 + 23)
/* Items are numbered by position (draw_menu), so one left out of the build leaves no gap in the numbers. */
#define M_SLEEPNOW M_SETEND             /* sleep at once */
#if KEYTEST_ENABLE
#define M_KEYTEST  (M_SLEEPNOW + 1)
#define M_TASKS    (M_KEYTEST + 1)
#else
#define M_TASKS    (M_SLEEPNOW + 1)     /* no KEY TEST in this build (features.mk ENABLE_KEYTEST) */
#endif
#define M_BTNMAP   (M_TASKS + 1)         /* the BUTTON MAP page */
#define M_ABOUT    (M_BTNMAP + 1)
#define M_NORMAL   (M_ABOUT + 1)         /* the normal menu: items 1..M_NORMAL */
/* Hidden items, after the normal ones: shown only when the radio was switched on with = held (the update mode's key
 * without PTT-A), which opens the menu at the first of them. They go again when the menu is left. */
#define M_REGION   M_NORMAL
#define M_TXLOCK   (M_NORMAL + 1)
#define M_PCINST   (M_NORMAL + 2)        /* PC INSTALL (app/updater.h): set by the radio's own keys only */
#define M_BATRST   (M_NORMAL + 3)        /* BATT RESET: forget the learned full voltage (a new battery) */
#define M_COUNT    (M_NORMAL + 4)

static bool s_menu_hidden;               /* the hidden items are in the list */

/* Sections (Sean, 2026-11-24): the first page lists them, with ABOUT at the bottom; items are numbered on from one
 * section to the next, so a number typed on any page goes straight to its item. CHANNEL holds what a channel keeps
 * (SAVE CH writes it), and squelch. The hidden items (REGION, TX LOCK, PC INSTALL) are the last of SYSTEM. */
#define SI(n) (M_SET0 + (n))             /* SET_ITEMS row n */
#define BT_ROW (MON_ENABLE && BT_LE_ENABLE)  /* BLUETOOTH ON/OFF, before the Bluetooth apps */
static const uint8_t SEC_CH[] = { M_FREQ, M_CHNAME, M_RXTONE, M_TXTONE, M_SHIFT, M_OFFSET, M_POWER, M_BW, M_MOD,
                                  M_STEP, M_SQL, M_SCANADD, M_CHSAVE, M_CHDEL };
static const uint8_t SEC_SCAN[] = { M_AB, M_MEM, M_DW, M_SCAN, M_SCANMODE, M_SCANLO, M_SCANHI, M_TSCAN, M_TSCANSAVE, M_ZONE, SI(34) };
static const uint8_t SEC_TX[] = { SI(2), SI(3), SI(4), SI(5), SI(6), SI(7), SI(8), SI(9), SI(10), SI(11), SI(12), SI(32) };
static const uint8_t SEC_SYS[] = { M_VOL, SI(31), SI(1), SI(0), SI(35), SI(15), SI(16), M_BATT, M_BSAVE, M_SLEEP, SI(30), SI(33), M_SLEEPNOW, SI(13), M_LOCKPTT, SI(28),
                                   SI(14), M_NAME, M_BTNMAP, M_TASKS, M_HOME,
#if KEYTEST_ENABLE
                                   M_KEYTEST,
#endif
                                   M_REGION, M_TXLOCK, M_PCINST, M_BATRST };
#define HIDDEN_N 4                       /* the hidden items at the end of SEC_SYS */
static const uint8_t SEC_KEYS[] = { M_EQ_PRESS, M_EQ_DBL, M_EQ_HOLD, SI(24), SI(25), SI(26), SI(27) };

/* APPS and BLUETOOTH: one row per app found in flash (module/loader.h); menu ids M_APP0 + n, the radio apps first,
 * then the Bluetooth ones, which have their own top-level section (Sean, 2026-11-27) */
#define M_APP0     M_COUNT

static const AppDef_t *menu_app(int id)          /* the app of a menu id, or 0 */
{
	int n = id - M_APP0, r = MODULES_Count(false);

	return n < 0 ? 0 : n < r ? MODULES_At(false, n) : MODULES_At(true, n - r);
}
typedef struct {
	const char    *name;
	const uint8_t *items;                /* the menu ids, or 0: the apps */
	uint8_t        n;
	uint8_t        bt;                   /* the apps under BLUETOOTH */
} Section_t;
static const Section_t SECTIONS[] = {
	{ "CHANNEL",  SEC_CH,   sizeof SEC_CH, 0 },
	{ "SCAN",     SEC_SCAN, sizeof SEC_SCAN, 0 },
	{ "TRANSMIT", SEC_TX,   sizeof SEC_TX, 0 },
	{ "APPS",      0, 0, 0 },
	{ "BLUETOOTH", 0, 0, 1 },
	{ "SYSTEM",   SEC_SYS,  sizeof SEC_SYS, 0 },     /* the hidden items are at its end */
	{ "BUTTON MAP", SEC_KEYS, sizeof SEC_KEYS, 0 },  /* a page of SYSTEM's, not on the first one */
};
#define SEC_COUNT ((int)(sizeof SECTIONS / sizeof SECTIONS[0]))
#define SEC_MAP    (SEC_COUNT - 1)       /* BUTTON MAP */
#define SEC_SYSTEM (SEC_COUNT - 2)
#define SEC_TOP    SEC_MAP               /* how many are on the first page, before ABOUT */
static int8_t  s_menu_sec = -1;          /* the section open; -1 = the first page */
static uint8_t s_menu_page_sel;          /* the first page's selected row (SEC_TOP = ABOUT) */
static bool    s_menu_del;               /* an app is about to be deleted: MENU does it (EXIT held on it) */
static const char *s_menu_say;           /* what came of it, until the next key */
static bool    s_menu_rst;               /* BATT RESET asks: MENU does it */
static uint8_t s_menu_num, s_menu_num_len;   /* an item number being typed */

/* row r of section sec: its menu id */
static uint8_t sec_item(int sec, int r)
{
	const Section_t *t = &SECTIONS[sec];
	if (t->bt && BT_ROW && r-- == 0)
		return SI(29);
	return t->items ? t->items[r] : (uint8_t)(M_APP0 + (t->bt ? MODULES_Count(false) : 0) + r);
}

static int sec_len(int sec)
{
	if (!SECTIONS[sec].items)
		return MODULES_Count(SECTIONS[sec].bt) + (SECTIONS[sec].bt ? BT_ROW : 0);
	return SECTIONS[sec].n - (sec == SEC_SYSTEM && !s_menu_hidden ? HIDDEN_N : 0);
}

static int sec_first_num(int sec)
{
	int n = 1;
	for (int i = 0; i < sec; i++)
		n += sec_len(i);
	return n;
}

static int menu_total(void)
{
	return sec_first_num(SEC_COUNT) - 1;
}

static int sec_row(int sec, int id)              /* the row of item id in sec, or 0 */
{
	for (int r = 0; r < (SECTIONS[sec].items ? SECTIONS[sec].n : sec_len(sec)); r++)
		if (sec_item(sec, r) == id)
			return r;
	return 0;
}


/* an app that can be deleted is selected */
static bool menu_on_app(void)
{
	ModRow_t r;

	return s_menu_sec >= 0 && s_menu_sel >= M_APP0 && menu_app(s_menu_sel) && MODULES_RowOf(menu_app(s_menu_sel), &r);
}

static const char *menu_name(int i)
{
	if (i < M_SET0)
		return MENU_NAMES[i];
	if (i < M_SETEND)
		return SET_ITEMS[i - M_SET0].name;
	if (i >= M_APP0)
		return menu_app(i) ? menu_app(i)->name : "";
	switch (i) {
#if KEYTEST_ENABLE
	case M_KEYTEST: return "KEY TEST";
#endif
	case M_SLEEPNOW: return "SLEEP NOW";
	case M_ABOUT:   return "ABOUT";
	case M_TASKS:   return "TASK MANAGER";
	case M_BTNMAP:  return "BUTTON MAP";
	case M_REGION:  return "REGION";
	case M_TXLOCK:  return "TX LOCK";
	case M_PCINST:  return "PC INSTALL";
	case M_BATRST:  return "BATT RESET";
	default:        return "";
	}
}

/* BUTTON MAP's choices: KA_IDS, then the apps in the radio as the menu lists them (those with numbers it has room for) */
#define KA_APP_MAX 127u                 /* 39 until 1.0.18 (6 bits); the whole byte is in MODE_REC now */

static bool mode_save(void)
{
#if SETTINGS_ENABLE_SAVE
	uint8_t a = (uint8_t)s_vfo_mode[0], b = (uint8_t)s_vfo_mode[1];
	uint8_t r[CHANNEL_SIZE] = { 'M', a, b, (uint8_t)('M' + a + b), (uint8_t)(s_vfo_mode[0] >> 8), (uint8_t)(s_vfo_mode[1] >> 8) }, was[CHANNEL_SIZE];
	bool same = true;

	for (unsigned i = 0; i < K_COUNT; i++)
		r[6u + i] = (uint8_t)(s_key_act[i] + 1u);
	r[6u + K_COUNT] = 'K';
	r[14] = s_zone[0];
	r[15] = s_zone[1];
	r[16] = 'Z';
	for (unsigned i = 0; i < K_COUNT; i++)
		r[17u + i] = s_key_sub[i];       /* which of the app's shortcuts */
	r[17u + K_COUNT] = 'S';
	r[25] = s_one;
	r[26] = 'V';
	r[27] = s_skip_time;
	r[28] = 'T';
	r[29] = (uint8_t)((s_display[0] == 3u ? 1u : 0u) | (s_display[1] == 3u ? 2u : 0u));
	r[30] = (uint8_t)~r[29];
	r[31] = 'D';
	EXTFLASH_Read(MODE_REC, was, sizeof was);
	for (unsigned i = 0; i < sizeof was; i++)
		same = same && was[i] == r[i];
	return gAppsFlashOk && (same || STORE_Put(MODE_REC, r) == 0);
#else
	return true;
#endif
}

/* a key's action in the settings' 6 bits: + 1, or 0 (the default) when it doesn't fit; the whole byte is in MODE_REC */
static unsigned key6(uint8_t a) { return a + 1u <= 63u ? a + 1u : 0u; }

/* BUTTON MAP's keys from the record, over the 6 bits of the settings (an app over id 39). c: the 6-bit codes the settings
 * have; a key whose code isn't what the record would have written was changed since by an older system: that one wins. */
static void keys_load(const uint8_t c[])
{
	uint8_t k[K_COUNT + 1u];

	if (!gAppsFlashOk)
		return;
	EXTFLASH_Read(MODE_REC + 6u, k, sizeof k);
	if (k[K_COUNT] != 'K')
		return;
	for (unsigned i = 0; i < K_COUNT; i++)
		if (k[i] && k[i] != 0xFFu && k[i] - 1u <= KA_APP0 + KA_APP_MAX && key6((uint8_t)(k[i] - 1u)) == c[i])
			s_key_act[i] = (uint8_t)(k[i] - 1u);
	{
		uint8_t sub[K_COUNT + 1u];

		EXTFLASH_Read(MODE_REC + 17u, sub, sizeof sub);
		if (sub[K_COUNT] == 'S')
			for (unsigned i = 0; i < K_COUNT; i++)
				if (sub[i] <= 4u && k[i] && s_key_act[i] == (uint8_t)(k[i] - 1u))
					s_key_sub[i] = sub[i];
	}
}
/* The apps' part of the choices: each app, then its shortcuts. Walks to position want (-1: none), or to the choice
 * (action, sub) when action is not 0. Returns the position found, or -1 - how many there are. */
static int ka_walk(int want, uint8_t action, uint8_t sub, uint8_t *act_out, uint8_t *sub_out, char *label)
{
	const AppDef_t *a;
	int at = 0;

	for (int i = 0; (a = menu_app(M_APP0 + i)) != 0; i++) {
		char names[20];
		uint8_t id = MODULES_Id(a);
		unsigned count;

		if (id > KA_APP_MAX)
			continue;
		count = MODULES_Shortcuts(id, names);
		for (unsigned k = 0, p = 0; k <= count; k++, at++) {
			if (at == want || (action && action == KA_APP0 + id && sub == k)) {
				if (act_out)
					*act_out = (uint8_t)(KA_APP0 + id);
				if (sub_out)
					*sub_out = (uint8_t)k;
				if (label) {                     /* "APP", or "APP NAME" */
					unsigned n = 0;

					for (; a->name[n] && n < 12u; n++)
						label[n] = a->name[n];
					if (k) {
						label[n++] = ' ';
						for (unsigned q = p; q < sizeof names && names[q] && n < 25u; q++)
							label[n++] = names[q];
					}
					label[n] = 0;
				}
				return at;
			}
			if (k)                               /* past the name just passed */
				while (p < sizeof names - 1u && names[p++])
					;
		}
	}
	return -1 - at;
}

static int ka_apps(void) { return -1 - ka_walk(-1, 0, 0, 0, 0, 0); }

static int set_count(const SetItem_t *it)
{
	return it->style == SET_KEYS ? KA_N + ka_apps() : it->count;
}


static const char *set_label(const SetItem_t *it, uint8_t v, char *b)
{
	char *p;

	if (it->style == SET_KEYS && v >= KA_N) {
		static char label[26];

		return ka_walk(v - KA_N, 0, 0, 0, 0, label) >= 0 ? label : "";
	}
	if (it->style == SET_CHOICES || it->style == SET_KEYS)
		return it->list[v];
	if (it->style == SET_NUMBER_OFF && !v)
		return "OFF";
	if (it->style == SET_SIGNED) {
		int n = (int)v - (int)it->add;

		p = b;
		if (n)
			*p++ = n < 0 ? '-' : '+';
		p = put_num(p, (unsigned)(n < 0 ? -n : n));
		*p = 0;                          /* put_num does not end the text */
		return b;
	}
	p = put_num(b, (unsigned)(it->add + it->mul * v));
	copy_text(p, it->unit, 4);
	return b;
}

/* Presentation puts channel number before frequency. Swapping 1/2 in either direction
 * leaves stored display values and the private NAME + FREQ preference unchanged. */
static uint8_t display_order(uint8_t value)
{
	return value == 1 ? 2 : value == 2 ? 1 : value;
}

static int set_index(const SetItem_t *it)        /* -1: an app that is not in the radio (now) */
{
	if (it->style == SET_KEYS) {
		uint8_t sub = s_key_sub[it->var - s_key_act];
		int i = KA_N;

		while (--i >= 0 && KA_IDS[i] != *it->var)
			;
		if (i >= 0 || *it->var < KA_APP0)
			return i;
		i = ka_walk(-1, *it->var, sub, 0, 0, 0);
		if (i < 0 && sub)                    /* the app is there, that shortcut of it no more */
			i = ka_walk(-1, *it->var, 0, 0, 0, 0);
		return i < 0 ? -1 : KA_N + i;
	}
	uint8_t value = *it->var < it->count ? *it->var : 0;
	return it->list == L_DISP ? display_order(value) : value;
}

static void set_to(const SetItem_t *it, int i)
{
	if (it->style == SET_KEYS) {
		uint8_t act = KA_NONE, sub = 0;

		if (i < KA_N)
			act = KA_IDS[i];
		else
			(void)ka_walk(i - KA_N, 0, 0, &act, &sub, 0);
		*it->var = act;
		s_key_sub[it->var - s_key_act] = sub;
		return;
	}
	if (it->var == &s_display[0] || it->var == &s_display[1])
		display_set((unsigned)(it->var - s_display), display_order((uint8_t)i));
	else
		*it->var = (uint8_t)i;
}

static const char *set_value(const SetItem_t *it, char *b)
{
	int i = set_index(it);
	return i < 0 ? "NO SUCH APP" : set_label(it, (uint8_t)i, b);
}

static void bt_switch(void);

static void set_changed(const SetItem_t *it)
{
	if (it->var == &gStock.raw[0x3A])
		VOX_Reset();
	if (it->var == &s_bt_on)
		bt_switch();
	if (it->style == SET_KEYS)
		RADIO_Monitor(false);            /* a monitor left on by the old action ends */
}

/* Repeater shift: the TX frequency follows the RX one at a fixed offset. s_offset keeps the offset while the shift
 * is off, so turning it back on finds it again. */
static uint32_t s_offset;                /* 10 Hz */
static int      s_ch_pick = -1;          /* SAVE CH: the slot being chosen, 0-based */
static bool     s_ch_typed;              /* a digit was typed in SAVE CH or OFFSET since the row was opened */

static int vfo_shift(void)
{
	if (gVfo.rx_only || !gVfo.tx_freq || gVfo.tx_freq == gVfo.freq)
		return 0;
	return gVfo.tx_freq > gVfo.freq ? 1 : -1;
}

static uint32_t vfo_offset(void)
{
	int sh = vfo_shift();
	return sh > 0 ? gVfo.tx_freq - gVfo.freq : sh < 0 ? gVfo.freq - gVfo.tx_freq : s_offset;
}

static void shift_set(int dir)
{
	if (!s_offset)
		s_offset = gVfo.freq < 30000000u ? 60000u : 500000u;    /* 600 kHz on 2 m, 5 MHz on 70 cm */
	gVfo.rx_only = false;
	if (dir > 0)
		gVfo.tx_freq = gVfo.freq + s_offset;
	else if (dir < 0 && gVfo.freq > s_offset)
		gVfo.tx_freq = gVfo.freq - s_offset;
	else
		gVfo.tx_freq = 0;
}

/* a new RX frequency keeps the shift */
static void vfo_retune(uint32_t f)
{
	int sh = vfo_shift();

	s_offset = vfo_offset();
	gVfo.freq = f;
	if (sh)
		shift_set(sh);
}

/* CH NAME editing: up to 16 characters (radio name remains 12), the cursor, and the characters UP/DOWN step through */
static char    s_name_buf[CHANNEL_NAME_MAX + 1u];
static int8_t  s_name_cur;
static TextEntry_t s_name_te;            /* the channel name being typed (ui/textentry.h) */
/* FREQUENCY typed in the menu: kHz digits so far */
static uint32_t s_freq_khz;
static uint8_t  s_freq_n;

static bool scan_range(uint32_t *lo, uint32_t *hi);
static void scan_range_set(bool low, uint32_t mhz);


static const char *const L_MOD[] = { "AUTO", "FM", "AM", "USB" };
static const char *const L_TSAVE[] = { "RX+TX", "RX", "TX" };
static const char *const L_SCANMODE[] = { "TIME", "CARRIER", "SEARCH" };
static const char *const L_AB[] = { "A", "B" };
static const char *const L_MEM[] = { "VFO", "CHANNELS" };
static const char *const L_BW[] = { "WIDE", "NARROW", "BROADCAST" };
static const char *const L_SHIFT[] = { "OFF", "+", "-" };
/* OFF: no transmitting on this channel or VFO (Sean: a per-channel TX inhibit); kept as stock's receive-only channel, TX
 * frequency FF FF FF FF, which CHIRP shows as duplex "off". The same as SHIFT's RX ONLY. */
static const char *const L_POWER[] = { "HIGH", "LOW", "OFF" };
static int power_index(void) { return gVfo.rx_only ? 2 : gVfo.power == POWER_LOW; }
static uint8_t tsave_index(void) { return gStock.raw[0x2B] <= 2 ? gStock.raw[0x2B] : 0; }
static uint8_t scanmode_index(void) { return gStock.raw[SET_SCAN_MODE] <= 2 ? gStock.raw[SET_SCAN_MODE] : 1; }
static uint8_t bw_index(void) { return bc_mode(&gVfo) ? 2 : gVfo.narrow ? 1 : 0; }
/* WIDE, NARROW, and BROADCAST where the FM receiver reaches (64-108 MHz) */
static uint8_t bw_count(void) { return APP_FM_ENABLE && gVfo.freq >= BCAST_MIN && gVfo.freq <= BCAST_MAX ? 3 : 2; }

static bool naming(void) { return s_menu_edit && (s_menu_sel == M_CHNAME || s_menu_sel == M_NAME); }

static bool home_open(void);
static const char *menu_value(int i, char *b)
{
	if (i >= M_SET0 && i < M_SETEND)
		return set_value(&SET_ITEMS[i - M_SET0], b);
	if (i >= M_APP0)
		return menu_app(i) ? "OPEN" : "";
	switch (i) {
	case M_AB:      return L_AB[s_active ? 1 : 0];
	case M_DW:      return L_WATCH[watch_mode()];
	case M_MEM:     return L_MEM[s_mr ? 1 : 0];
	case M_SCAN:    return "START";
	case M_SCANLO: case M_SCANHI: {
		uint32_t lo, hi;
		if (!scan_range(&lo, &hi))
			return "ALL";
		copy_text(put_num(b, (unsigned)((i == M_SCANLO ? lo : hi) / 100000u)), " MHZ", 5);
		return b;
	}
	case M_TSCAN:   return "START";
	case M_TSCANSAVE: return L_TSAVE[tsave_index()];
	case M_SCANMODE: return L_SCANMODE[scanmode_index()];
	case M_SQL:     return UI_FormatDec(b, gVfo.squelch, 1);
	case M_VOL:     return UI_FormatDec(b, gVfo.volume, 2);
	case M_STEP:    return fmt_step(b, RADIO_Step());
	case M_BW:      return L_BW[bw_index()];
	case M_MOD:     return mode_name(s_mode[s_active]) ? mode_name(s_mode[s_active]) : L_MOD[gVfo.mod];
	case M_RXTONE:  return TONE_Format(b, gVfo.rx_tone);
	case M_TXTONE:  return TONE_Format(b, gVfo.tx_tone);
	case M_SHIFT:   return gVfo.rx_only ? "RX ONLY" : vfo_shift() > 0 ? "+" : vfo_shift() < 0 ? "-" : "OFF";
	case M_OFFSET: {                     /* MHz.kHz */
		uint32_t o = vfo_offset();
		char *p = put_num(b, (unsigned)(o / 100000u));
		o = (o / 100u) % 1000u;
		*p++ = '.';
		*p++ = (char)('0' + o / 100u);
		*p++ = (char)('0' + o / 10u % 10u);
		*p++ = (char)('0' + o % 10u);
		*p = 0;
		return b;
	}
	case M_POWER:   return L_POWER[power_index()];
#if SETTINGS_ENABLE_SAVE
	case M_CHSAVE: {
		Channel_t c;
		int n = s_menu_edit ? s_ch_pick : (s_mr ? s_ch : -1);
		char *p;
		if (n < 0)
			return s_xf_ok ? "PICK" : "NO FLASH";
		p = put_num(b, (unsigned)n + 1u);
		if (s_menu_edit)
			copy_text(p, CHANNEL_Load((uint16_t)n, &c) ? " USED" : " NEW", 6);
		else
			*p = 0;
		return b;
	}
	case M_CHDEL: {
		char *p;
		if (!s_mr || s_ch < 0)
			return "-";
		p = put_num(b, (unsigned)s_ch + 1u);
		if (s_menu_edit)
			copy_text(p, " SURE?", 7);
		else
			*p = 0;
		return b;
	}
	case M_SCANADD: {
		Channel_t c;
		if (!s_mr || s_ch < 0 || !CHANNEL_Load((uint16_t)s_ch, &c))
			return "-";
		return c.scan ? "ON" : "OFF";
	}
#else
	case M_CHSAVE: case M_CHDEL: case M_SCANADD: return "NO SAVE";
#endif
	case M_SLEEPNOW: case M_BTNMAP: return "PRESS MENU";
	case M_NAME:
		return s_menu_edit ? s_name_buf : gRadioName;
	case M_HOME:
		return HOME_NameAt(HOME_Index());
	case M_ZONE:
		if (!s_zones)
			return "NO ZONES";
		if (!s_mr)
			return "VFO: NONE";
		if (!zone_of(s_active))
			return "ALL";
		ZONES_Name(zone_of(s_active) - 1u, b);
		return b;
	case M_CHNAME:
		if (s_menu_edit)
			return s_name_buf;
		if (!s_mr || s_ch < 0)
			return "VFO: NONE";
		return s_ch_name[0] ? s_ch_name : "NO NAME";
	case M_FREQ:
		if (s_menu_edit && s_freq_n) {       /* "145.5__" while typing */
			uint32_t v = s_freq_khz;
			for (int k = 0; k < 7; k++)
				b[k] = k == 3 ? '.' : '_';
			b[7] = 0;
			for (int k = s_freq_n - 1; k >= 0; k--) {   /* the digits typed, from the last one back */
				b[k < 3 ? k : k + 1] = (char)('0' + v % 10u);
				v /= 10u;
			}
			return b;
		}
		return UI_FormatFreq(b, gVfo.freq);
	case M_ABOUT:   return VERSION_Show();
	case M_REGION:  return TXLOCK_RegionName(TXLOCK_Region());
	case M_TXLOCK:  return TXLOCK_ModeName(TXLOCK_Mode(), TXLOCK_Region());
	case M_PCINST:  return gUpdAuto >= 2u ? "APPS+SYS" : gUpdAuto ? "APPS" : "ASK";
	case M_BATRST: {                     /* the voltage that reads 100 % now: "FULL 8.2V" */
		uint8_t t = (uint8_t)((uint32_t)BATTERY_Full() * 435u / 1000u);

		copy_text(b, "FULL 0.0V", 10);
		b[5] = (char)('0' + t / 10u);
		b[7] = (char)('0' + t % 10u);
		return b;
	}
	default:        return "";
	}
}

static void channel_show(int n);

#if SETTINGS_ENABLE_SAVE
/* the working VFO as a channel record (the name kept when the slot had one) */
static int channel_write(int n)
{
	Channel_t c, old;
	bool had = CHANNEL_Load((uint16_t)n, &old);

	if (gVfo.freq > FREQ_SAVED_MAX || (!gVfo.rx_only && gVfo.tx_freq > FREQ_SAVED_MAX))
		return -1;
	for (int i = 0; i < 13; i++)
		c.name[i] = had ? old.name[i] : 0;
	c.rx = gVfo.freq;
	c.tx = gVfo.rx_only ? 0 : gVfo.tx_freq ? gVfo.tx_freq : gVfo.freq;
	c.rx_tone = gVfo.rx_tone;
	c.tx_tone = gVfo.tx_tone;
	c.low_power = gVfo.power == POWER_LOW;
	c.narrow = gVfo.narrow;
	c.scan = had ? old.scan : true;
	c.ptt_id = gVfo.ptt_id;
	c.has_ext = true;                    /* the channel's own modulation, mode, step and squelch */
	c.mode = (uint8_t)s_mode[s_active];
	c.mode_idx = (uint8_t)(s_mode[s_active] >> 8);
	c.mod = (uint8_t)gVfo.mod;
	c.step = gVfo.step;
	c.squelch = gVfo.squelch;
	return CHANNEL_Save((uint16_t)n, &c);
}

#if SETTINGS_ENABLE_SAVE
/* A channel's change not written yet. A held key steps a setting about ten times a second, and each write can erase the
 * 4 KB sector of 128 channels: the change waits here until no key is held (save_tick), or until a channel is loaded.
 * Only what the keys change is held, not the name: .ram2 has no room for a whole record (.bss is full). .ram2 is not
 * cleared at start-up: APP_Init clears it. */
#define CHAN_HEAD offsetof(Channel_t, name)
static struct { bool due; uint8_t mode_idx; uint16_t n; uint8_t head[CHAN_HEAD]; } s_chan __attribute__((section(".ram2.chan")));

/* channel n as it will be: what is in the flash, with a change still waiting on top */
static bool channel_read(uint16_t n, Channel_t *c)
{
	if (!CHANNEL_Load(n, c))
		return false;
	if (s_chan.due && s_chan.n == n) {
		for (unsigned i = 0; i < CHAN_HEAD; i++)
			((uint8_t *)c)[i] = s_chan.head[i];
		c->mode_idx = s_chan.mode_idx;
	}
	return true;
}

static void channel_flush(void)
{
	Channel_t c;

	if (!s_chan.due)
		return;
	if (channel_read(s_chan.n, &c))
		(void)CHANNEL_Save(s_chan.n, &c);
	s_chan.due = false;
}
#endif

/* In channel mode, squelch, step and modulation changed: into the channel shown, at once or when the key is let go, so
 * they are that channel's and not the side's (a channel saved before 1.0.14, or by CHIRP, gets them the first time).
 * Sean, 2026-12-03: "squelch is following the vfo and not the channel". */
static void channel_keep_as(bool power)
{
#if SETTINGS_ENABLE_SAVE
	Channel_t c;

	if (!s_mr || s_ch < 0)
		return;
	if (s_chan.due && s_chan.n != (uint16_t)s_ch)
		channel_flush();
	if (!channel_read((uint16_t)s_ch, &c))
		return;
	if (power) {                         /* POWER: HIGH, LOW or OFF (receive only: tx 0; back on, it transmits on rx) */
		c.low_power = gVfo.power == POWER_LOW;
		if (gVfo.rx_only)
			c.tx = 0;
		else if (!c.tx)
			c.tx = gVfo.tx_freq ? gVfo.tx_freq : gVfo.freq;
	}
	c.has_ext = true;
	c.mode = (uint8_t)s_mode[s_active];
	c.mode_idx = (uint8_t)(s_mode[s_active] >> 8);
	c.mod = (uint8_t)gVfo.mod;
	c.step = gVfo.step;
	c.squelch = gVfo.squelch;
	s_chan.n = (uint16_t)s_ch;
	for (unsigned i = 0; i < CHAN_HEAD; i++)
		s_chan.head[i] = ((const uint8_t *)&c)[i];
	s_chan.mode_idx = c.mode_idx;
	s_chan.due = true;
	if (s_key_held == KEY_INVALID)
		channel_flush();
#else
	(void)power;
#endif
}

static void channel_keep(void) { channel_keep_as(false); }

/* a name typed: the channel's or the radio's. 0: kept */
static const char *put_name(int id, const char *v)
{
	Channel_t c;
	int n = 0;
	int max = id == M_NAME ? 12 : CHANNEL_NAME_MAX;

	for (; v[n]; n++)
		if (n >= max || v[n] < 32 || v[n] > 126)
			return max == 12 ? "12 letters at most" : "16 letters at most";
	while (n && v[n - 1] == ' ')
		n--;
	if (id == M_NAME)
		return NAME_Set(v) ? "the flash did not take it" : 0;
	if (!CHANNEL_Load((uint16_t)s_ch, &c))
		return "no channel there";
#if CHANNEL_NAMES16
	if (CHANNEL_Rename((uint16_t)s_ch, v)) return "the flash did not take it";
	(void)CHANNEL_LoadName((uint16_t)s_ch, s_ch_name);
	return 0;
#else
	for (int j = 0; j < 13; j++) s_ch_name[j] = c.name[j] = j < n ? v[j] : 0;
	return CHANNEL_Save((uint16_t)s_ch, &c) ? "the flash did not take it" : 0;
#endif
}

static int first_free_channel(void)
{
	Channel_t c;
	for (int n = 0; n < (int)CHANNEL_COUNT; n++)
		if (!CHANNEL_Load((uint16_t)n, &c))
			return n;
	return 0;
}
#endif

static unsigned watch_mode(void) { return gStock.raw[SET_DUAL_WATCH] ? 2u : s_one ? 0u : 1u; }

/* MENU, SCAN, ZONE after it has chosen z (0 is all channels): the selected side, and its channel when that
 * channel is not in the zone. */
static void zone_apply(unsigned z)
{
	s_zone[s_active] = (uint8_t)z;
	if (z && !ZONES_Has(z - 1u, (unsigned)s_ch))
		channel_show(ZONES_Next(z - 1u, s_ch, +1));
	if (s_mr && SCAN_Active()) scan_map();
}

/* Leaving VFO mode: the VFO as it is, for V/M to come back to. */
static void vfo_keep(void)
{
	if (!s_mr) {
		s_vfo_keep[s_active] = gVfo;
		s_vfo_kept[s_active] = true;
	}
}

static void menu_change(int i, int dir)
{
	if (i >= M_SET0 && i < M_SETEND) {
		const SetItem_t *it = &SET_ITEMS[i - M_SET0];
		int n = set_count(it), at = set_index(it);
		set_to(it, ((at < 0 ? 0 : at) + n + (dir ? dir : 1)) % n);
		set_changed(it);
		return;
	}
	switch (i) {
	case M_HOME: {
		int n = HOME_Choices();
		HOME_Set(HOME_IdAt((HOME_Index() + n + (dir < 0 ? -1 : 1)) % n));
		s_home_skip = false;             /* chosen now: it counts from now */
		break;
	}
	case M_ZONE: {                       /* the next zone that has a channel, and all of them */
		unsigned z = zone_of(s_active);
		if (!s_zones || !s_mr) {
			RADIO_Beep(400, 120);
			return;
		}
		do
			z = (z + s_zones + 1u + (dir < 0 ? -1 : 1)) % (s_zones + 1u);
		while (z && ZONES_Next(z - 1u, -1, +1) < 0);
		zone_apply(z);
		break;
	}
	case M_NAME: case M_CHNAME:          /* the last character, through what a name may have (ui/textentry.c) */
		TEXT_Key(&s_name_te, dir > 0 ? KEY_UP : KEY_DOWN, SYSTEM_Ms());
		s_name_cur = (int8_t)(s_name_te.len < s_name_te.max ? s_name_te.len : s_name_te.max - 1);
		return;
	case M_FREQ: {                       /* one step, on the step grid */
		uint32_t st = RADIO_Step(), f = gVfo.freq - gVfo.freq % st;
		f = dir > 0 ? f + st : f - st;
		s_freq_n = 0;
		if (f >= FREQ_MIN && f <= FREQ_MAX)
			vfo_retune(f);
		break;
	}
	case M_REGION:                       /* fixed by the build: no change */
		if (TXLOCK_RegionFixed())
			RADIO_Beep(400, 120);
		else
			TXLOCK_Set(TXLOCK_Mode(), (Region_t)((TXLOCK_Region() + REGION_COUNT + dir) % REGION_COUNT));
		return;
	case M_TXLOCK: {                     /* the next mode this build and region have */
		int m = TXLOCK_Mode();
		do
			m = (m + TXL_COUNT + (dir ? dir : 1)) % TXL_COUNT;
		while (!TXLOCK_Available((TxLock_t)m, TXLOCK_Region()));
		TXLOCK_Set((TxLock_t)m, TXLOCK_Region());
		return;
	}
	case M_PCINST:
		if (KEYBOARD_Poll() == KEY_INVALID)      /* a key pressed over the link does not count */
			RADIO_Beep(400, 120);
		else
			gUpdAuto = (uint8_t)((gUpdAuto + (dir < 0 ? 2u : 1u)) % 3u);
		return;
	case M_MEM: {
		static int16_t ch_last[2] = { -1, -1 };   /* the channel each side was on before VFO mode (1.0.20: always 1) */
		if (!s_mr)
			vfo_keep();
		else
			ch_last[s_active] = (int16_t)s_ch;
		s_mr = s_xf_ok && !s_mr;
		if (s_mr) {
			int c = s_ch >= 0 ? s_ch : ch_last[s_active];
			channel_show(CHANNEL_Next(c < 0 ? -1 : c - 1, +1));
		}
		else if (s_vfo_kept[s_active]) {     /* where the VFO was, not the channel's frequency */
			uint8_t volume = gVfo.volume;
			gVfo = s_vfo_keep[s_active];
			gVfo.volume = volume;
			s_mode[s_active] = s_vfo_mode[s_active];
			s_ch = -1;
			s_ch_name[0] = 0;
		} else {
			gVfo.tx_freq = 0;
			gVfo.rx_only = false;
			s_mode[s_active] = s_vfo_mode[s_active];
		}
		break;
	}
	case M_AB:
		side_switch();
		return;
	case M_DW: {
		unsigned m = (watch_mode() + 3u + (unsigned)(dir ? dir : 1)) % 3u;
		gStock.raw[SET_DUAL_WATCH] = m == 2u;
		s_one = m == 0u;
		mode_save();
		s_redraw = true;
		break;
	}
	case M_TSCANSAVE:
		gStock.raw[0x2B] = (uint8_t)((tsave_index() + 3 + dir) % 3);
		break;
	case M_SCANLO: case M_SCANHI: {      /* 1 MHz a step; past either end of the receiver: the whole range */
		uint32_t lo, hi;
		bool on = scan_range(&lo, &hi);
		uint32_t mhz = (i == M_SCANLO ? (on ? lo : FREQ_MIN) : (on ? hi : FREQ_GAP_LO)) / 100000u;
		scan_range_set(i == M_SCANLO, mhz + (uint32_t)dir);
		return;
	}
	case M_SCANMODE:
		gStock.raw[SET_SCAN_MODE] = (uint8_t)((scanmode_index() + 3 + dir) % 3);
		break;
	case M_SQL:   gVfo.squelch = (uint8_t)((gVfo.squelch + 10 + dir) % 10); channel_keep(); break;
	case M_VOL:   gVfo.volume = (uint8_t)((gVfo.volume + 16 + dir) % 16); break;
	case M_STEP:  gVfo.step = (uint8_t)((gVfo.step + RADIO_StepCount + dir) % RADIO_StepCount); channel_keep(); break;
	case M_BW: {
		int n = bw_count();
		int i = bw_index();
		i = (i + n + dir) % n;
		gVfo.wfm = i == 2;
		if (i < 2)
			gVfo.narrow = i == 1;
		break;
	}
	case M_MOD: {                        /* AUTO, FM, AM, USB, then the modes of apps */
		int n = 4 + mode_count(), k = mode_index(s_mode[s_active]);
		uint16_t m;
		k = ((k >= 0 ? 4 + k : (int)gVfo.mod) + n + dir) % n;
		if (k < 4) {
			gVfo.mod = (Modulation_t)k;
			s_mode[s_active] = 0;
		} else if ((m = mode_at(k - 4, 0)) != 0) {
			gVfo.mod = MOD_FM;
			s_mode[s_active] = m;
		}
		if (!s_mr) {
			s_vfo_mode[s_active] = s_mode[s_active];
			mode_save();
		} else
			channel_keep();
		break;
	}
	case M_RXTONE: gVfo.rx_tone = TONE_Step(gVfo.rx_tone, dir); break;
	case M_TXTONE: gVfo.tx_tone = TONE_Step(gVfo.tx_tone, dir); break;
	case M_SHIFT: {                      /* OFF, +, - */
		int sh = vfo_shift();
		int next = dir > 0 ? (sh == 0 ? 1 : sh == 1 ? -1 : 0) : (sh == 0 ? -1 : sh == -1 ? 1 : 0);
		s_offset = vfo_offset();
		gVfo.rx_only = false;
		if (next)
			shift_set(next);
		else
			gVfo.tx_freq = 0;
		break;
	}
	case M_OFFSET: {                     /* 100 kHz a step */
		int sh = vfo_shift();
		s_offset = vfo_offset();
		if (dir > 0 && s_offset < 10000000u - 10000u)
			s_offset += 10000u;
		else if (dir < 0)
			s_offset = s_offset > 10000u ? s_offset - 10000u : 0;
		if (sh)
			shift_set(sh);
		break;
	}
	case M_POWER:
		if (!dir)                        /* the POWER key: HIGH / LOW only */
			gVfo.power = gVfo.power == POWER_LOW ? POWER_HIGH : POWER_LOW;
		else {
			int k = (power_index() + (dir < 0 ? 2 : 1)) % 3;
			gVfo.rx_only = k == 2;
			if (k < 2)
				gVfo.power = k ? POWER_LOW : POWER_HIGH;
		}
		channel_keep_as(true);           /* the channel's own (Sean, 2026-12-03: OFF was gone after leaving it) */
		break;
#if SETTINGS_ENABLE_SAVE
	case M_CHSAVE:
		if (s_ch_pick < 0)
			s_ch_pick = 0;
		s_ch_pick = (s_ch_pick + (int)CHANNEL_COUNT + dir) % (int)CHANNEL_COUNT;
		return;
#endif
	default: break;
	}
	RADIO_Apply();
}

static void draw_menu(void)
{
	UiMenu_t m;
	char b[14];
	char ver[12];
	char rng[SEC_TOP][8];                /* 48 bytes on the stack, once per draw: .data and .bss fill the RAM region to its end (__bss_end = 0x22000) */
	char *p;

	m.edit = s_menu_edit != 0;
	m.note = 0;
	m.warn = false;
	m.cursor = -1;
	m.corner_warn = s_menu_num_len != 0;
	for (int r = 0; r < UI_MENU_ROWS; r++) {
		m.name[r] = m.right[r] = 0;
		m.num[r] = 0;
		m.hidden[r] = false;
	}
	if (s_menu_sec < 0) {                /* the first page: the sections with their number ranges, then ABOUT */
		m.title = "MENU";
		m.count = (uint8_t)(SEC_TOP + 1);
		m.sel = s_menu_page_sel;
		for (int i = 0; i < SEC_TOP; i++) {
			int a = sec_first_num(i);
			p = put_num(rng[i], (unsigned)a);
			*p++ = '-';
			*put_num(p, (unsigned)(a + sec_len(i) - 1)) = 0;
		}
		m.top = UI_MenuTop(m.sel);
		for (int r = 0; r < UI_MENU_ROWS && m.top + r < m.count; r++) {
			int i = m.top + r;
			m.name[r] = i < SEC_TOP ? SECTIONS[i].name : "ABOUT";
			m.right[r] = i < SEC_TOP ? rng[i] : 0;
		}
		if (m.sel < SEC_TOP) {             /* "14 ITEMS" */
			copy_text(put_num(b, (unsigned)sec_len(m.sel)), " ITEMS", 7);
			m.value = b;
		} else
			m.value = VERSION_Show();
	} else {
		const Section_t *sec = &SECTIONS[s_menu_sec];
		int first = sec_first_num(s_menu_sec);
		m.title = sec->name;
		m.count = (uint8_t)sec_len(s_menu_sec);
		m.sel = (uint8_t)sec_row(s_menu_sec, s_menu_sel);
		m.top = UI_MenuTop(m.sel);
		for (int r = 0; r < UI_MENU_ROWS && m.top + r < m.count; r++) {
			int id = sec_item(s_menu_sec, m.top + r);
			m.name[r] = menu_name(id);
			m.num[r] = (uint8_t)(first + m.top + r);
			m.hidden[r] = id == M_REGION || id == M_TXLOCK || id == M_PCINST || id == M_BATRST;
		}
		m.value = menu_value(s_menu_sel, b);
		if (s_menu_sel >= M_APP0 && menu_app(s_menu_sel)) {   /* the version, small */
			ModRow_t r;
			bool mod = MODULES_RowOf(menu_app(s_menu_sel), &r);
			if (mod && r.ver) {
				copy_text(ver, "V", 2);
				p = put_num(ver + 1, r.ver >> 8);
				*p++ = '.';
				*put_num(p, r.ver & 255u) = 0;
				m.note = ver;
			} else if (!mod)
				m.note = VERSION_Show();
		}
		if (s_menu_rst) {
			m.value = "RESET?";
			m.note = "MENU YES   EXIT NO";
			m.warn = true;
		} else if (s_menu_del) {
			m.value = "DELETE?";
			m.note = "MENU YES   EXIT NO";
			m.warn = true;
		} else if (s_menu_say) {
			m.value = s_menu_say;
			m.note = 0;
		}
		if (naming())
			m.cursor = s_name_cur;
		if (naming() && !s_menu_num_len) {   /* ABC or 123 in the corner */
			const char *q = TEXT_ModeName(&s_name_te);
			p = m.corner;
			while (*q)
				*p++ = *q++;
			*p = 0;
			m.corner_warn = true;
			UI_MenuDraw(&m, s_redraw);
			return;
		}
		m.corner_warn |= s_menu_sel == M_REGION || s_menu_sel == M_TXLOCK || s_menu_sel == M_PCINST || s_menu_sel == M_BATRST;
	}
	p = m.corner;
	if (s_menu_num_len) {                /* the number being typed */
		p = put_num(p, s_menu_num);
		*p++ = '_';
		*p = 0;
	} else if (s_menu_sec >= 0) {        /* NN/MM */
		char n[4];                       /* not b: the value is in it ("74" in place of every setting, Sean, 2026-11-28) */
		const char *q = UI_FormatDec(n, (uint32_t)(sec_first_num(s_menu_sec) + m.sel), 2);
		*p++ = q[0]; *p++ = q[1]; *p++ = '/';
		q = UI_FormatDec(n, (uint32_t)menu_total(), 2);
		*p++ = q[0]; *p++ = q[1]; *p = 0;
	} else
		*p = 0;
	UI_MenuDraw(&m, s_redraw);
}

/* A key wants the menu drawn now. If a whole screen is due anyway (s_redraw), it is left to the main loop, which draws it
 * once at the end of the tick. Before, a page change was drawn here and then again there, both times whole, and the
 * screen flickered (2026-12-05). */
static void menu_show(void)
{
	if (!s_redraw)
		draw_menu();
}
/* ------------------------------------------------------------------------------------------- keys */
static void go(Screen_t s)
{
	if (s == SCREEN_MAIN) {
		if (naming())
			s_menu_edit = 0;             /* a name being typed is dropped */
		TEXT_End();
		s_menu_hidden = false;           /* the hidden items go with the menu */
		s_menu_sec = -1;                 /* the menu opens at its first page */
		s_menu_num_len = 0;
	}
	s_menu_del = s_menu_rst = false;
	s_menu_say = 0;
	s_screen = s;
	s_redraw = true;
}

static void freq_step(int dir)
{
	uint32_t st = RADIO_Step();
	uint32_t f = gVfo.freq - gVfo.freq % st;

	if (dir > 0)
		f += st;
	else if (f == gVfo.freq)
		f -= st;
	if (f > FREQ_GAP_LO && f < FREQ_GAP_HI)
		f = dir > 0 ? FREQ_GAP_HI : FREQ_GAP_LO;
	if (f < FREQ_MIN || f > FREQ_MAX) {
		RADIO_Beep(400, 80);
		return;
	}
	vfo_retune(f);
	RADIO_Apply();
}

/* Show channel slot n (0-based): its frequencies, tones, power and width go into the VFO. */
/* channel n into gVfo, the receiver not tuned yet */
static bool channel_set(int n)
{
	Channel_t ch;

#if SETTINGS_ENABLE_SAVE
	channel_flush();                     /* what is read now includes a change still waiting */
#endif
	if (n < 0 || !CHANNEL_Load((uint16_t)n, &ch)) {
		RADIO_Beep(400, 120);
		return false;
	}
	s_ch = n;
#if CHANNEL_NAMES16
	(void)CHANNEL_LoadName((uint16_t)n, s_ch_name);
#else
	for (int i = 0; i < 13; i++) s_ch_name[i] = ch.name[i];
#endif
	gVfo.freq = ch.rx;
	gVfo.tx_freq = ch.tx;
	gVfo.rx_only = ch.tx == 0;
	gVfo.rx_tone = ch.rx_tone;
	gVfo.tx_tone = ch.tx_tone;
	gVfo.power = ch.low_power ? POWER_LOW : POWER_HIGH;
	gVfo.ptt_id = ch.ptt_id;
	gVfo.narrow = ch.narrow;
	gVfo.wfm = false;
	gVfo.mod = ch.has_ext ? (Modulation_t)ch.mod : MOD_AUTO;   /* the memory's, not the side's (Sean) */
	s_mode[s_active] = (uint16_t)(ch.mode | (ch.mode ? ch.mode_idx : 0u) << 8);
	/* A channel without its own (from CHIRP, the CPS or stock) takes the side's VFO's, not the last channel's */
	const Vfo_t *own = s_vfo_kept[s_active] ? &s_vfo_keep[s_active] : &gVfo;
	gVfo.step = ch.has_ext && ch.step < RADIO_StepCount ? ch.step : own->step;
	gVfo.squelch = ch.has_ext && ch.squelch <= 9u ? ch.squelch : own->squelch;
	return true;
}

static void channel_show(int n)
{
	if (channel_set(n))
		RADIO_Apply();
}

/* app/memory.h: an app's writes to the memory channels. The channel on the screen follows. */
static bool memory_put(uint16_t n, const Channel_t *ch)
{
#if SETTINGS_ENABLE_SAVE
	if (!s_xf_ok || n >= CHANNEL_COUNT || PROGRAM_Busy() || RADIO_State() == RADIO_TX)
		return false;
	if (ch) {
		if (!FREQ_OK(ch->rx) || ch->rx > FREQ_SAVED_MAX || (ch->tx && (!FREQ_OK(ch->tx) || ch->tx > FREQ_SAVED_MAX)))
			return false;
		if (CHANNEL_Save(n, ch) != 0)
			return false;
	} else if (CHANNEL_Delete(n) != 0) {
		return false;
	}
	if (s_mr && s_ch == (int)n) {
		int next = ch ? (int)n : CHANNEL_Next(s_ch, +1);

		if (next >= 0) {
			channel_show(next);
		} else {                           /* no channel left: back to VFO */
			s_mr = false;
			s_ch = -1;
			gVfo.tx_freq = 0;
			gVfo.rx_only = false;
			RADIO_Apply();
		}
	}
	if (s_mr && SCAN_Active()) scan_map();
	return true;
#else
	(void)n;
	(void)ch;
	return false;
#endif
}

bool APP_MemorySave(uint16_t n, const Channel_t *ch) { return ch && memory_put(n, ch); }
bool APP_MemoryRemove(uint16_t n) { return memory_put(n, 0); }

/* app/zone.h. set is the selected side only: switch sides on the main screen to change the other. */
#if SETTINGS_ENABLE_SAVE
static void save_soon(void);
#endif

unsigned APP_Zone(unsigned side)
{
	return side < 2u ? zone_of(side) : 0u;
}

bool APP_ZoneSet(unsigned zone)
{
	if (!s_zones || !s_mr || zone > s_zones || (zone && ZONES_Next(zone - 1u, -1, +1) < 0))
		return false;
	zone_apply(zone);
#if SETTINGS_ENABLE_SAVE
	save_soon();
#endif
	return true;
}

static void entry_finish(void)
{
	if (s_mr) {
		uint32_t n = 0;
		for (int i = 0; i < s_entry_len; i++)
			n = n * 10 + (uint32_t)(s_entry[i] - '0');
		s_entry_len = 0;
		changed();
		channel_show(n >= 1 && n <= CHANNEL_COUNT ? (int)n - 1 : -1);
		return;
	}
	uint32_t f = 0;                      /* 10 Hz units: the MHz and five decimals */

	for (int i = 0; i < (s_entry_dot ? s_entry_dot : 3) + 5; i++)
		f = f * 10 + (uint32_t)(i < s_entry_len ? s_entry[i] - '0' : 0);
	s_entry_len = 0;
	if (!FREQ_OK(f)) {
		RADIO_Beep(400, 120);
		changed();
		return;
	}
	vfo_retune(f);
	RADIO_Apply();
	changed();
}

/* A frequency with 3 decimals or more is taken after ENTRY_DONE_MS without a key. Any other part of an entry is dropped
 * after ENTRY_DROP_MS, the shortest MENU time-out: while it stays, the radio does not sleep, save, lock or watch the
 * other side. */
#define ENTRY_DONE_MS 1500u
#define ENTRY_DROP_MS 5000u

static void entry_tick(void)
{
	if (!s_entry_len)
		return;
	if (!s_mr && s_entry_len >= (s_entry_dot ? s_entry_dot : 3) + 3 && gAppsUptimeMs - s_entry_t >= ENTRY_DONE_MS)
		entry_finish();                  /* "146520" and a pause, as before; more decimals keep it open */
	else if (gAppsUptimeMs - s_entry_t >= ENTRY_DROP_MS) {
		s_entry_len = 0;
		changed();
	}
}

/* ------------------------------------------------------------------------------------------- tone scan
 * As the stock tone scan: the chip's sub-audio scan, read every 100 ms; a result read twice in a row is kept, in
 * the receive tone, the transmit tone or both by stock setting 0x2B (0 both, 1 receive, 2 transmit). */
static void tscan_start(void)
{
	SCAN_Stop();
	gVfo.rx_tone = 0;                    /* no tone squelch while looking */
	RADIO_Apply();
	BK4819_CssScanStart();
	s_tscan = true;
	s_tscan_last = s_tscan_ms = 0;
	s_tscan_same = 0;
	s_entry_len = 0;
}

static void tscan_stop(void)
{
	if (!s_tscan)
		return;
	s_tscan = false;
	RADIO_Apply();                       /* REG_51 back to the VFO's own tone */
}

static void tscan_tick(void)
{
	uint32_t v;
	uint16_t t = 0;

	if (!s_tscan || (s_tscan_ms += APP_TICK_MS) < 100u)
		return;
	s_tscan_ms = 0;
	switch (BK4819_CssScanRead(&v)) {
	case BK4819_TONE_CTCSS: t = TONE_FromCtcss(v); break;
	case BK4819_TONE_DCS_N: t = TONE_FromDcsWord(v); break;
	default: break;
	}
	if (!t) {
		s_tscan_same = 0;
		return;
	}
	s_tscan_same = t == s_tscan_last ? (uint8_t)(s_tscan_same + 1) : 1;
	s_tscan_last = t;
	if (s_tscan_same < 2)
		return;
	if (gStock.raw[0x2B] != 2)
		gVfo.rx_tone = t;
	if (gStock.raw[0x2B] != 1)
		gVfo.tx_tone = t;
	tscan_stop();
	RADIO_Beep(1200, 120);
}

/* ------------------------------------------------------------------------------------------- scanning */
/* The VFO scan limits, whole MHz (stock setting bytes 0x2C-0x2F). False: no limits, the whole receive range. That is the
 * case when they are 0, out of order, beyond the receiver, or stock's own 400-470 default, which nobody asked for
 * (issue 137: a scan limit of one's own is back, and the default is the whole range). */
static bool scan_range(uint32_t *lo, uint32_t *hi)
{
	uint32_t l = (uint32_t)(gStock.raw[0x2C] | gStock.raw[0x2D] << 8), h = (uint32_t)(gStock.raw[0x2E] | gStock.raw[0x2F] << 8);

	if (!l || h <= l || h > FREQ_GAP_LO / 100000u || l < FREQ_MIN / 100000u || (l == 400 && h == 470))
		return false;
	*lo = l * 100000u;
	*hi = h * 100000u;
	return true;
}

/* One end of it, whole MHz. Past an end of the receiver (or typed as 0) it is the whole range; refused (a low beep) where it
 * would cross the other end. */
static void scan_range_set(bool low, uint32_t mhz)
{
	uint32_t lo, hi;

	if (!mhz) {                          /* 0: the whole range */
		gStock.raw[0x2C] = gStock.raw[0x2D] = gStock.raw[0x2E] = gStock.raw[0x2F] = 0;
		return;
	}
	if (scan_range(&lo, &hi)) {
		lo /= 100000u;
		hi /= 100000u;
	} else {
		lo = FREQ_MIN / 100000u;
		hi = FREQ_GAP_LO / 100000u;
	}
	if (low)
		lo = mhz;
	else
		hi = mhz;
	if (lo < FREQ_MIN / 100000u || hi > FREQ_GAP_LO / 100000u) {
		lo = hi = 0;
	} else if (lo >= hi) {
		RADIO_Beep(400, 80);
		return;
	}
	gStock.raw[0x2C] = (uint8_t)lo;
	gStock.raw[0x2D] = (uint8_t)(lo >> 8);
	gStock.raw[0x2E] = (uint8_t)hi;
	gStock.raw[0x2F] = (uint8_t)(hi >> 8);
}

/* Fast scanning (ENABLE_FAST_SCAN; the idea is OneOfEleven's on the UV-K5, Sean, 2026-11-28): the frequencies are
 * only looked at for their level (RADIO_Probe*, about 4 ms each, SWEEP_N a tick) until one reaches the squelch's
 * level; there the receiver is set up in full and the squelch and tone decide as ever. The channels with the scan
 * flag are noted once when the scan starts, so the empty ones cost nothing. */
#ifndef FAST_SCAN
#define FAST_SCAN 1
#endif
#define SWEEP_N 4
static bool    s_sweep;                  /* looking from one to the next, the receiver held by RADIO_Probe* */
static uint8_t s_scan_map[CHANNEL_COUNT / 8u + 1u] __attribute__((section(".ram2.scanmap")));
/* Cache the zone's filled channels too: fallback and progress need no per-hop zone/flash reads.
 * Ordinary RAM, not the nearly full RAM2 region. Rebuilt on scan start and explicit memory/zone/side changes. */
static uint8_t s_scan_zone[CHANNEL_COUNT / 8u + 1u];
static bool s_scan_fallback;
static uint16_t s_scan_wait;             /* ms waited for a tone on a carrier */
/* Session channel bitmap and a shared 10-slot pool for VFO skips / timed channels.
 * Keep map/f/n in the scan's hot path; timer work runs separately once a second. */
static ScanSkip_t s_skip __attribute__((section(".ram2.scanskip")));

static void skip_clear(void)
{
	SCANSKIP_Clear(&s_skip, SYSTEM_Ms());
}

static bool skipped(uint32_t f)
{
	for (unsigned i = 0; i < s_skip.n; i++)
		if (s_skip.f[i] == f)
			return true;
	return false;
}

static bool skip_this(void)
{
	unsigned minutes = s_skip_time * 5u;
	uint32_t now = SYSTEM_Ms();
	return s_mr ? s_ch >= 0 && SCANSKIP_Channel(&s_skip, (unsigned)s_ch, minutes, now)
	            : SCANSKIP_Frequency(&s_skip, gVfo.freq, minutes, now);
}

static void sweep_end(void)
{
	if (!s_sweep)
		return;
	s_sweep = false;
	if (RADIO_State() != RADIO_TX)
		RADIO_ProbeEnd();                /* on gVfo */
}

static void scan_map(void)
{
	unsigned z = zone_of(s_active);
	s_scan_fallback = false;
	for (unsigned n = 0; n < CHANNEL_COUNT; n++) {
		Channel_t ch;
		uint8_t bit = (uint8_t)(1u << (n & 7u));
		bool filled = CHANNEL_Load((uint16_t)n, &ch) && (!z || ZONES_Has(z - 1u, n));
		s_scan_map[n >> 3] &= (uint8_t)~bit;
		s_scan_zone[n >> 3] &= (uint8_t)~bit;
		if (filled) {
			s_scan_zone[n >> 3] |= bit;
			if (ch.scan)
				s_scan_map[n >> 3] |= bit;
		}
	}
}

/* Ordinal in the current eligible list, not an animation or a count of displayed frames.
 * Called only on a display refresh; reads RAM, never the receiver or channel/zone flash. */
static void scan_progress(UiMain_t *v)
{
	v->scan_pos = v->scan_total = 0;
	if (!v->scan || v->scan_hold || v->side[v->active].state != UI_STATE_IDLE || v->entry[0])
		return;
	if (s_mr) {
		const uint8_t *map = s_scan_fallback ? s_scan_zone : s_scan_map;
		for (unsigned i = 0; i < sizeof s_scan_map; i++) {
			unsigned bits = map[i] & (uint8_t)~s_skip.map[i];
			for (unsigned bit = 0; bits; bit++, bits >>= 1) {
				if (!(bits & 1u)) continue;
				v->scan_total++;
				if ((int)(i * 8u + bit) <= s_ch) v->scan_pos++;
			}
		}
	}
	/* The scan panel reserves its header for the complete zone name. Normal RX restores its usual label. */
	if (!s_mr || !zone_of(s_active))
		copy_text(v->side[v->active].label, s_mr ? "MEMORY" : "VFO", sizeof v->side[0].label);
}

/* the next frequency or channel into gVfo; false: there is none (the scan is over) */
static bool scan_next(void)
{
	if (s_mr) {
		unsigned z = zone_of(s_active);
		/* in a zone: its SCAN ADD channels, or, when it has none, all of its channels */
		for (unsigned pass = 0; pass < (z ? 2u : 1u); pass++) {
			int n = s_ch;
			for (unsigned i = 0; i < CHANNEL_COUNT; i++) {
				n = (n + (int)CHANNEL_COUNT + SCAN_Dir()) % (int)CHANNEL_COUNT;
				uint8_t want = pass ? s_scan_zone[n >> 3] : s_scan_map[n >> 3];
				if (!((want & ~s_skip.map[n >> 3]) >> (n & 7) & 1u))
					continue;
				if (channel_set(n)) {
					s_scan_fallback = pass != 0;
					return true;
				}
			}
		}
		SCAN_Stop();                     /* no channel to scan */
		RADIO_Beep(400, 150);
		return false;
	}
	/* The whole receive range, one end to the other and round again, stepping over the gap (Sean, 2026-12-16: a VFO
	 * scan is not held in a part of it), or between SCAN FROM and SCAN TO when they are set (issue 137). */
	uint32_t slo = 0, shi = 0, st = RADIO_Step(), f = gVfo.freq - gVfo.freq % st;
	bool ranged = scan_range(&slo, &shi);

	if (ranged && (gVfo.freq < slo || gVfo.freq > shi))
		f = SCAN_Dir() > 0 ? slo - st : shi + st;      /* from outside: in at the near end */
	for (unsigned i = 0; i <= SKIP_F; i++) {
		if (SCAN_Dir() > 0)
			f += st;
		else
			f = f > FREQ_MIN ? f - st : 0u;
		if (ranged) {
			if (f < slo || f > shi)
				f = SCAN_Dir() > 0 ? slo : shi;
		} else {
			if (f > FREQ_GAP_LO && f < FREQ_GAP_HI)
				f = SCAN_Dir() > 0 ? FREQ_GAP_HI : FREQ_GAP_LO;
			if (f < FREQ_MIN || f > FREQ_MAX)
				f = SCAN_Dir() > 0 ? FREQ_MIN : FREQ_MAX;
		}
		if (!skipped(f))
			break;
	}
	vfo_retune(f);
	return true;
}

static void scan_hop(void)
{
	s_scan_wait = 0;
	if (!FAST_SCAN || !gVfo.squelch) {   /* squelch 0 is always open: nothing to look for */
		if (scan_next())
			RADIO_Apply();
		return;
	}
	if (!s_sweep) {
		RADIO_ProbeBegin();
		s_sweep = true;
	}
	for (int i = 0; i < SWEEP_N && s_sweep; i++) {
		if (!scan_next() || bc_mode(&gVfo) || RADIO_ProbeHit()) {
			sweep_end();                 /* tuned in full: the squelch decides */
			SCAN_Found(!bc_mode(&gVfo) && gVfo.mod != MOD_USB && !RADIO_IsAm());
		}
	}
}

/* A level hit is only a candidate. FM with no hardware squelch opening can leave sooner; once a carrier
 * appears, retain the full check and the existing tone allowance. Quiet fast probes never enter here. */
static void scan_tick(void)
{
	if (RADIO_OverlayOn() || !SCAN_Active())
		return;
	if (s_sweep) {
		scan_hop();
		return;
	}
	bool carrier = RADIO_Carrier();
	if (carrier)
		SCAN_Carrier();
	if (!SCAN_Holding() && RADIO_State() == RADIO_RX && gVfo.rx_tone && s_scan_wait < 400u && carrier)
		s_scan_wait = (uint16_t)(s_scan_wait + APP_TICK_MS);
	else {
		SCAN_SetTick(APP_TICK_MS);
		if (SCAN_Tick(RADIO_State() == RADIO_RX_OPEN) == SCAN_HOP)
			scan_hop();
	}
}

/* Shared by keypad 0 and BUTTON MAP, including = PRESS and = DOUBLE. */
static void temp_skip(void)
{
	if (!SCAN_Holding()) {
		note("SCAN NOT HOLDING", COLOR_INFO);
		return;
	}
	if (!skip_this()) {
		note("SKIP LIST FULL", COLOR_WARN);
		return;
	}
	SCAN_Skip();
	scan_hop();
	note("SKIPPED (1 UNDOES)", COLOR_INFO);
}

static uint32_t s_scan_from;             /* where the scan started: frequency, and channel (-1 in VFO mode) */
static int      s_scan_from_ch = -1;

static void scan_start(int dir)
{
	uint8_t m = gStock.raw[SET_SCAN_MODE];

	SCANSKIP_Tick(&s_skip, SYSTEM_Ms()); /* catch up after sleep/TX, before the first candidate */
	if (!SCAN_Active()) {
		if (s_mr)
			scan_map();
		s_scan_from = gVfo.freq;
		s_scan_from_ch = s_mr ? s_ch : -1;
	}

	SCAN_Start(dir, (ScanResume_t)(m <= 2 ? m : 1), APP_TICK_MS);
	s_entry_len = 0;
}

static void scan_turn(int dir)
{
	SCAN_SetDir(dir);
	if (SCAN_Holding()) {
		SCAN_Skip();
		scan_hop();
	}
}

void APP_Scan(int dir)
{
	if (!dir)
		SCAN_Stop();
	else if (SCAN_Active())
		scan_turn(dir);
	else if (RADIO_State() != RADIO_TX) {
		scan_start(dir);
		s_app_scan = true;
	}
}

int  APP_Scanning(void) { return !SCAN_Active() ? 0 : SCAN_Holding() ? 2 : 1; }
const char *APP_Dtmf(void) { return s_dtmf; }   /* dtmf_tick's: what the main screen's bottom line shows (app/menu.h) */
bool APP_IsHome(void) { return home_open(); }

/* The squelch held open while the key just pressed stays down (eq_tick ends it at the let-go): an app's MONITOR key */
void APP_Monitor(void)
{
	if (s_key_held != KEY_INVALID && RADIO_State() != RADIO_TX) {
		s_mon_held = s_key_held;
		RADIO_Monitor(true);
	}
}

/* An app's way into the radio's menu (app/menu.h): it then returns APPS_EXIT, and app_result opens it there. */
bool APP_MenuOpen(const char *section, int id)
{
	if (s_screen != SCREEN_APP || !section)
		return false;
	for (int sec = 0; sec < SEC_COUNT; sec++) {
		const char *a = SECTIONS[sec].name, *b = section;
		while (*a && *a == *b)
			a++, b++;
		if (*a || *b)
			continue;
		if (id < 0) {
			s_go_row = sec_len(sec) ? sec_item(sec, 0) : 0;
		} else {
			int i = 0;
			while (i < sec_len(sec) && sec_item(sec, i) != id)
				i++;
			if (i == sec_len(sec) || id == M_REGION || id == M_TXLOCK || id == M_HOME)
				return false;
			s_go_row = (uint8_t)id;
		}
		s_go_sec = (int8_t)sec;
		return true;
	}
	return false;
}

/* The key lock, for the * hold and for an app (app/menu.h): SET 0 or 1 sets it, -1 only reads. -> the state */
int APP_KeyLock(int set)
{
	if (set >= 0 && set != gStock.raw[SET_KEY_LOCK]) {
		gStock.raw[SET_KEY_LOCK] = (uint8_t)set;
		note(set ? "KEYS LOCKED" : "KEYS UNLOCKED", COLOR_WARN);
		RADIO_Beep(set ? 800 : 1200, 60);
#if SETTINGS_ENABLE_SAVE
		save_soon();
#endif
		s_idle_ms = 0;
	}
	return gStock.raw[SET_KEY_LOCK];
}

static void key_action(uint8_t a);
static void key_do(int k);
#if SETTINGS_ENABLE_SAVE
static void save_soon(void);
#endif
static void app_open(const AppDef_t *a);

/* The flashlight key, on every screen: off, on, strobe (stock 0x01E537C8: RAM 0x198C0+2831, mod 3) */
static void lamp_step(void)
{
	s_lamp_mode = (uint8_t)((s_lamp_mode + 1u) % 3u);
	s_lamp_ms = 0;
	IO_Lamp(s_lamp_mode != 0);
}

/* Held, or F then the key, on the main screen: the UV-K5's (egzumer's) layout where this radio has the same thing,
 * our nearest feature where it hasn't (K5: 1 band, 4 frequency copy, 8 reverse, 9 call channel). Returns false for
 * a key with no second job, which then does its usual one. */
static bool key_fn(KEY_Code_t k, bool held)
{
	switch (k) {
	case KEY_1: {                        /* the next tuning step */
		static char t[16] = "STEP ";
		char b[12];
		menu_change(M_STEP, +1);
		copy_text(t + 5, fmt_step(b, RADIO_Step()), sizeof t - 5u);
		note(t, COLOR_INFO);
		changed();
#if SETTINGS_ENABLE_SAVE
		save_soon();
#endif
		return true;
	}
	case KEY_2: key_action(KA_AB); return true;
	case KEY_3: key_action(KA_VM); return true;
	case KEY_4: app_open(MODULES_Find(APP_FCOPY_ENABLE ? MOD_FCOPY : MOD_METER)); return true;   /* as the UV-K5 */
	case KEY_5: app_open(MODULES_Find(MOD_SPECTRUM)); return true;
	case KEY_6:
		key_action(KA_POWER);
		note(gVfo.power == POWER_LOW ? "POWER LOW" : "POWER HIGH", COLOR_INFO);
		return true;
	case KEY_7:                          /* VOX on / off (stock setting 0x3A): F then 7 only, never 7 held, which a
	                                      * slow 7 typed first did by accident (Sean, 2026-11-27) */
		if (held)
			return true;
		gStock.raw[0x3A] = gStock.raw[0x3A] == 1u ? 0u : 1u;
		VOX_Reset();
		note(gStock.raw[0x3A] ? "VOX ON" : "VOX OFF", COLOR_INFO);
#if SETTINGS_ENABLE_SAVE
		save_soon();
#endif
		return true;
	case KEY_8: key_action(KA_DW); return true;
	case KEY_9:
		key_action(KA_MONITOR);
		note(RADIO_MonitorOn() ? "MONITOR ON" : "MONITOR OFF", COLOR_INFO);
		return true;
	case KEY_0:
#if APP_FM_ENABLE
		if (MODULES_Find(MOD_FMRADIO))        /* FM RADIO: an app module since 1.0.22 */
			app_open(MODULES_Find(MOD_FMRADIO));
		else
			RADIO_Beep(400, 120);
#else
		RADIO_Beep(400, 120);
#endif
		return true;
	case KEY_HASH:                       /* held: scan (# tapped is F, taken before this) */
		if (held)
			key_action(KA_SCAN);
		return held;
	case KEY_STAR:                       /* F then *: the tone scan (K5: CTCSS / DCS scan); held is the key lock */
		if (!s_mr)
			tscan_start();
		return true;
	case KEY_ACT_AB: case KEY_ACT_VM: case KEY_ACT_MENU:
		if (held) {                      /* BUTTON MAP */
			int b = k == KEY_ACT_AB ? K_AB : k == KEY_ACT_VM ? K_VM : K_MENU;
			uint8_t a = s_key_act[b];
			if (a == KA_MONITOR) {
				s_mon_held = k;          /* open while held (eq_tick) */
				RADIO_Monitor(true);
			} else
				key_do(b);
			return true;
		}
		if (k == KEY_ACT_MENU)
			return false;
		key_action(k == KEY_ACT_AB ? KA_REVERSE : KA_TOVFO);
		return true;
	case KEY_ACT_UP: key_action(KA_SQL_UP); return true;
	case KEY_ACT_DOWN: key_action(KA_SQL_DOWN); return true;
	case KEY_ACT_EXIT: return true;      /* F off, nothing else */
	default: return false;
	}
}

static void key_main(KEY_Code_t k)
{
	int d;

	if (KEY_IS_LONG(k) && !s_entry_len && !s_tscan && !SCAN_Active()) {
		key_fn(KEY_BASE(k), true);
		return;
	}
	k = KEY_BASE(k);                     /* while typing or scanning, a held key is the key */
	d = KEY_Digit(k);
	if (s_fkey && !s_entry_len && !s_tscan && !SCAN_Active()) {
		s_fkey = false;
		if (key_fn(k, false))
			return;
	}

	if (s_tscan) {                       /* any key ends the tone scan */
		tscan_stop();
		return;
	}
	if (SCAN_Active()) {                 /* any key ends the scan; UP/DOWN go on that way */
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
			/* also from a signal it stopped on: off it without the skip list (0 is the skip). A new start stayed
			 * there and stopped on the same signal (issue 105; the fix is cvhviz's, from pull request 101). */
			scan_turn(k == KEY_ACT_UP ? +1 : -1);
		}
		else if (k == KEY_0) {           /* same action as a mapped side button */
			temp_skip();
		} else if (k == KEY_1) {
			skip_clear();
			note("SKIPS CLEARED", COLOR_INFO);
		} else {
			SCAN_Stop();
			if (k == KEY_ACT_EXIT) {         /* EXIT: back where the scan started; any other key keeps the find */
				if (s_mr && s_scan_from_ch >= 0)
					channel_show(s_scan_from_ch);
				else if (!s_mr) {
					vfo_retune(s_scan_from);
					RADIO_Apply();
				}
				note("SCAN CANCELLED", COLOR_DIM);
			}
		}
		return;
	}

	if (d >= 0) {
		if (!s_entry_len)
			s_entry_dot = 0;
		int m = s_entry_dot ? s_entry_dot : 3;
		if (s_entry_len < sizeof s_entry)
			s_entry[s_entry_len++] = (char)('0' + d);
		s_entry_t = gAppsUptimeMs;
		/* a channel: 3 digits; a frequency: 5 decimals (4 above 999 MHz, to fit the screen), or MENU, or a pause */
		if (s_entry_len == (s_mr ? 3 : m + (m > 3 ? 4 : 5)))
			entry_finish();
		return;
	}
	if (s_entry_len) {
		if (k == KEY_ACT_EXIT) {
			s_entry_len = 0;
			changed();
		} else if (k == KEY_STAR && !s_mr && !s_entry_dot && s_entry_len <= 4) {
			s_entry_dot = s_entry_len;       /* the point: "1296*5", "70*1" */
			s_entry_t = gAppsUptimeMs;
			changed();
		} else if (k == KEY_ACT_MENU)
			entry_finish();
		return;
	}
	if ((k == KEY_ACT_UP || k == KEY_ACT_DOWN) && s_mr)
		channel_show(ch_next(s_ch, k == KEY_ACT_UP ? +1 : -1));
	else if (k == KEY_ACT_UP)
		freq_step(+1);
	else if (k == KEY_ACT_DOWN)
		freq_step(-1);
	else if (k == KEY_ACT_MENU) {
		s_menu_edit = 0;
		s_menu_sec = -1;
		go(SCREEN_MENU);
	} else if (k == KEY_ACT_BW) {
		menu_change(M_BW, +1);           /* W, N, and WFM where the FM receiver reaches */
		RADIO_Apply();
	} else if (k == KEY_ACT_LAMP)
		lamp_step();
	else if (k == KEY_ACT_AB || k == KEY_ACT_VM) {
		menu_change(k == KEY_ACT_AB ? M_AB : M_MEM, 0);
		changed();
	}
}

bool gDebug = true;                      /* app/apps.h DEBUG_ON: only used in DEBUGGING builds */

/* MENU -> ABOUT: name, version and build; 1 opens SYSTEM INFO (ENABLE_APP_SYSINFO), any other key goes back to the
 * menu. In DEBUGGING builds MENU switches the
 * debugging aids on and off (Sean, 2026-11-27); kept with the settings (our byte 19). */
static void draw_about(void)
{
	ST7735S_FillRect(0, 0, 128, 128, COLOR_BG);
	UI_TitleBar("ABOUT", 0);
	UI_PrintString(FW_NAME, 22, 20, COLOR_ACCENT, COLOR_BG, 1);
	UI_PrintString("VERSION", 4, 38, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString(VERSION_Show(), 58, 38, COLOR_TEXT, COLOR_BG, 1);
	UI_PrintString("BUILD", 4, 52, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString(VERSION_Build(), 58, 52, COLOR_TEXT, COLOR_BG, 1);
	UI_PrintString("RADIO", 4, 66, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString(VERSION_Radio(), 4, 78, COLOR_TEXT, COLOR_BG, 1);
#if DEBUGGING
	UI_PrintString("DEBUG", 4, 94, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString(gDebug ? "ON " : "OFF", 58, 94, gDebug ? COLOR_WARN : COLOR_TEXT, COLOR_BG, 1);
	UI_PrintString("RESCUE", 4, 105, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString("*", 58, 105, COLOR_TEXT, COLOR_BG, 1);
	if (MODULES_Find(MOD_SYSINFO)) {
		UI_PrintString("INFO", 76, 105, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("1", 106, 105, COLOR_TEXT, COLOR_BG, 1);
	}
	UI_PrintString("MENU:DEBUG  ELSE:BACK", 0, 118, COLOR_DIM, COLOR_BG, 1);
#else
	UI_PrintString("RESCUE", 4, 94, COLOR_DIM, COLOR_BG, 1);   /* every build since 1.0.0 (Sean) */
	UI_PrintString("*", 76, 94, COLOR_TEXT, COLOR_BG, 1);
	if (MODULES_Find(MOD_SYSINFO)) {
		UI_PrintString("SYSTEM INFO", 4, 105, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("1", 76, 105, COLOR_TEXT, COLOR_BG, 1);
	}
	UI_PrintString("ANY KEY: BACK", 0, 118, COLOR_DIM, COLOR_BG, 1);
#endif
}

/* Restart into the boot ROM's USB download mode (the rescue mode), without the USB key. In every build, not only
 * debug ones (Sean, 2026-11-27). The AC695N's boot ROM
 * (dumped from Sean's radio, read 2026-11-27) checks 8 bytes of RAM at 0x10804 before booting: "usb" 0xED 0x63 0x81
 * 0x67 0xEF means USB download mode (another tag, "uart"..., the UART one); it clears the tag once read, so the
 * next power-on boots normally. The ROM restarts the chip itself by writing 0x10 to P33 register 0xA0 (P3_PR_PWR in
 * JieLi's public BR23 SDK). The PC must be on the radio's USB lines (the rescue cable) to see it. Not run on a
 * radio yet. */
static void reboot_to_rescue(void)
{
	CRASH_CleanOff();
	IRQ_GlobalOff();
	/* Sean, 2026-11-27: the first try restarted but the PC found nothing. Our cable UART had the USB pins (D+ / D-)
	 * and the USB controller off, and the soft reset may leave those as they are: give them back, and hold off a
	 * moment so the PC sees the line let go before the ROM starts its USB device. */
	UART_Release();
	/* one * does it all (Sean, 2026-11-27: no second press, no fixed wait): the lines let go for 1 s, then the
	 * restart */
	for (unsigned i = 0; i < 1000u; i++) {
		SYSTEM_WatchdogClear();
		SYSTEM_DelayUs(1000);
	}
	*(volatile uint32_t *)0x00010804u = 0xED627375u;   /* "usb" 0xED */
	*(volatile uint32_t *)0x00010808u = 0xEF678163u;
	P33_Write(0xA0u, 0x10u);
	for (;;)
		;
}

/* ------------------------------------------------------------------------------------------- apps (app/apps.h) */
static const AppDef_t *s_app;            /* the app open (SCREEN_APP) */

/* ---- for the apps (app/apps.h): the selected side, as the main screen's keys change it */
bool        APP_ChannelMode(void) { return s_mr; }
int         APP_Channel(void) { return s_mr ? s_ch : -1; }
const char *APP_ChannelName(void) { return s_ch_name; }

void APP_SetChannelMode(bool mr)
{
	if (mr != s_mr)
		menu_change(M_MEM, 0);
	RADIO_Apply();
}

void APP_Step(int dir)                   /* the next channel, or a frequency step */
{
	if (s_mr)
		channel_show(ch_next(s_ch, dir));
	else
		freq_step(dir);
}

bool APP_TuneChannel(int n)              /* 0-based; false if the slot is empty */
{
	if (!s_xf_ok || n < 0 || n >= (int)CHANNEL_COUNT || CHANNEL_Next(n - 1, +1) != n)
		return false;
	vfo_keep();
	s_mr = true;
	channel_show(n);
	return true;
}

bool APP_TuneFreq(uint32_t f)            /* VFO mode; false outside the receiver's range */
{
	if (!FREQ_OK(f))
		return false;
	if (s_mr)
		menu_change(M_MEM, 0);
	vfo_retune(f);
	RADIO_Apply();
	return true;
}

char         APP_Side(void) { return s_active ? 'B' : 'A'; }
const Vfo_t *APP_Vfo(void) { return s_peek ? &s_side[s_active].vfo : &gVfo; }
void         APP_OwnSide(void) { dw_end(); }

/* FREQ COPY's save, as the UV-K5's: the tone on receive and transmit, no shift, and (VFO) a step that fits. Called
 * while the app has the receiver: its leave tunes to the result. */
bool APP_CopySave(uint32_t f, uint16_t tone, int ch)
{
	Vfo_t keep = gVfo;

	if (!FREQ_OK(f))
		return false;
	if (ch < 0 && s_mr)
		menu_change(M_MEM, 0);           /* the VFO as it was, then the copy on it */
	gVfo.freq = f;
	gVfo.tx_freq = 0;
	gVfo.rx_only = false;
	gVfo.rx_tone = gVfo.tx_tone = tone;
	if (ch < 0) {
		s_ch = -1;
		if (f % RADIO_Steps[gVfo.step])
			gVfo.step = f % 250u ? 2 : 0;    /* 6.25 or 2.5 kHz */
		return true;
	}
#if SETTINGS_ENABLE_SAVE
	if (s_xf_ok && ch < (int)CHANNEL_COUNT && channel_write(ch) == 0) {
		gVfo = keep;
		vfo_keep();
		s_mr = true;
		channel_show(ch);
		return true;
	}
#endif
	gVfo = keep;
	return false;
}
static Screen_t s_app_from;              /* the menu or ABOUT (SYSTEM INFO): EXIT goes back there, else to the main screen */
static bool s_ptt_here;                  /* this PTT press transmits on the selected side (it left the spectrum) */

/* ---- receptions, for HEARD */
static struct {
	Reception_t h[HEARD_MAX];
	uint8_t n;
} s_heard __attribute__((section(".ram2.heard")));

/* when each channel and frequency was last heard, for the main screen: the 48 heard last */
#define SINCE_MAX 48u
typedef struct { uint32_t freq, end; int16_t ch; } Since_t;   /* end 0: free */
static Since_t s_since[SINCE_MAX] __attribute__((section(".ram2.since")));

void APP_HeardClear(void)
{
	s_heard.n = 0;
	for (unsigned i = 0; i < SINCE_MAX; i++)
		s_since[i].end = 0;
}

static void since_put(uint32_t freq, int ch, uint32_t now)
{
	Since_t *at = &s_since[0];

	for (unsigned i = 0; i < SINCE_MAX; i++) {
		Since_t *e = &s_since[i];
		if (e->end && e->freq == freq && e->ch == ch) {
			at = e;
			break;
		}
		if (e->end < at->end)
			at = e;                      /* a free one, or the one longest ago */
	}
	at->freq = freq;
	at->ch = (int16_t)ch;
	at->end = now;
}

/* a channel: heard as that channel; a frequency: heard there either way. 0 = never */
static uint32_t since_heard(uint32_t freq, int ch)
{
	uint32_t end = 0;

	for (unsigned i = 0; i < SINCE_MAX; i++)
		if (s_since[i].end > end && s_since[i].freq == freq && (ch < 0 || s_since[i].ch == ch))
			end = s_since[i].end;
	return end;
}

bool APP_Heard(int i, Reception_t *h)
{
	if (i < 0 || i >= s_heard.n)
		return false;
	*h = s_heard.h[i];
	return true;
}

static void heard_tick(void)
{
	static uint32_t ms;
	const Side_t *o = &s_side[s_active ^ 1u];
	int16_t ch = (int16_t)(s_peek ? (o->mr ? o->ch : -1) : s_mr ? s_ch : -1);
	Reception_t *h = &s_heard.h[0];

	if (RADIO_State() != RADIO_RX_OPEN || RADIO_MonitorOn() || !gVfo.squelch) {
		ms = 0;
		return;
	}
	ms += APP_TICK_MS;
	if (ms < 500u)
		return;
	if (ms - APP_TICK_MS < 500u) {       /* long enough: a new one, unless it goes on within 5 s of the last */
		bool same = s_heard.n && h->freq == gVfo.freq && gAppsUptimeMs - h->end < 5000u;
		if (!same) {
			for (unsigned i = HEARD_MAX - 1u; i; i--)
				s_heard.h[i] = s_heard.h[i - 1u];
			if (s_heard.n < HEARD_MAX)
				s_heard.n++;
			h->freq = gVfo.freq;
			h->len_ms = 0;
		}
		h->len_ms += 500u;
		h->ch = ch;
		h->side = (uint8_t)(s_active ^ (s_peek ? 1u : 0u));
	} else if (h->freq == gVfo.freq)
		h->len_ms += APP_TICK_MS;
	h->end = gAppsUptimeMs;
	since_put(gVfo.freq, ch, gAppsUptimeMs);
}

/* ---- a call while an app is open (call_tick below): the app's top bar shows it. One that has the receiver is left for
 * the call with its picture kept (s_paused), and entered again after it. */
#define CALL_MS 5000u                    /* the bar, and the pause, last this long after the call */
static bool     s_paused, s_ptt_call;    /* s_ptt_call: PTT answers the call without leaving the app */
static uint16_t s_call_ms, s_pause_ms;

/* An app going on after it was left (apps.h APP_Background): its RAM is kept here and exchanged with the area the apps
 * share for each of its ticks. Not while the radio block or the scratch RAM is somebody else's. */
#define BG_RAM 256u
static const AppDef_t *s_bg, *s_leaving;
static void          (*s_bg_tick)(bool run);
static uint8_t         s_bg_again;       /* the app that lost its RAM: started again when that is free */
static bool            s_bg_runs;
static uint8_t         s_boot_id;        /* to start once after power-on (APP_AtBoot) */
static const AppDef_t *s_boot_app;       /* ... while its enter() runs */
static bool            s_bg_held;       /* more than BG_RAM: kept where it is, until an app needs that RAM */
static uint32_t        s_bg_ram[BG_RAM / 4u];

static void bg_swap(void)
{
	const ModHead_t *h = MODULES_HeadOf(s_bg);

	if (s_bg_mode || s_bg_held)
		return;
	uint32_t *p = (uint32_t *)(uintptr_t)(h->data_start & ~3u), *e = (uint32_t *)(uintptr_t)h->bss_end, *k = s_bg_ram;

	while (p < e) {
		uint32_t v = *p;
		*p++ = *k;
		*k++ = v;
	}
}

/* platform/jl_sdk/fm_glue.c: whose an app's malloc is; builds without FM have no app heap, so these do nothing */
#if !APP_FM_ENABLE
uint8_t gAppHeapMark;
void FMGLUE_AppBlocks(uint32_t from, uint32_t to) { (void)from; (void)to; }
#else
extern uint8_t gAppHeapMark;
void FMGLUE_AppBlocks(uint32_t from, uint32_t to);
#endif
static void bg_run(bool run)
{
	if (!s_bg || (!run && !s_bg_runs))
		return;
	s_bg_runs = run;
	bg_swap();
	gAppHeapMark = 3u;
#if INPUT_ENABLE
	INPUT_Foreground(false);             /* the contacts are the open app's, not the background's (app/input.c) */
#endif
	SERIAL_Foreground(false);            /* nor has it a session on the cable (app/serial.c) */
	IO_Foreground(false);                /* nor the pins, the wire or the clock (app/io.c) */
	RF_Foreground(false);                /* nor the radio (app/rf.c) */
	APPDATA_Foreground(false);           /* nor the open app's bytes (app/appdata.c) */
	s_bg_tick(run);
#if INPUT_ENABLE
	INPUT_Foreground(true);
#endif
	SERIAL_Foreground(true);
	IO_Foreground(true);
	RF_Foreground(true);
	APPDATA_Foreground(true);
	gAppHeapMark = 2u;
	bg_swap();
}

void APP_BackgroundEnd(void)
{
	bg_run(false);
	if (s_bg)
		s_bg_again = MODULES_Id(s_bg);
	s_bg = 0;
	FMGLUE_AppBlocks(3, 0);              /* what it took and didn't give back */
}

const AppDef_t *APP_BackgroundDef(void) { return s_bg; }

int APP_AtBoot(int set)
{
	uint8_t id = MODULES_Id(s_boot_app ? s_boot_app : s_app);

	if (id && (set > 0 || (!set && HOME_Boot() == id)))
		HOME_SetBoot(set ? id : 0);
	return (id && HOME_Boot() == id) | (s_boot_app ? 2 : 0);
}

void APP_Evicted(const AppDef_t *a)
{
	if (s_bg == a)
		APP_BackgroundEnd();
	if (s_news == a)
		s_news = 0;
	APPTX_End();                         /* it is out of the run slot: out of the air too (app/apptx.c) */
#if INPUT_ENABLE
	INPUT_Reset(a);                      /* and its contacts are the radio's again, not another app's (app/input.c) */
#endif
	SERIAL_Reset(a);                     /* and the cable is not its session any more (app/serial.c) */
	IO_Reset(a);                       /* the pins, the wire and the clock are the radio's again (app/io.c) */
	LIGHT_Reset(s_light_on);          /* the flashlight and LEDs off, the backlight as it was (app/light.c) */
	RF_Reset(a);
	APPDATA_Reset(a);                    /* nor does its record follow it out of the run slot (app/appdata.c) */
}

uint8_t *SCRATCH_Get(uint32_t *len)
{
	APP_BackgroundEnd();                 /* who had it */
	*len = SCRATCH_LEN;
	return gScratch;
}

bool APP_Background(void (*tick)(bool run))
{
	const ModHead_t *h = MODULES_HeadOf(s_leaving);

	if (s_bg || !h)
		return false;
	s_bg_held = !s_bg_mode && h->bss_end - (h->data_start & ~3u) > BG_RAM;
	s_bg = s_leaving;
	s_bg_tick = tick;
	s_bg_runs = true;
	return true;
}

static void app_leave(const AppDef_t *a)
{
	if (s_app_scan) {                    /* a scan it started ends with it */
		s_app_scan = false;
		SCAN_Stop();
	}
	if (a && !s_paused) {
		s_leaving = a;
		a->leave();
		s_leaving = 0;
		if (s_bg == a)
			bg_swap();
	}
	/* Its contacts are the radio's again whether it has gone or gone to the background: a background app has no
	 * contacts (app/input.c, and the owner is this app, so only its own end). What it keyed goes on only for one that
	 * keeps running there (app/apptx.c). */
#if INPUT_ENABLE
	INPUT_Reset(a);
#endif
	SERIAL_Reset(a);
	IO_Reset(a);                       /* the pins, the wire and the clock are the radio's again (app/io.c) */
	LIGHT_Reset(s_light_on);          /* the flashlight and LEDs off, the backlight as it was (app/light.c) */
	RF_Reset(a);
	APPDATA_Reset(a);                    /* its bytes stay in the flash, but not open to it any more (app/appdata.c) */
	if (a && s_bg != a)
		APPTX_End();
	FMGLUE_AppBlocks(2, a && s_bg == a ? 3 : 0);   /* its memory: the background's now, or given back */
	s_paused = false;
}

/* DTMF that says which app what comes next is for: D, three digits made of its name, D */
static uint16_t app_code(const char *n)
{
	uint16_t h = 0;

	while (*n)
		h = (uint16_t)(h * 31u + (uint8_t)*n++);
	return h % 1000u;
}

/* FIND HUB (app/findhub.c) sends for 5 s every minute in the background: its busy() is that tick, its leave() ends it.
 * Not while the FM receiver, another Bluetooth app or an app that listens by itself needs the radio block or the time. */
uint32_t gFindHub[FINDHUB_LEN / 4u];

/* an app that needs the radio block (or is being written): those of the Bluetooth menu, the FM radio and UPDATE */
static bool bt_app(const AppDef_t *a)
{
	const ModHead_t *h = MODULES_HeadOf(a);

	return a && (h ? (h->flags & MOD_F_BT) != 0 : true);
}

static void find_free(const AppDef_t *but)
{
#ifdef MOD_FINDHUB                       /* FIND HUB is an app of the apps repo since 2026-12-03 */
	const AppDef_t *f = BT_LE_ENABLE ? MODULES_Find(MOD_FINDHUB) : 0;
#else
	const AppDef_t *f = 0;
#endif

	if (f && f != but)
		f->leave();
	if (but && (but == s_bg || !bt_app(but)))   /* reopened from the background: its links are its own, kept */
		return;
	bg_run(false);
#if MON_ENABLE
	if (gMonBt && (!but || !MODULES_Id(but)) && but != &APP_UPDATE)   /* FM: the same radio block */
		BT_Init(0);
#endif
}

/* The active side's mode: its app entered as that mode (gAppMode) and left to go on in the background. Ended when another
 * app opens, the side, its mode or its frequency changes, or the radio does something else (sends, scans, dual watch, the
 * FM receiver); started again 3 s later at most. */
static void mode_stop(void)
{
	if (s_bg_mode && s_bg)
		APP_BackgroundEnd();
	if (s_bg_mode)
		s_bg_again = 0;                  /* not started again as an app */
	s_bg_mode = false;
	s_mode_run = 0;
}

/* why the mode doesn't run, once on the main screen (the side still shows the mode's name, so silence needs a reason) */
static void mode_why(const char *why)
{
	if (why && why != s_mode_why && s_screen == SCREEN_MAIN)
		APP_ModeSay(why, COLOR_WARN);
	s_mode_why = why;
}

static void mode_tick(void)
{
	uint16_t want = s_mode[s_active];
	bool ok = want && !s_app && !s_paused && !BCAST_On() && !gVfo.wfm && RADIO_State() != RADIO_TX && !SCAN_Active() && !s_tscan
	          && !s_dw_runs && !s_peek && !CRASH_Safe();   /* a mode starts by itself: not on a safe start (issue 186) */
	const AppDef_t *a;
	const char *why;

	if (s_mode_run && (!ok || want != s_mode_run || gVfo.freq != s_mode_freq || !s_bg))
		mode_stop();
	if (want && gStock.raw[SET_DUAL_WATCH] && s_dw_said != want && s_screen == SCREEN_MAIN && mode_name(want)) {
		static char t[22];               /* a mode keeps its side: dual watch waits, and the bottom line says so */
		char *o = t;
		for (const char *q = "DW PAUSED: "; *q; ) *o++ = *q++;
		for (const char *q = mode_name(want); *q && o < t + 21; ) *o++ = *q++;
		*o = 0;
		APP_ModeSay(t, COLOR_WARN);
		s_dw_said = want;
	} else if (!want || !gStock.raw[SET_DUAL_WATCH])
		s_dw_said = 0;
	if (!want)
		s_mode_why = 0;
	else if (!s_app && !s_paused && RADIO_State() != RADIO_TX)   /* what keeps it off for longer than a moment */
		mode_why(SCAN_Active() || s_tscan ? "MODE OFF: SCANNING" : gVfo.wfm || BCAST_On() ? "MODE OFF: FM RADIO" : CRASH_Safe() ? "MODE OFF: SAFE START" : s_mode_why);
	if (!ok || s_mode_run || (s_mode_try && gAppsUptimeMs - s_mode_try < 3000u))
		return;
	s_mode_try = gAppsUptimeMs ? gAppsUptimeMs : 1u;
	if (!(a = MODULES_Find((uint8_t)want))) {
		mode_why("MODE APP NOT THERE");
		return;
	}
	if (!(a = MODULES_Ready(a, &why))) {
		mode_why(why);                   /* "UPDATE WAITING", "APP IS DAMAGED", ... */
		return;
	}
	if (s_bg)                            /* one app in the background: the mode */
		APP_BackgroundEnd();
	s_bg_again = 0;
	AUDIO_Release();                     /* the wire is the mode's */
	gAppMode = gVfo.freq;
	gAppModeIdx = want >> 8;
	s_bg_mode = true;
	MODULES_Open(a);
	a->enter();
	app_leave(a);
	gAppMode = 0;
	if (s_bg == a) {
		s_mode_run = want;
		s_mode_freq = gVfo.freq;
		s_mode_why = 0;
	} else {
		s_bg_mode = false;
		mode_why("MODE DID NOT START");
	}
}

/* An app of the external flash is copied where it can run first. 0: it can't, and the screen says why */
static const AppDef_t *app_ready(const AppDef_t *a)
{
	const char *why;
	ModRow_t r;

	if (s_app || s_paused)               /* never what is open */
		return MODULES_HeadOf(a) || !MODULES_RowOf(a, &r) ? a : 0;
	a = MODULES_Ready(a, &why);
	if (!a) {
		note(why, COLOR_WARN);
		s_menu_say = why;
		s_redraw = true;
		RADIO_Beep(400, 120);
	}
	return a;
}

/* the open app is the home app */
static bool home_open(void)
{
	return s_app && HOME_Get() && MODULES_Id(s_app) == HOME_Get();
}

static void app_open(const AppDef_t *a)
{
	ModRow_t r;

	mode_stop();                         /* its RAM is the apps' */
	AUDIO_Release();                     /* the wire is the app's, if it wants it */
	if (!a) {                            /* not in this radio */
		note("APP NOT INSTALLED", COLOR_WARN);
		RADIO_Beep(400, 120);
		return;
	}
	if (!s_app && !MODULES_HeadOf(a) && MODULES_RowOf(a, &r))
		UI_PrintPadded("OPENING...", 2, 118, COLOR_INFO, COLOR_BG, 21);
	if (!(a = app_ready(a)))
		return;
	s_paused = false;
	find_free(a);
	if (a == &APP_UPDATE)
		APP_BackgroundEnd();
	sweep_end();                         /* before the app takes the receiver */
	BCAST_Stop();                        /* an app has the receiver (and the FM radio app the FM block) to itself */
	dw_end();
	SCAN_Stop();
	tscan_stop();
	RADIO_Monitor(false);
	s_app_from = s_screen;
	s_app = a;
	s_call_app = 0;
	if (s_news == a)
		s_news = 0;
	if (s_bg_again && s_bg_again == MODULES_Id(a))
		s_bg_again = 0;
	if (s_bg && s_bg != a && s_bg_held) {          /* one kept in place ends when this one's RAM is the same */
		const ModHead_t *n = MODULES_HeadOf(a), *o = MODULES_HeadOf(s_bg);

		if (n && o && n->data_start < o->bss_end && o->data_start < n->bss_end) {
			APP_BackgroundEnd();
			s_bg_again = 0;              /* what it held (a connection, say) is gone: not started on its own */
		}
	}
	if (s_bg == a) {                     /* as it was left */
		bg_swap();
		s_bg = 0;
	} else
		MODULES_Open(a);
#if INPUT_ENABLE
	/* An app may claim the PTT contacts: set their pull-ups again (a paddle plugged in at power-on lost them). */
	GPIO_ConfigInput(PIN_PTT, true);
	GPIO_ConfigInput(PIN_PTT2, true);
	INPUT_Open(a);                       /* the contacts are this app's from here (app/input.c) */
#endif
	SERIAL_Open(a);                      /* and the cable's session, if it claims it (app/serial.c) */
	IO_Open(a);                          /* and the pins, the wire and the clock (app/io.c) */
	RF_Open(a);                          /* and the radio, if it declares APP_RF (app/rf.c) */
	APPDATA_Open(a);                     /* and its own bytes in the flash, if it is on the shelf (app/appdata.c) */
	LAUNCH_Opening(a);                   /* a message another app left for it (app/launch.c) */
	a->enter();
	{
		uint8_t id = MODULES_Id(a);
		s_home_ask = id && s_app_from != SCREEN_APP && id != HOME_Get() && MODULES_Home(id) && !HOME_Asked(id);
	}
	go(SCREEN_APP);
}

/* "D123D" heard on the main screen: the app it is for, for half a minute if nothing comes */
static void call_app(const char *d)
{
	ModRow_t r;
	unsigned n = 0;

	if (d[0] != 'D' || d[4] != 'D' || s_screen != SCREEN_MAIN || s_app || SCAN_Active() || s_tscan)
		return;
	for (int i = 1; i < 4; i++)
		n = n * 10u + (unsigned)(d[i] - '0');
	for (int i = 0; MODULES_Row(i, &r); i++) {
		if (!(r.shelf ? (r.flags & MOD_F_CALL) != 0 : r.def->ptt_stays) || app_code(r.name) != n)
			continue;
		if (s_peek) {                    /* the other side's */
			dw_end();
			side_switch();
		}
		app_open(r.def);
		if (!s_app)
			return;
		s_call_app = 30000;
		sleep_wake();
		light_wake();
		return;
	}
}

#if MON_ENABLE
#define PAIR_MS 120000u
static uint32_t s_pair_ms;               /* gAppsUptimeMs when pairing mode ends */

/* BLUETOOTH in the menu. On: a phone can pair for two minutes; after that the link is for those that have */
static void bt_switch(void)
{
	if (RADIO_IsOff()) {                 /* safe mode: the setting is kept, and applies at the next start */
		note("ON NEXT START", COLOR_INFO);
		return;
	}
	gMonBt = s_bt_on;
	BT_SetPairable(s_bt_on);
	s_pair_ms = gAppsUptimeMs + PAIR_MS;
	if (s_bt_on)
		note("PAIR YOUR PHONE NOW", COLOR_INFO);
	else if (!bt_app(s_app))
		BT_Init(0);
}

/* Not in BT SERIAL and BT CHIRP: they have a pairing mode and a line for it, and are for anybody */
static void bt_pair_tick(void)
{
	static char pin[12] = "CODE ";
	static bool shown;
	bool theirs = s_app && (s_app == MODULES_Find(MOD_BTSERIAL) || s_app == MODULES_Find(MOD_BTCHIRP));
	int32_t pk = theirs ? -1 : BT_Passkey();

	BT_Private(gMonBt && !theirs);
	if (theirs)
		return;
	if (BT_Pairable() && BT_PairState() == BT_PAIR_PAIRED) {
		note("PHONE PAIRED", COLOR_ACCENT);
		BT_SetPairable(false);
	} else if (BT_Pairable() && (int32_t)(gAppsUptimeMs - s_pair_ms) >= 0)
		BT_SetPairable(false);
	if (pk >= 0) {                       /* typed on the phone */
		for (int i = 10; i >= 5; i--, pk /= 10)
			pin[i] = (char)('0' + pk % 10);
		note(pin, COLOR_WARN);
		sleep_wake();
		light_wake();
		if (!shown && s_app)
			app_close(APPS_EXIT);
		if (!shown && s_screen != SCREEN_MAIN)
			go(SCREEN_MAIN);
		shown = true;
	} else if (shown) {
		shown = false;
		if (s_note == pin)               /* the phone dropped the pairing before it was typed: the code stays 30 s (issue 134) */
			s_note_ms = BT_PairState() == BT_PAIR_PAIRED ? 0u : 30000u;
	}
}
#else
static void bt_switch(void) {}
#endif

/* the remote control's link, and the app in the background */
static void bg_tick(void)
{
	bool taken = BCAST_On() || bt_app(s_app);
#if MON_ENABLE
	static uint32_t alone;

	if (BT_IsConnected() || taken)
		alone = gAppsUptimeMs;
	if (gMonBt && (!taken || s_app == &APP_UPDATE)) {
		if (gMonBt == 2 && gAppsUptimeMs - alone > 300000u)   /* on by itself, and off by itself */
			gMonBt = 0;
		BT_Init(gMonBt ? MON_BtReceive : 0);
	}
	if (gMonBt < 2 && gMonBt != s_bt_on && !CRASH_Safe())   /* BT SERIAL's 9 */
		s_bt_on = gMonBt;
	bt_pair_tick();
#endif
	if (s_bg)
		bg_run(!taken);
	else if (s_bg_again && !s_app && !taken) {
		const AppDef_t *a = MODULES_Find(s_bg_again);
		bool boot = s_bg_again == s_boot_id;

		s_bg_again = 0;
		s_boot_id = 0;
		if (a && (a = app_ready(a)) != 0) {
			MODULES_Open(a);
			APPDATA_Open(a);             /* its settings */
			s_boot_app = boot ? a : 0;
			a->enter();
			s_boot_app = 0;
			app_leave(a);
		}
	}
	if (s_call_app && s_app && (s_call_app = s_call_app > APP_TICK_MS ? (uint16_t)(s_call_app - APP_TICK_MS) : 0) == 0)
		app_close(APPS_EXIT);
}

/* the app is done: its result says where to go */
static void app_close(AppsResult_t r)
{
	const AppDef_t *a = s_app;

	s_app = 0;
	TEXT_End();                          /* a field it was typing in is gone */
	app_leave(a);
	if (r == APPS_TUNE) {                /* the VFO on that frequency (VFO mode, no shift) */
		if (s_mr)
			menu_change(M_MEM, 0);
		s_ch = -1;
		gVfo.tx_freq = 0;
		gVfo.rx_only = false;
		vfo_retune(gAppsTune);
		RADIO_Apply();
		go(SCREEN_MAIN);
	} else if (r == APPS_CHANNEL && gAppsChannel >= 0) {
		vfo_keep();
		s_mr = true;
		channel_show(gAppsChannel);
		go(SCREEN_MAIN);
	} else if (r == APPS_CHANNEL || r == APPS_EXIT)
		go(a != 0 && (s_app_from == SCREEN_MENU || s_app_from == SCREEN_ABOUT) ? s_app_from : SCREEN_MAIN);
}

static void menu_open(int sec, int id);

/* MENU on a row: rows that act at once, rows that ask first (SAVE CH, DEL CH), or edit with UP/DOWN. */
static void menu_enter(void)
{
	if (s_menu_sel >= M_APP0) {
		app_open(menu_app(s_menu_sel));
		return;
	}
	switch (s_menu_sel) {
#if KEYTEST_ENABLE
	case M_KEYTEST:
		KEYTEST_Run();
		s_redraw = true;
		return;
#endif
	case M_ABOUT:
		go(SCREEN_ABOUT);
		return;
	case M_TASKS:
		if (MODULES_Find(MOD_TASKS))
			app_open(MODULES_Find(MOD_TASKS));
		return;
	case M_BTNMAP:
		menu_open(SEC_MAP, M_EQ_PRESS);
		return;
	case M_BATRST:
		s_menu_rst = true;
		return;
	case M_SLEEPNOW:
		s_sleep_now = true;              /* sleep_tick sleeps once MENU is let go */
		go(SCREEN_MAIN);
		return;
	case M_NAME: case M_CHNAME:
#if SETTINGS_ENABLE_SAVE
		if (!s_xf_ok || (s_menu_sel == M_CHNAME && (!s_mr || s_ch < 0))) {
			RADIO_Beep(400, 120);
			return;
		}
		if (!s_menu_edit) {                  /* start: typing after the name as it is (ui/textentry.h) */
			const char *was = s_menu_sel == M_NAME ? gRadioName : s_ch_name;
			int k = 0, max = s_menu_sel == M_NAME ? 12 : CHANNEL_NAME_MAX;
			for (; k < max && was[k]; k++)
				s_name_buf[k] = was[k];
			s_name_buf[k] = 0;
			TEXT_Start(&s_name_te, s_name_buf, (uint8_t)max, TEXT_NAME);
			s_name_cur = (int8_t)(k < max ? k : max - 1);
			s_menu_edit = 1;
			return;
		}
		TEXT_End();
		s_menu_edit = 0;                     /* MENU again: save it (trailing spaces dropped) */
		if (put_name(s_menu_sel, s_name_buf))
			note("SAVE FAILED", COLOR_TX);
		else
			note("NAME SAVED", COLOR_ACCENT);
#else
		RADIO_Beep(400, 120);
#endif
		return;
	case M_FREQ:
		if (s_menu_edit && s_freq_n) {       /* digits typed but not all 6: the rest are 0, as on the main screen */
			uint32_t khz = s_freq_khz;
			for (int k = s_freq_n; k < 6; k++)
				khz *= 10u;
			s_freq_n = 0;
			if (FREQ_OK(khz * 100u)) {
				vfo_retune(khz * 100u);
				RADIO_Apply();
			} else
				RADIO_Beep(400, 120);
		}
		s_freq_n = 0;
		s_menu_edit = !s_menu_edit;
		return;
	case M_SCAN:
		scan_start(+1);
		go(SCREEN_MAIN);
		return;
	case M_TSCAN:
		tscan_start();
		go(SCREEN_MAIN);
		return;
#if SETTINGS_ENABLE_SAVE
	case M_CHSAVE:
		if (!s_xf_ok) {
			RADIO_Beep(400, 120);
			return;
		}
		if (!s_menu_edit) {
			s_ch_pick = s_mr && s_ch >= 0 ? s_ch : first_free_channel();
			s_ch_typed = false;
			s_menu_edit = 1;
			return;
		}
		s_menu_edit = 0;
		if (channel_write(s_ch_pick) == 0) {
			note("CHANNEL SAVED", COLOR_ACCENT);
			if (s_mr && s_ch_pick == s_ch)
				channel_show(s_ch);
		} else
			note("CHANNEL SAVE FAILED", COLOR_TX);
		go(SCREEN_MAIN);
		return;
	case M_CHDEL:
		if (!s_mr || s_ch < 0) {
			RADIO_Beep(400, 120);
			return;
		}
		if (!s_menu_edit) {
			s_menu_edit = 1;
			return;
		}
		s_menu_edit = 0;
		if (CHANNEL_Delete((uint16_t)s_ch) == 0) {
			int n = CHANNEL_Next(s_ch, +1);
			note("CHANNEL DELETED", COLOR_WARN);
			if (n >= 0)
				channel_show(n);
			else {                           /* no channel left: back to VFO */
				s_mr = false;
				s_ch = -1;
				gVfo.tx_freq = 0;
				gVfo.rx_only = false;
				RADIO_Apply();
			}
		} else
			note("DELETE FAILED", COLOR_TX);
		go(SCREEN_MAIN);
		return;
	case M_SCANADD: {
		Channel_t c;
		if (!s_mr || s_ch < 0 || !CHANNEL_Load((uint16_t)s_ch, &c)) {
			RADIO_Beep(400, 120);
			return;
		}
		c.scan = !c.scan;
		if (CHANNEL_Save((uint16_t)s_ch, &c))
			note("SAVE FAILED", COLOR_TX);
		return;
	}
#else
	case M_CHSAVE: case M_CHDEL: case M_SCANADD:
		RADIO_Beep(400, 120);
		return;
#endif
	default:
		s_menu_edit = !s_menu_edit;
		s_freq_n = 0;
		s_ch_typed = false;
		return;
	}
}

static void menu_open(int sec, int id)
{
	s_menu_sec = (int8_t)sec;
	s_menu_sel = (uint8_t)id;
	s_menu_edit = 0;
	s_redraw = true;
}

/* item number n (1-based, across the sections) */
static void menu_jump(int n)
{
	for (int sec = 0; sec < SEC_COUNT; sec++) {
		int first = sec_first_num(sec);
		if (n >= first && n < first + sec_len(sec)) {
			menu_open(sec, sec_item(sec, n - first));
			return;
		}
	}
	RADIO_Beep(400, 120);
}

/* MENU on DELETE?: only the radio's own key, like every write to its flash */
static void menu_delete(void)
{
	const AppDef_t *a = menu_app(s_menu_sel);
	int r = sec_row(s_menu_sec, s_menu_sel);

	if (KEYBOARD_Poll() == KEY_INVALID) {
		s_menu_say = "PRESS IT ON THE RADIO";
		return;
	}
	s_menu_say = UPD_Delete(a);
	if (s_menu_say) {
		RADIO_Beep(400, 120);
		return;
	}
	s_menu_say = "DELETED";
	if (!sec_len(s_menu_sec))
		s_menu_sec = -1;
	else
		s_menu_sel = sec_item(s_menu_sec, r < sec_len(s_menu_sec) ? r : sec_len(s_menu_sec) - 1);
	s_redraw = true;
}

/* Learned full-battery voltage, compatible with PR #94's BATT CAL record. */
#define BATT_REC (MODE_REC + 32u)

static void batcal_load(void)
{
	uint8_t r[4];

	EXTFLASH_Read(BATT_REC, r, sizeof r);
	if (r[0] == 'B' && r[3] == 'C' && r[2] == (uint8_t)~r[1])
		(void)BATTERY_SetFull(r[1]);
}

/* Only a confirmed increase writes flash. If it fails, qualify the increase again before retrying. */
static void batcal_save(uint8_t before)
{
#if SETTINGS_ENABLE_SAVE
	uint8_t raw = BATTERY_Full();

	if (gAppsFlashOk && raw != before) {
		uint8_t r[CHANNEL_SIZE] = { 'B', raw, (uint8_t)~raw, 'C' };

		if (STORE_Put(BATT_REC, r))
			(void)BATTERY_SetFull(before);
	}
#else
	(void)before;
#endif
}

static void batcal_reset(void)
{
	if (KEYBOARD_Poll() == KEY_INVALID) {    /* a key pressed over the link does not count */
		RADIO_Beep(400, 120);
		return;
	}
	(void)BATTERY_SetFull(0);
	s_menu_say = "RESET";
#if SETTINGS_ENABLE_SAVE
	{
		uint8_t r[CHANNEL_SIZE] = { 0 };

		if (!gAppsFlashOk || STORE_Put(BATT_REC, r))
			s_menu_say = "NOT KEPT";
	}
#endif
}

static void key_menu(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_menu_say = 0;
	if (s_menu_rst) {
		s_menu_rst = false;
		if (k == KEY_ACT_MENU)
			batcal_reset();
		menu_show();
		return;
	}
	if (s_menu_del) {
		s_menu_del = false;
		if (k == KEY_ACT_MENU)
			menu_delete();
		menu_show();
		return;
	}
	if (k == KEY_LONG(KEY_ACT_EXIT)) {
		s_menu_num_len = 0;
		s_menu_del = menu_on_app();
		menu_show();
		return;
	}

	/* An item number typed on any page (not while a value is edited): two digits, or one and MENU */
	if (s_menu_num_len && d < 0) {
		s_menu_num_len = 0;
		if (k == KEY_ACT_MENU)
			menu_jump(s_menu_num);
		menu_show();
		if (k == KEY_ACT_MENU || k == KEY_ACT_EXIT)
			return;
	}
	if (d >= 0 && !s_menu_edit) {
		s_menu_num = (uint8_t)(s_menu_num_len ? s_menu_num * 10 + d : d);
		s_menu_num_len++;
		if (s_menu_num_len >= 2 || s_menu_num * 10 > menu_total()) {
			s_menu_num_len = 0;
			menu_jump(s_menu_num);
		}
		menu_show();
		return;
	}

	if (s_menu_sec < 0) {                /* the first page */
		if (k == KEY_ACT_EXIT)
			go(SCREEN_MAIN);
		else if (k == KEY_ACT_MENU) {
			if (s_menu_page_sel >= SEC_TOP)
				go(SCREEN_ABOUT);
			else
				menu_open(s_menu_page_sel, sec_item(s_menu_page_sel, 0));
		} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
			s_menu_page_sel = (uint8_t)((s_menu_page_sel + SEC_TOP + 1 + (k == KEY_ACT_UP ? -1 : 1))
			                            % (SEC_TOP + 1));
		if (s_screen == SCREEN_MENU)
			menu_show();
		return;
	}

	if (k == KEY_ACT_EXIT) {
		if (s_menu_edit) {
			if (naming())
				TEXT_End();
			s_menu_edit = 0;                 /* a name or typed frequency being edited is dropped */
			s_freq_n = 0;
		} else if (s_menu_sec == SEC_MAP)
			menu_open(SEC_SYSTEM, M_BTNMAP);
		else {
			s_menu_page_sel = (uint8_t)s_menu_sec;
			s_menu_sec = -1;
			s_redraw = true;
		}
	} else if (k == KEY_ACT_MENU) {
		menu_enter();
		if (s_screen != SCREEN_MENU)
			return;
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		int dir = k == KEY_ACT_UP ? -1 : 1;
		if (s_menu_edit)
			menu_change(s_menu_sel, -dir);
		else {
			int n = sec_len(s_menu_sec) ? sec_len(s_menu_sec) : 1;
			int r = (sec_row(s_menu_sec, s_menu_sel) + n + dir) % n;
			s_menu_sel = sec_item(s_menu_sec, r);
		}
	} else if (naming() && (k == KEY_STAR || k == KEY_HASH || d >= 0)) {
		/* keypad letters (ui/textentry.h): digits type, * deletes, # (F) letters <-> numbers */
		TEXT_Key(&s_name_te, k, SYSTEM_Ms());
		s_name_cur = (int8_t)(s_name_te.len < s_name_te.max ? s_name_te.len : s_name_te.max - 1);
	} else if (d >= 0 && s_menu_edit && s_menu_sel == M_FREQ) {
		/* MHz then kHz, 6 digits as on the main screen; the 6th tunes */
		s_freq_khz = s_freq_n ? s_freq_khz * 10u + (uint32_t)d : (uint32_t)d;
		if (++s_freq_n == 6) {
			s_freq_n = 0;
			if (FREQ_OK(s_freq_khz * 100u)) {
				vfo_retune(s_freq_khz * 100u);
				RADIO_Apply();
			} else
				RADIO_Beep(400, 120);
		}
	} else if (d >= 0 && s_menu_edit && (s_menu_sel == M_SCANLO || s_menu_sel == M_SCANHI)) {
		/* three digits: MHz; 000 is the whole range */
		s_freq_khz = s_freq_n ? s_freq_khz * 10u + (uint32_t)d : (uint32_t)d;
		if (++s_freq_n == 3) {
			s_freq_n = 0;
			scan_range_set(s_menu_sel == M_SCANLO, s_freq_khz);
		}
	} else if (d >= 0 && s_menu_edit && s_menu_sel == M_OFFSET) {
		/* typed in kHz: 6 0 0 = 600 kHz, 5 0 0 0 = 5 MHz */
		int sh = vfo_shift();
		uint32_t khz = s_ch_typed ? vfo_offset() / 100u : 0;
		khz = khz * 10u + (uint32_t)d;
		if (khz > 99999u)
			khz = (uint32_t)d;
		s_offset = khz * 100u;
		s_ch_typed = true;
		if (sh)
			shift_set(sh);
		RADIO_Apply();
	}
#if SETTINGS_ENABLE_SAVE
	else if (d >= 0 && s_menu_edit && s_menu_sel == M_CHSAVE) {
		/* typed channel number, 1-999 */
		int n = s_ch_typed ? s_ch_pick + 1 : 0;
		n = n * 10 + d;
		if (n > (int)CHANNEL_COUNT)
			n = d;
		s_ch_pick = n ? n - 1 : 0;
		s_ch_typed = true;
	}
#endif
	menu_show();
}
/* press events, with repeat for UP/DOWN after 0.5 s */
static KEY_Code_t s_key_held = KEY_INVALID;
#if MON_ENABLE
/* Keys pressed from the PC (!key), one after the other with a let-go between, so fast presses all count. */
#define MON_KEYS   8u
#define MON_GAP_MS 40u                   /* no key between two: longer than the debounce */
static struct { KEY_Code_t k; uint16_t ms; } s_mon_keys[MON_KEYS];
static uint8_t s_mon_w, s_mon_r;         /* counts of keys put in and done with */
static uint16_t s_mon_gap;

void APP_MonKey(KEY_Code_t k, uint16_t ms)
{
	if ((uint8_t)(s_mon_w - s_mon_r) >= MON_KEYS)
		return;
	s_mon_keys[s_mon_w % MON_KEYS].k = k;
	s_mon_keys[s_mon_w % MON_KEYS].ms = ms;
	s_mon_w++;
}

/* the key held for the PC now, else what the keypad says */
static KEY_Code_t mon_key(KEY_Code_t raw)
{
	uint16_t *ms = &s_mon_keys[s_mon_r % MON_KEYS].ms;

	if (s_mon_gap) {
		s_mon_gap = s_mon_gap > APP_TICK_MS ? (uint16_t)(s_mon_gap - APP_TICK_MS) : 0;
		return raw;
	}
	if (s_mon_r == s_mon_w)
		return raw;
	raw = s_mon_keys[s_mon_r % MON_KEYS].k;
	if (*ms > APP_TICK_MS)
		*ms = (uint16_t)(*ms - APP_TICK_MS);
	else {
		s_mon_r++;
		s_mon_gap = MON_GAP_MS;
	}
	return raw;
}
#endif
static bool       s_wait_release;

/* Most keys act when pressed. Keys with a second job held act when let go if they were let go soon enough, or as
 * KEY_LONG(key) once held KEY_LONG_MS (as on the UV-K5): the lamp (help), * (held: the key lock, printed on the key),
 * and on the main screen the digits, # (F; held: scan) and the keys with a hold in BUTTON MAP (key_fn); EXIT on an app in the menu (held: delete it). */
static bool key_holds(KEY_Code_t k)
{
	if (k == KEY_STAR || k == KEY_ACT_LAMP)
		return true;
	if (s_screen == SCREEN_MENU && k == KEY_ACT_EXIT)
		return menu_on_app() && !s_menu_del && !s_menu_num_len;
	return s_screen == SCREEN_MAIN && (KEY_Digit(k) >= 0 || k == KEY_HASH || (k == KEY_ACT_AB && s_key_act[K_AB])
	                                   || (k == KEY_ACT_VM && s_key_act[K_VM]) || (k == KEY_ACT_MENU && s_key_act[K_MENU]));
}

static KEY_Code_t key_event(void)
{
	static KEY_Code_t last = KEY_INVALID, queued = KEY_INVALID, cand = KEY_INVALID;
	static uint16_t held, rep, cand_ms;  /* ms */
	static bool pend, fired;             /* last waits for its let-go; its held job was done (or not wanted) */
	KEY_Code_t raw = KEYBOARD_Poll(), k, out = KEY_INVALID;

#if MON_ENABLE
	raw = mon_key(raw);
#endif

	/* a new reading counts once it has stayed KEY_DEBOUNCE_MS (the loop polls every few ms now) */
	if (raw != cand) {
		cand = raw;
		cand_ms = 0;
	} else if (cand_ms < KEY_DEBOUNCE_MS)
		cand_ms = (uint16_t)(cand_ms + APP_TICK_MS);
	k = cand_ms >= KEY_DEBOUNCE_MS ? cand : last;

	s_key_held = k;
	if (s_wait_release) {                    /* a key held since power-on: nothing until it is let go */
		if (k == KEY_INVALID)
			s_wait_release = false;
		last = queued = KEY_INVALID;
		pend = false;
		return KEY_INVALID;
	}
	if (queued != KEY_INVALID) {             /* a press that came with another key's let-go */
		out = queued;
		queued = KEY_INVALID;
		return out;
	}
	if (k != last) {
		if (pend && !fired)
			out = last;                      /* let go soon enough: the tap */
		last = k;
		held = rep = 0;
		pend = fired = false;
		if (k != KEY_INVALID) {
			if (key_holds(k))
				pend = true;
			else if (out == KEY_INVALID)
				return k;
			else
				queued = k;
		}
		return out;
	}
	if (k == KEY_INVALID)
		return KEY_INVALID;
	held = (uint16_t)(held + APP_TICK_MS < 60000u ? held + APP_TICK_MS : 60000u);
	if (RADIO_State() == RADIO_TX)
		fired = true;                        /* a key held for its DTMF tone does nothing when let go */
	if ((k == KEY_ACT_UP || k == KEY_ACT_DOWN) && held >= 500u) {   /* repeat after 0.5 s, 10 a second */
		if ((rep = (uint16_t)(rep + APP_TICK_MS)) >= 100u) {
			rep = (uint16_t)(rep - 100u);
			return k;
		}
	}
	if (pend && !fired && k == KEY_STAR && held >= KEY_LOCK_MS) {
		fired = true;
		return KEY_ACT_LOCK;                 /* * held: lock or unlock the keys */
	}
	if (pend && !fired && k != KEY_STAR && held >= KEY_LONG_MS) {
		fired = true;
		return KEY_LONG(k);
	}
	return KEY_INVALID;
}

/* ------------------------------------------------------------------------------------------- key help */
/* The lamp key held, on any screen: what the keys do there (Sean, 2026-11-27). EXIT goes back. */
static Screen_t s_help_from;
static uint8_t  s_help_top, s_help_rows;     /* the table's first row on the screen, and how many it has */

static void help_open(void)
{
	if (s_screen != SCREEN_HELP)
		s_help_from = s_screen;
	s_help_top = 0;
	s_screen = SCREEN_HELP;
	s_redraw = true;
}

static void help_close(void)
{
	s_screen = s_help_from;
	s_redraw = true;
}

static const char HELP_MAIN[] =
	"HOLD, OR F THEN KEY:\n"
	"1  STEP\n"
	"2  A/B\n"
	"3  VFO/MR\n"
	"4  FCOPY\n"
	"5  SPECTRUM\n"
	"6  POWER\n"
	"7  VOX (HOLD)\n"
	"8  WATCH MODE\n"
	"9  MONITOR\n"
	"0  FM RADIO\n"
	"#  SCAN\n"
	"F *  TONE SCAN\n"
	"F UP/DN  SQUELCH\n"
	"SHORT PRESS:\n"
	"#  F\n"
	"*  W/N\n"
	"WHILE SCANNING:\n"
	"UP/DN  GO ON THAT WAY\n"
	"0  SKIP\n"
	"1  UNSKIP\n"
	"AFTER F:\n"
	"A/B  REVERSE\n"
	"V/M  CH TO VFO\n"
	"HOLD *  KEY LOCK";

static const char HELP_MENU[] =
	"UP/DN  MOVE\n"
	"0-9  ITEM NUMBER\n"
	"MENU  OPEN / SET\n"
	"EXIT  BACK\n"
	"HOLD EXIT  DELETE APP\n"
	"#  F ON/OFF\n"
	"HOLD *  KEY LOCK\n"
	"LAMP  LIGHT\n"
	"HOLD LAMP  THIS PAGE";

/* added under every app's own */
static const char HELP_APP[] =
	"#  F ON/OFF\n"
	"LAMP  LIGHT";

/* BUTTON MAP's buttons as rows of the help. app 0: every one that does something, as on the main screen; else only
 * those that open this app, which work from the main screen. */
static void help_buttons(const AppDef_t *app)
{
	static const char *const KEY[K_COUNT] = { "=  ", "X2 =  ", "HOLD =  ", "LAMP  ", "HOLD A/B  ", "HOLD V/M  ",
	                                          "HOLD MENU  " };
	bool head = false;

	for (int k = 0; k < K_COUNT; k++) {
		uint8_t a = s_key_act[k];
		SetItem_t it = { .var = &s_key_act[k], .list = L_KEYACT, .style = SET_KEYS };
		char line[40], b[8];
		int i;

		if (a == KA_NONE || (app && (a < KA_APP0 || MODULES_Find((uint8_t)(a - KA_APP0)) != app)))
			continue;
		i = set_index(&it);
		if (i < 0)                       /* an app that is not in the radio now */
			continue;
		if (!head)
			UI_HelpAdd(app ? "FROM MAIN SCREEN:" : "YOUR BUTTONS:");
		head = true;
		copy_text(line, KEY[k], 16);
		unsigned n = 0;
		while (line[n])
			n++;
		copy_text(line + n, set_label(&it, (uint8_t)i, b), sizeof line - n - 1u);
		UI_HelpAdd(line);
	}
}

static void draw_help(void)
{
	const char *lines = HELP_MAIN, *more = 0, *title = "MAIN";

	if (s_help_from == SCREEN_MENU || s_help_from == SCREEN_ABOUT) {
		lines = HELP_MENU;
		title = "MENU";
	} else if (s_help_from == SCREEN_APP && s_app) {
		title = s_app->name;
		lines = s_app->help;
		more = HELP_APP;
	}
	UI_HelpBegin(title, s_help_top);
	if (lines == HELP_MAIN)
		help_buttons(0);
	UI_HelpAdd(lines);
	UI_HelpAdd(more);
	if (more)
		help_buttons(s_app);
	s_help_rows = (uint8_t)UI_HelpEnd();
}

/* ------------------------------------------------------------------------------------------- entry points */
/* Start where we (or the stock app) left off: squelch and the other settings, both sides' VFOs, the active side,
 * and channel mode for a side that was in it. Our own bytes (gStock.ext, saved with the settings) add what stock's
 * records have no place for: the channel each side was on, the volume, and each side's modulation. Without them
 * (a log written by stock), channel mode starts at the first filled channel. */
enum {
	EXT_MAGIC = 0,                   /* EXT_MAGIC_VALUE once we have saved; stock leaves it 0 */
	EXT_VOLUME = 1,                  /* 0-15 */
	EXT_CH_A = 2,                    /* 2 bytes each, little-endian, 0-998; FFFF none (A at 2, B at 4) */
	EXT_MOD_A = 6,                   /* Modulation_t (A at 6, B at 7) */
	EXT_TXLOCK = 8,                  /* TxLock_t + 1 (radio/txlock.h); 0 = not set */
	EXT_REGION = 9,                  /* Region_t + 1; 0 = not set */
	EXT_BATT = 10,                   /* bits 0-1 battery on the status bar: 0 icon, 1 percent, 2 volts; bits 2-3 PC INSTALL: 2 apps, 3 apps + system, bit 4 LOCK PTT,
	                                  * 5 AM FIX off, 6 BLUETOOTH, 7 CHG SLEEP off */
	EXT_EQ = 11,                     /* = key actions + 1 (press 11, double 12, hold 13) in bits 0-5; 0 = the default.
	                                  * The other keys of BUTTON MAP, 6 bits each, are where there was room: LAMP in bits
	                                  * 2-7 of EXT_DEBUG, A/B and V/M in those of EXT_MOD_A's two, MENU in bits 6-7 here */
	EXT_SLEEP = 14,                  /* bits 0-5: sleep time index + 1 (L_SLEEP), 0 = the default; bit 6: AWAKE LED on; bit 7: MIC METER off */
	EXT_BSAVE = 15,                  /* bits 0-2: battery save ratio + 1 (L_BSAVE), 0 = from stock's on/off byte; bits 3-7: MIC GAIN + 1 (the steps off the calibrated gain + 16), 0 = as calibrated */
	EXT_FM = 16,                     /* the FM radio's station, 10 kHz, little-endian (16, 17); 0 = not set */
	EXT_FM_VOL = 18,                 /* bits 0-5: the FM radio's volume + 1, 0 = not set; bits 6-7: the backlight's level */
	EXT_DEBUG = 19,                  /* MENU -> ABOUT's debug switch + 1 (DEBUGGING builds), bits 0-1; 0 = not set (on) */
	EXT_APRS = 20,                   /* the APRS settings, 10 bytes (20-29, radio/aprs.h APRS_Pack); 0s = not set */
	EXT_MAGIC_VALUE = 0xA5,
};

static bool ext_ok(void)
{
	return gStock.ext[EXT_MAGIC] == EXT_MAGIC_VALUE;
}

/* BUTTON MAP's keys as the settings keep them: 6 bits each, the action + 1, 0 = the default (all 0 before we saved) */
static void key_codes(uint8_t c[])
{
	const uint8_t *e = gStock.ext;
	bool ok = ext_ok();

	c[K_EQ] = ok ? e[EXT_EQ] & 63u : 0u;
	c[K_EQ2] = ok ? e[EXT_EQ + 1] & 63u : 0u;
	c[K_EQHOLD] = ok ? e[EXT_EQ + 2] & 63u : 0u;
	c[K_LAMP] = ok ? e[EXT_DEBUG] >> 2 : 0u;
	c[K_AB] = ok ? e[EXT_MOD_A] >> 2 : 0u;
	c[K_VM] = ok ? e[EXT_MOD_A + 1] >> 2 : 0u;
	c[K_MENU] = ok ? (uint8_t)(e[EXT_EQ] >> 6 | (e[EXT_EQ + 1] >> 6) << 2 | (e[EXT_EQ + 2] >> 6) << 4) : 0u;
}

static void start_side(uint8_t side);

/* The FM radio's station and volume, kept with the settings (Sean, 2026-11-27): saved once they have stayed the
 * same FM_SAVE_WAIT_MS (a seek or held UP changes them every tick), or at power-off. */
#define FM_SAVE_WAIT_MS 5000u
static uint16_t s_fm_10k;                /* 10 kHz units; 0 = none yet */
static uint8_t  s_fm_vol = 0xFFu;        /* 0-15; 0xFF = none yet */
static uint16_t s_fm_wait;               /* ms until saved; 0 = nothing to save */

uint32_t APP_FmKhz(void) { return (uint32_t)s_fm_10k * 10u; }
uint8_t  APP_FmVolume(void) { return s_fm_vol; }

/* The APRS settings (call sign, position, icon, beacon), kept with the settings as 10 packed bytes */
static uint8_t s_aprs[10];
static bool    s_hold_saves;             /* an app has the VFO on its own frequency: no saving until it leaves */

void APP_AprsConf(uint8_t out[10])
{
	for (int i = 0; i < 10; i++)
		out[i] = s_aprs[i];
}

void APP_SetAprsConf(const uint8_t in[10])
{
	bool same = true;
	for (int i = 0; i < 10; i++) {
		same = same && s_aprs[i] == in[i];
		s_aprs[i] = in[i];
	}
#if SETTINGS_ENABLE_SAVE
	if (!same)
		save_soon();
#endif
}

void APP_HoldSaves(bool on)
{
	s_hold_saves = on;
}

void APP_SetFm(uint32_t khz, uint8_t vol)
{
	uint16_t f = (uint16_t)(khz / 10u);

	if (f != s_fm_10k || vol != s_fm_vol) {
		s_fm_10k = f;
		s_fm_vol = vol;
		s_fm_wait = FM_SAVE_WAIT_MS;
	}
}

/* The power-on picture: external flash 0x0C0000, 128 x 128 RGB565, low byte first (stock reads these 32 KB at
 * power-on, EMULATOR.md; drawn from Sean's flash dump on the PC, 2026-11-27, it is his own picture). Only read; a
 * blank area (all 0xFF) draws nothing. */
#define SPLASH_ADDR   0x0C0000u
#define SPLASH_MIN_MS 1500u

static bool splash(void)
{
	uint8_t *const b = gScratch;         /* 8 rows a piece; only at power-on, when nothing has the scratch RAM yet
	                                      * (a buffer of its own made the build with FM transmit too big for the RAM) */
	enum { SPLASH_PIECE = 2048 };
	bool blank = true;

	EXTFLASH_Read(SPLASH_ADDR, b, SPLASH_PIECE);
	for (unsigned i = 0; i < SPLASH_PIECE && blank; i++)
		blank = b[i] == 0xFFu;
	if (blank)
		return false;
	/* drawn in the dark, then the backlight on, so it shows all at once (drawn in sight it built up row by row,
	 * Sean, 2026-11-27) */
	BACKLIGHT_Set(false);
	/* a few rows at a time: the flash and the LCD share SPI1 (the LCD's pixels go out by DMA), so each read finishes
	 * before its rows are drawn and each window ends before the next read (Sean, 2026-11-27: reading inside one
	 * open window drew two white rows, then black, then the radio restarted) */
	for (uint32_t a = 0; a < 128u * 128u * 2u; a += SPLASH_PIECE) {
		if (a)
			EXTFLASH_Read(SPLASH_ADDR + a, b, SPLASH_PIECE);
		ST7735S_SetWindow(0, (uint8_t)(a / 256u), 128, (uint8_t)(SPLASH_PIECE / 256u));   /* 256 bytes a row */
		for (unsigned i = 0; i < SPLASH_PIECE; i += 2u)
			ST7735S_PushPixel((uint16_t)(b[i] | b[i + 1u] << 8));
		ST7735S_End();
		SYSTEM_WatchdogClear();
	}
	BACKLIGHT_Set(true);
	return true;
}

static void start_from_stock(void)
{
	SETTINGS_Defaults();
	s_display[0] = s_display[1] = 0;
	s_active = 0;
	side_save();                            /* without stock settings both sides start as the default VFO */
	s_side[1] = s_side[0];
	s_zones = s_xf_ok ? (uint8_t)ZONES_Check() : 0u;
	if (!s_xf_ok || !SETTINGS_Load())
		return;
	bool display_dirty = display_load();
	/* A setting byte outside its menu range shows as the menu's first value (set_value), so it acts as that too:
	 * Sean's VOX byte read OFF in the menu while the VOX code took any non-zero byte as on, and blowing on the mic
	 * keyed the radio (2026-11-27). */
	for (int i = 0; i < SET_COUNT; i++)
		if (*SET_ITEMS[i].var >= SET_ITEMS[i].count)
			*SET_ITEMS[i].var = 0;
	if (gStock.raw[SET_SQUELCH] <= 9)
		gVfo.squelch = gStock.raw[SET_SQUELCH];
	if (ext_ok() && gStock.ext[EXT_VOLUME] <= 15)
		gVfo.volume = gStock.ext[EXT_VOLUME];
	/* stored + 1, so the 0 of a log saved before these bytes existed means "not set"; bad values fall back to HAM */
	if (ext_ok() && gStock.ext[EXT_TXLOCK] && gStock.ext[EXT_REGION])
		TXLOCK_Set((TxLock_t)(gStock.ext[EXT_TXLOCK] - 1u), (Region_t)(gStock.ext[EXT_REGION] - 1u));
	if (ext_ok() && (gStock.ext[EXT_BATT] & 3u) <= 2)
		s_batt_show = gStock.ext[EXT_BATT] & 3u;
	s_am_fix = !(ext_ok() && (gStock.ext[EXT_BATT] & 0x20u));
	gUpdAuto = ext_ok() && (gStock.ext[EXT_BATT] >> 2 & 3u) >= 2u ? (gStock.ext[EXT_BATT] >> 2 & 3u) - 1u : 0;
	s_bt_on = ext_ok() && (gStock.ext[EXT_BATT] & 0x40u) ? 1 : 0;
	s_chg_sleep = !(ext_ok() && (gStock.ext[EXT_BATT] & 0x80u));
	s_lock_ptt = ext_ok() && (gStock.ext[EXT_BATT] & 0x10u) ? 1 : 0;
	if (ext_ok() && (gStock.ext[EXT_SLEEP] & 0x3Fu) && (gStock.ext[EXT_SLEEP] & 0x3Fu) <= SLEEP_N)
		s_sleep_set = (uint8_t)((gStock.ext[EXT_SLEEP] & 0x3Fu) - 1u);
	if (ext_ok()) {                      /* the FM radio's last station and volume */
		uint16_t f = (uint16_t)(gStock.ext[EXT_FM] | gStock.ext[EXT_FM + 1] << 8);
		if (f >= 6400u && f <= 10800u)
			s_fm_10k = f;
		if ((gStock.ext[EXT_FM_VOL] & 63u) && (gStock.ext[EXT_FM_VOL] & 63u) <= 16u)
			s_fm_vol = (uint8_t)((gStock.ext[EXT_FM_VOL] & 63u) - 1u);
		gBacklightLevel = gStock.ext[EXT_FM_VOL] >> 6;
		if (DEBUGGING && (gStock.ext[EXT_DEBUG] & 3u))
			gDebug = (gStock.ext[EXT_DEBUG] & 3u) == 2u;   /* as it was left (Sean, 2026-11-27) */
		for (int i = 0; i < 10; i++)
			s_aprs[i] = gStock.ext[EXT_APRS + i];
	}
	if (ext_ok() && (gStock.ext[EXT_BSAVE] & 7u) && (gStock.ext[EXT_BSAVE] & 7u) <= 4)
		s_bsave = (uint8_t)((gStock.ext[EXT_BSAVE] & 7u) - 1u);
	else
		s_bsave = gStock.raw[SET_POWER_SAVE] ? 3 : 0;
	s_mic_on = ext_ok() && (gStock.ext[EXT_SLEEP] & 0x80u) ? 0u : 1u;
	s_awake_led = ext_ok() && (gStock.ext[EXT_SLEEP] & 0x40u) ? 1u : 0u;
	gRadioMicTrim = ext_ok() && (gStock.ext[EXT_BSAVE] >> 3) ? (uint8_t)((gStock.ext[EXT_BSAVE] >> 3) - 1u) : 15u;
	if (ext_ok()) {
		uint8_t c[K_COUNT];
		key_codes(c);
		for (int i = 0; i < K_COUNT; i++)
			if (c[i]) {
				uint8_t a = (uint8_t)(c[i] - 1u);      /* four apps had numbers of their own */
				s_key_act[i] = a == 10u ? KA_APP0 + MOD_SPECTRUM : a == 11u ? KA_APP0 + MOD_METER
				             : a == 14u ? KA_APP0 + MOD_FCOPY : a == 17u ? KA_APP0 + MOD_WEATHER : a;
			}
		keys_load(c);
	}
	s_side[0].vfo = s_side[1].vfo = gVfo;
	s_side[0].ch = s_side[1].ch = -1;
	for (uint8_t side = 0; side < 2; side++) {
		s_active = side;
		start_side(side);
		side_save();
	}
	s_active = gStock.raw[SET_ACTIVE_SIDE] ? 1 : 0;
	gVfo = s_side[s_active].vfo;
	s_mr = s_side[s_active].mr;
	s_ch = s_side[s_active].ch;
	for (unsigned i = 0; i <= CHANNEL_NAME_MAX; i++)
		s_ch_name[i] = s_side[s_active].name[i];
	RADIO_Apply();
#if SETTINGS_ENABLE_SAVE
	/* Save the private choice first so migration cannot discard it on a failed write. */
	if (display_dirty && (!mode_save() || SETTINGS_SaveSettings()))
		save_soon();
#else
	(void)display_dirty;
#endif
}

/* One side from the stock VFO log and work mode, into the working copy. */
static void start_side(uint8_t side)
{
	gVfo = s_side[side].vfo;
	s_mr = false;
	s_ch = -1;
	s_ch_name[0] = 0;
	if (gStock.have_vfo) {
		const StockVfo_t *v = &gStock.vfo[side];
		gVfo.freq = v->freq;
		gVfo.rx_tone = v->rx_tone;
		gVfo.tx_tone = v->tx_tone;
		gVfo.power = v->power ? POWER_LOW : POWER_HIGH;
		gVfo.narrow = v->narrow;
		gVfo.step = v->step < RADIO_StepCount ? v->step : 4;
		if (v->shift && v->offset)
			gVfo.tx_freq = v->shift > 0 ? v->freq + v->offset : v->freq - v->offset;
		if (v->squelch <= 9u)            /* this side's own squelch (record byte 31); else the shared byte */
			gVfo.squelch = v->squelch;
	}
	if (ext_ok())
		gVfo.mod = (Modulation_t)(gStock.ext[EXT_MOD_A + side] & 3u);
	RADIO_Apply();
	if ((gStock.raw[SET_WORK_MODE] >> (side ? 4 : 0) & 0xFu) == 1) {
		int saved = ext_ok() ? (int)(gStock.ext[EXT_CH_A + 2 * side] | gStock.ext[EXT_CH_A + 2 * side + 1] << 8) : -1;
		int n = saved >= 0 && saved < (int)CHANNEL_COUNT && CHANNEL_Next(saved - 1, +1) == saved
		        ? saved : CHANNEL_Next(-1, +1);     /* the saved channel if it is still filled, else the first */
		if (n >= 0) {
			s_vfo_keep[side] = gVfo;         /* the VFO from the stock log, for VFO/MR later */
			s_vfo_kept[side] = true;
			s_mr = true;
			channel_show(n);
		}
	}
}

/* ------------------------------------------------------------------------------------------- A/B and dual watch */
static void side_save(void)
{
	Side_t *s = &s_side[s_active];

	s->vfo = gVfo;
	s->mr = s_mr;
	s->ch = s_ch;
	for (unsigned i = 0; i <= CHANNEL_NAME_MAX; i++)
		s->name[i] = s_ch_name[i];
}

static void side_load(uint8_t side)
{
	const Side_t *s = &s_side[side];
	uint8_t volume = gVfo.volume;

	s_active = side;
	gVfo = s->vfo;                          /* each side has its own squelch (Sean, 2026-11-27, release 1.0.0) */
	gVfo.volume = volume;                   /* one volume for both sides, as stock */
	s_mr = s->mr;
	s_ch = s->ch;
	for (unsigned i = 0; i <= CHANNEL_NAME_MAX; i++)
		s_ch_name[i] = s->name[i];
	RADIO_Apply();
	if (s_mr && SCAN_Active()) scan_map();
	changed();
}

static void side_switch(void)
{
	dw_end();
	side_save();
	side_load(s_active ^ 1u);
}

/* Tune the other side for a moment. Only the radio settings are swapped in; the screen keeps the active side
 * until the other side opens. */
static void dw_begin(void)
{
	Vfo_t keep = gVfo;

	side_save();
	gVfo = s_side[s_active ^ 1u].vfo;
	gVfo.volume = keep.volume;            /* one volume for both, as stock; the squelch is the other side's own */
	RADIO_Apply();
	s_peek = true;
	s_peek_held = false;
}

static void dw_end(void)
{
	if (!s_peek)
		return;
	s_peek = s_peek_held = false;
	DW_Reset();
	gVfo = s_side[s_active].vfo;
	RADIO_Apply();
}

static void dw_tick(bool busy)
{
	if (RADIO_State() == RADIO_TX)
		DW_Pause();                      /* a reply comes on the same side */
	switch (DW_Tick(gStock.raw[SET_DUAL_WATCH] != 0, busy, RADIO_Carrier(), APP_TICK_MS)) {
	case DW_BEGIN:
		dw_begin();
		break;
	case DW_END:
		dw_end();
		break;
	case DW_HELD:
		s_peek_held = true;
		break;
	default:
		break;
	}
}

#if SETTINGS_ENABLE_SAVE
/* ------------------------------------------------------------------------------------------- saving
 * Only with SETTINGS_ENABLE_SAVE (store/settings.h). As soon as a change is done (the key let go, nothing typed half
 * way, no PTT or scan), the state goes back into the stock layout and both logs are written; an unchanged log is not
 * written, so held keys and repeats don't wear the flash (Sean, 2026-11-22: save at once, not 3 s later). A side in channel mode keeps its stock VFO
 * record: only the work-mode bit says it is in channel mode (the channel number is not known to us yet). */
static bool     s_save_due;

static void save_now(void)
{
	s_save_due = false;
	channel_flush();
	bool mode_ok = mode_save();          /* private choices must reach flash before the stock fallback */
	side_save();
	gStock.ext[EXT_MAGIC] = EXT_MAGIC_VALUE;
	gStock.ext[EXT_VOLUME] = gVfo.volume;
	gStock.ext[EXT_TXLOCK] = (uint8_t)(TXLOCK_Mode() + 1u);
	gStock.ext[EXT_REGION] = (uint8_t)(TXLOCK_Region() + 1u);
	gStock.ext[EXT_BATT] = (uint8_t)(s_batt_show | (gUpdAuto ? (gUpdAuto + 1u) << 2 : 0) | (s_lock_ptt ? 0x10u : 0) | (s_am_fix ? 0 : 0x20u) | (s_bt_on ? 0x40u : 0) | (s_chg_sleep ? 0 : 0x80u));
	gStock.ext[EXT_SLEEP] = (uint8_t)((s_sleep_set + 1u) | (s_mic_on ? 0u : 0x80u) | (s_awake_led ? 0x40u : 0u));   /* bit 7: MIC METER off; bit 6: AWAKE LED on */
	gStock.ext[EXT_BSAVE] = (uint8_t)((s_bsave + 1u) | (gRadioMicTrim == 15u ? 0u : ((gRadioMicTrim + 1u) << 3)));   /* bits 3-7: MIC GAIN + 1, 0 = as calibrated */
	gStock.ext[EXT_FM] = (uint8_t)s_fm_10k;
	gStock.ext[EXT_FM + 1] = (uint8_t)(s_fm_10k >> 8);
	gStock.ext[EXT_FM_VOL] = (uint8_t)((s_fm_vol <= 15u ? s_fm_vol + 1u : 0u) | gBacklightLevel << 6);
	gStock.ext[EXT_DEBUG] = (uint8_t)((DEBUGGING ? gDebug + 1u : gStock.ext[EXT_DEBUG] & 3u) | key6(s_key_act[K_LAMP]) << 2);
	for (int i = 0; i < 10; i++)
		gStock.ext[EXT_APRS + i] = s_aprs[i];
	s_fm_wait = 0;
	gStock.raw[SET_POWER_SAVE] = s_bsave != 0;    /* stock's Save Mode as on/off, as CHIRP shows it */
	for (int i = 0; i < 3; i++)
		gStock.ext[EXT_EQ + i] = (uint8_t)(key6(s_key_act[i]) | (key6(s_key_act[K_MENU]) >> (2 * i) & 3u) << 6);
	for (int i = 0; i < 2; i++) {
		uint16_t ch = s_side[i].ch < 0 ? 0xFFFFu : (uint16_t)s_side[i].ch;
		gStock.ext[EXT_CH_A + 2 * i] = (uint8_t)ch;
		gStock.ext[EXT_CH_A + 2 * i + 1] = (uint8_t)(ch >> 8);
		gStock.ext[EXT_MOD_A + i] = (uint8_t)((unsigned)(s_side[i].mr && s_vfo_kept[i] ? s_vfo_keep[i] : s_side[i].vfo).mod
		                                      | key6(s_key_act[K_AB + i]) << 2);
	}
	/* the active side's VFO's (not a channel's), for stock and CHIRP; each side's in its VFO record */
	gStock.raw[SET_SQUELCH] = s_mr && s_vfo_kept[s_active] ? s_vfo_keep[s_active].squelch : gVfo.squelch;
	gStock.raw[SET_ACTIVE_SIDE] = s_active;
	gStock.raw[SET_WORK_MODE] = (uint8_t)((s_side[0].mr ? 0x01u : 0u) | (s_side[1].mr ? 0x10u : 0u));
	for (int i = 0; i < 2; i++) {
		const Vfo_t *v = s_side[i].mr && s_vfo_kept[i] ? &s_vfo_keep[i] : &s_side[i].vfo;   /* the VFO's, not a channel's */
		StockVfo_t *sv = &gStock.vfo[i];
		sv->squelch = v->squelch;        /* kept in channel mode too: it is the side's, not the VFO frequency's */
		if ((s_side[i].mr && !s_vfo_kept[i]) || v->freq > FREQ_SAVED_MAX)
			continue;
		sv->freq = v->freq;
		sv->rx_tone = v->rx_tone;
		sv->tx_tone = v->tx_tone;
		sv->power = v->power == POWER_LOW;
		sv->narrow = v->narrow;
		sv->step = v->step;
		if (v->tx_freq && v->tx_freq != v->freq) {
			sv->shift = v->tx_freq > v->freq ? 1 : -1;
			sv->offset = v->tx_freq > v->freq ? v->tx_freq - v->freq : v->freq - v->tx_freq;
		} else {
			sv->shift = 0;
			sv->offset = 0;
		}
	}
	int rs = s_xf_ok && mode_ok ? SETTINGS_SaveSettings() : -1;
	int rv = s_xf_ok && gStock.have_vfo ? SETTINGS_SaveVfos() : 0;
	if (rs || rv) {
		/* "SAVE FAIL S1 V0 E5 ST1C": which log failed, the flash driver's reason (extflash.h), status register */
		static char m[24];
		char *p = m, b[4];
		const char *q = "SAVE FAIL S";
		while (*q)
			*p++ = *q++;
		*p++ = rs ? '1' : '0'; *p++ = ' '; *p++ = 'V'; *p++ = rv ? '1' : '0'; *p++ = ' '; *p++ = 'E';
		*p++ = (char)('0' + (s_xf_ok ? EXTFLASH_LastError() % 10u : 9u)); *p++ = ' '; *p++ = 'S'; *p++ = 'T';
		UI_FormatHex(b, EXTFLASH_ReadStatus(), 2);
		*p++ = b[0]; *p++ = b[1]; *p = 0;
		note(m, COLOR_TX);
		RADIO_Beep(300, 400);
	} else {
		note("SAVED", COLOR_ACCENT);
		s_note_ms = 1000u;
	}
}

static void save_tick(bool busy)
{
	if (s_key_held == KEY_INVALID)
		channel_flush();
	if (!s_save_due || busy || s_hold_saves || s_key_held != KEY_INVALID)
		return;
	save_now();
}

static void save_soon(void)
{
	s_save_due = true;
}
#endif

void APP_Init(void)
{
	skip_clear();                       /* .ram2 is not cleared at start-up */
	MODULES_Init();
	APP_HeardClear();
	BOARD_Init();
	IO_BootGuard();                     /* PC6 input/no-pulls, before any app or the wire (app/io.c) */
	ST7735S_KeepDark(true);             /* lit once, with the picture or the main screen (below) */
	ST7735S_Init();
	KEYBOARD_Init();
#ifndef SPLIT_IMAGE                          /* the core does it first (core/core.c) */
	if (UPDATE_Requested()) {
		BACKLIGHT_Set(true);
		UPDATE_Mode();          /* PTT-A + '=' at power-on, as the stock app; does not return */
	}
#endif
	CRASH_Init();               /* exception handlers, the restart record, a safe start after restarts in a row */
	RF_Init();                  /* .ram2 is not cleared: no stale session at power-on */
#if RADIO_ENABLE_TX
	s_vox_tx = false;           /* nor a VOX transmission */
#endif
#if SETTINGS_ENABLE_SAVE
	s_chan.due = false;         /* nor a channel to write */
#endif
	APPDATA_Init();             /* nor a stale record owner (app/appdata.c) */
	SERIALGUARD_Reset();        /* no cable session at power-on (app/serialguard.c) */
#if APP_FM_ENABLE
	gRadioToneHook = FMRX_Tone2; /* sent tones heard locally on the DAC too (issue 96: the BK4819's monitor gave a pop) */
	gRadioBeepHook = FMRX_Beep;  /* key beeps on the MCU's DAC, as stock; not the BK4819 (it blipped on the air) */
#endif
	BK4819_Init();
	/* = held at power-on without PTT-A (the update mode's check, update_radio.c, without the PTT): the menu, opened
	 * at its hidden items (region, TX lock). Read here, as UPDATE_Requested reads it: rows all low, PC2 low. */
	bool hidden_menu = !KEYBOARD_IsPttPressed() && !GPIO_CheckBit(PIN_KEY_COL0);
	s_boot_eq = hidden_menu;             /* also lets the radio transmit under 5 % battery */
#if KEYTEST_ENABLE
	/* a top-row key (wired to GND) held at power-on, PTT not held: the key test */
	if (!hidden_menu && !KEYBOARD_IsPttPressed()) {
		KEY_Code_t k0 = KEYBOARD_Poll();
		if (k0 == KEY_DIRECT0 || k0 == KEY_VM || k0 == KEY_AB || k0 == KEY_LAMP) {
			BACKLIGHT_Set(true);
			KEYTEST_Run();
		}
	}
#endif
	EXTFLASH_Init();
	uint32_t xf_id = EXTFLASH_ReadId();
	s_xf_ok = xf_id == EXTFLASH_ID;
	/* The screen's colors (ui/theme.c): the record, or the defaults when EXIT is held at power-on, which is the
	 * way back from a record that cannot be read. Scanned here, as the key test does, because this is before the
	 * main loop. */
	bool safe_mode = KEYBOARD_Poll() == KEY_EXIT;   /* EXIT held at power-on: a safe start, and the radio off below */
	if (safe_mode)
		CRASH_ForceSafe();
	s_home_skip = CRASH_Safe();          /* the way back from a home app that misbehaves */
	THEME_Init(s_xf_ok && KEYBOARD_Poll() != KEY_EXIT);   /* and with it the two fonts (ui/userfont.c) */
	SHELF_Init();
	MODULES_Reshelve();
	gAppsFlashOk = s_xf_ok;
	if (gAppsFlashOk) {
		mode_load();
		batcal_load();
		HOME_Load();
		s_boot_id = CRASH_Safe() ? 0 : HOME_Boot();
		s_bg_again = s_boot_id;
	}
	if (s_xf_ok) {
		uint8_t *cal = gScratch;         /* copied by CALIB_Set; nothing has the scratch RAM yet at power-on */
		EXTFLASH_Read(CALIB_ADDR, cal, CALIB_LEN);
		CALIB_Set(cal);
		NAME_Load();
	}
	BK4819_Filters();                    /* once: NRFB's per-radio filter sets, from the calibration just read */
	ADC_Init();
	BATTERY_Set(ADC_Read(ADC_CH_BATTERY, 8));
	RADIO_Init();
	if (safe_mode)
		RADIO_Off();                     /* no receive, no transmit until the next start */
	start_from_stock();
	{
		/* "LOAD S1 V1 X1": settings log, VFO log, our extra bytes (channel numbers, volume) found at start-up */
		static char m[] = "LOAD S0 V0 X0";
		m[6] = gStock.have_settings ? '1' : '0';
		m[9] = gStock.have_vfo ? '1' : '0';
		m[12] = ext_ok() ? '1' : '0';
		static char nf[] = "NO EXT FLASH 000000";   /* with the chip id that came back, for a report (issue 158) */
		for (unsigned i = 0; i < 6; i++)
			nf[13 + i] = "0123456789ABCDEF"[(xf_id >> (20 - 4 * i)) & 15u];
		note(s_xf_ok ? m : nf, s_xf_ok ? COLOR_DIM : COLOR_TX);
		if (CRASH_Safe())                /* EXIT held, or restarted early twice in a row: nothing starts by itself */
			note(safe_mode ? "SAFE MODE: RX/TX OFF" : "SAFE START", COLOR_TX);
		else if (CRASH_Restarted())
			note(CRASH_Text(), COLOR_WARN);
	}
#if PROGRAM_ENABLE
	if (s_xf_ok)
		PROGRAM_Init();         /* CHIRP over the cable (app/program.c) */
#endif
#if PROGRAM_ENABLE && PROGRAM_BT && !BT_LE_ENABLE
	BT_Init(PROGRAM_BtReceive);  /* CHIRP over Bluetooth SPP (Bluetooth edition) */
#else
	BT_Init(0);
#endif
	/* The radio's own power-on picture while the beeps' audio starts (Sean, 2026-11-27; ROADMAP 4.8). After
	 * PROGRAM_Init, which starts the LCD again (its pin check) and so cleared a picture drawn before it. */
	bool splash_on = s_xf_ok && !CRASH_Safe() && splash();
	uint32_t splash_t0 = SYSTEM_Ms();    /* held from when it shows */
#if APP_FM_ENABLE
	if (!CRASH_Safe())
		FMRX_BeepPrepare();              /* the beeps' DAC, with everything else ready (behind the picture) */
#endif
	while (splash_on && SYSTEM_Ms() - splash_t0 < SPLASH_MIN_MS)
		SYSTEM_DelayMs(10);
	ST7735S_KeepDark(false);
	BACKLIGHT_Set(true);          /* no picture: the light comes on with the main screen */
#if MON_ENABLE
	gMonBt = s_bt_on && !CRASH_Safe();   /* bg_tick starts it */
#endif
	go(SCREEN_MAIN);
	if (hidden_menu) {
		s_menu_hidden = true;
		s_menu_sec = SEC_SYSTEM;             /* SYSTEM, at the first hidden item */
		s_menu_sel = M_REGION;
		s_menu_edit = 0;
		s_wait_release = true;               /* the = still held is not a press */
		go(SCREEN_MENU);
	}
#if APP_FM_ENABLE && FM_DEV_AUTOSTART
	else if (MODULES_Find(MOD_FMRADIO))
		app_open(MODULES_Find(MOD_FMRADIO));
#endif
}

/* Backlight as the stock setting 0x03: 0 always on, 1-4 = 5/10/15/20 s after the last key, PTT or signal, as stock;
 * 5-8 = 30 s, 1, 2 and 5 min, ours (CHIRP shows those as always on). */
static void light_wake(void)
{
	s_light_ms = 0;
	if (!s_light_on) {
		s_light_on = true;
		BACKLIGHT_Set(true);
	}
}

static void light_tick(void)
{
	uint8_t bl = gStock.raw[SET_BACKLIGHT];

	if (!bl || bl >= sizeof BACKLIGHT_S / sizeof BACKLIGHT_S[0] || !s_light_on)
		return;
	if ((s_light_ms += APP_TICK_MS) >= 1000u * BACKLIGHT_S[bl]) {
		s_light_on = false;
		BACKLIGHT_FadeOut();
	}
}

/* Transmit refusals from the stock settings: busy lockout in VFO mode (0x0F) refuses PTT while a signal is
 * heard; the time-out timer (0x05, n x 15 s) ends a long transmission until PTT is let go. */
/* Under 5 %: transmit refused, unless the radio was switched on with = held (Sean, 2026-11-24) */
static bool tx_batt_locked(void)
{
	return !s_boot_eq && BATTERY_Raw() && BATTERY_Percent() < 5;
}

static bool tx_busy_locked(void)
{
	return !s_mr && gStock.raw[SET_BCL] && RADIO_State() == RADIO_RX_OPEN && (gVfo.squelch || RADIO_Carrier());
}

/* The = key: one press, two presses (the second within EQ_DOUBLE_MS of letting go) and held (EQ_HOLD_MS), each
 * with the action chosen in BUTTON MAP. Only on the main screen with the keys unlocked; a press waits EQ_DOUBLE_MS
 * for a second one only when a double-press action is set. While transmitting, = sends 1750 Hz (app_tick). */
#define EQ_HOLD_MS   500u
#define EQ_DOUBLE_MS 300u

static void key_action(uint8_t a)
{
	switch (a) {
	case KA_MONITOR: RADIO_Monitor(!RADIO_MonitorOn()); break;
	case KA_TEMP_SKIP: temp_skip(); break;
	case KA_SCAN:
		if (SCAN_Active())
			SCAN_Stop();
		else
			scan_start(+1);
		break;
	case KA_AB:    key_main(KEY_ACT_AB); break;
	case KA_VM:    key_main(KEY_ACT_VM); break;
	case KA_BW:    key_main(KEY_ACT_BW); break;
	case KA_LAMP:  lamp_step(); break;
	case KA_POWER: menu_change(M_POWER, 0); RADIO_Apply(); break;
	case KA_DW:    menu_change(M_DW, 0); break;
	case KA_LOCK:
		gStock.raw[SET_KEY_LOCK] = 1;
		note("KEYS LOCKED", COLOR_WARN);
		break;
	case KA_SQL_UP:
	case KA_SQL_DOWN: {                  /* squelch one step, shown on the bottom line (K5 feature 4.19) */
		static char t[12] = "SQUELCH ";
		if (a == KA_SQL_UP ? gVfo.squelch < 9 : gVfo.squelch > 0)
			gVfo.squelch = (uint8_t)(a == KA_SQL_UP ? gVfo.squelch + 1u : gVfo.squelch - 1u);
		RADIO_Apply();
		channel_keep();
		t[8] = (char)('0' + gVfo.squelch);
		t[9] = 0;
		note(t, COLOR_INFO);
		break;
	}
	case KA_REVERSE:                     /* listen on a repeater's input, send on its output; again: back */
		if (gVfo.rx_only || !gVfo.tx_freq || gVfo.tx_freq == gVfo.freq) {
			note("NO SHIFT HERE", COLOR_WARN);
			RADIO_Beep(400, 120);
			return;
		} else {
			uint32_t f = gVfo.freq;
			uint16_t t = gVfo.rx_tone;
			gVfo.freq = gVfo.tx_freq;
			gVfo.tx_freq = f;
			gVfo.rx_tone = gVfo.tx_tone;
			gVfo.tx_tone = t;
			RADIO_Apply();
			note("REVERSE", COLOR_INFO);
		}
		break;
	case KA_TOVFO:                       /* the channel as a VFO that can be tuned and changed */
		if (!s_mr) {
			RADIO_Beep(400, 120);
			return;
		}
		s_mr = false;
		s_ch = -1;
		s_ch_name[0] = 0;
		s_vfo_mode[s_active] = s_mode[s_active];
		mode_save();
		note("CHANNEL TO VFO", COLOR_INFO);
		break;
	default:
		if (a >= KA_APP0)
			app_open(MODULES_Find((uint8_t)(a - KA_APP0)));
		return;
	}
	if (gStock.raw[SET_BEEP])
		RADIO_Beep(1000, 40);
	light_wake();
	changed();
#if SETTINGS_ENABLE_SAVE
	save_soon();
#endif
}

/* the action of a BUTTON MAP key, with its shortcut. It comes later than the key (a hold, or the wait for a second
 * press), when dual watch may be on the other side again: back to the active side first, so that it is not the other
 * side's settings that change and go into the channel shown. */
static void key_do(int k)
{
	uint8_t a = s_key_act[k];

	if (a != KA_LAMP)
		dw_end();

	if (a >= KA_APP0 && s_key_sub[k]) {
		const AppDef_t *app = MODULES_Find((uint8_t)(a - KA_APP0));

		if (app)
			LAUNCH_Shortcut((uint8_t)(a - KA_APP0), s_key_sub[k]);
	}
	key_action(a);
}

static void eq_tick(bool ptt)
{
	static uint8_t  taps;
	static uint16_t ms;
	static bool     held, was, block;
	bool down;

	if (s_mon_held != KEY_INVALID && s_key_held != s_mon_held) {
		s_mon_held = KEY_INVALID;
		RADIO_Monitor(false);
	}
	down = s_key_held == KEY_EQUALS && !s_wait_release && s_screen == SCREEN_MAIN && !ptt
	            && RADIO_State() != RADIO_TX && !gStock.raw[SET_KEY_LOCK] && !s_entry_len;

	/* a = still down from something else (the 1750 Hz tone, the menu, the lock) counts only after it is let go */
	if (s_key_held != KEY_EQUALS)
		block = false;
	else if (!down && !was)
		block = true;
	down = down && !block;

	if (ms < 0xFFFFu - APP_TICK_MS)
		ms += APP_TICK_MS;
	if (down != was)
		ms = 0;
	if (down && !was)
		light_wake();
	if (down && !was && !held)
		taps++;
	if (down && taps == 1 && !held && ms >= EQ_HOLD_MS) {
		held = true;
		taps = 0;
		if (s_key_act[K_EQHOLD] == KA_MONITOR) {
			dw_end();
			RADIO_Monitor(true);         /* open while held */
		} else
			key_do(K_EQHOLD);
	}
	if (!down && held) {
		held = false;
		if (s_key_act[K_EQHOLD] == KA_MONITOR)
			RADIO_Monitor(false);
	}
	if (!down && taps) {
		if (taps >= 2) {
			taps = 0;
			key_do(K_EQ2);
		} else if (s_key_act[K_EQ2] == KA_NONE || ms >= EQ_DOUBLE_MS) {
			taps = 0;
			key_do(K_EQ);
		}
	}
	was = down;
}

/* ------------------------------------------------------------------------------------------- power saving
 * One receiver duty cycle for both, as on the UV-K5 (its app/app.c, FUNCTION_POWER_SAVE): the BK4819 asleep
 * (RADIO_RxSleep: REG_30 = 0, REG_37 = 0x1D00) for an off time, then awake to listen, on A and B in turn when dual
 * watch is on. A carrier keeps it listening up to DUTY_HOLD_MS so a tone can be checked; the squelch opening makes
 * sleep_tick busy, which ends the duty cycle and the radio receives as usual.
 *  - Battery save (MENU -> BAT SAVE): after BSAVE_IDLE_MS idle on the main screen, listen 100 ms, off n x 100 ms.
 *  - Sleep, after F4HWN's SetOff (MENU -> SLEEP, or SLEEP NOW): after the set time the last 10 s blink the
 *    backlight; then the panel sleeps, the backlight is off, listen SLEEP_LISTEN_MS, off SLEEP_OFF_MS; the red
 *    LED blinks every 5 s (F4HWN blinks its red one every 2 s; AWAKE LED blinks the green one awake). A key wakes it (and is not acted on), as does PTT.
 *    The charger wakes it too. With CHG SLEEP off the time does not run while it is charged (SLEEP NOW still works): it
 *    does from the unplugging on, SLEEP_AGAIN_MS of it if the charger had woken it.
 *    A signal wakes it too; SLEEP_AGAIN_MS after that signal it sleeps again (2026-11-29: before, it stayed up for the
 *    whole time set, so with a busy channel it hardly ever slept). An open app that only uses the receiver (SPECTRUM)
 *    is left and entered again at waking; one that plays or records something (FM RADIO, WEATHER, MARINE, APRS,
 *    SUB-GHZ, FREQ COPY, MORSE, BT CHIRP) keeps the receiver on, and so does broadcast FM in the VFO.
 * Asleep, the main loop runs every SLEEP_TICK_MS and the CPU stops in between (SYSTEM_Rest). */
#define SLEEP_OFF_MS    3000u
#define SLEEP_LISTEN_MS  200u
#define SLEEP_WARN_MS  10000u
#define SLEEP_AGAIN_MS 15000u
#define BSAVE_IDLE_MS  10000u
#define BSAVE_LISTEN_MS  100u
#define DUTY_HOLD_MS    1000u

static uint32_t s_cable_ms;             /* when bytes last came in on the cable */
static bool     s_cable_used;

/* Every core refusal that applies to an app's own transmission, in the voice PTT's order, and the cable and key
 * lock too (the goal's phase 4 list). app/rf.c calls this for a request and for every key, the same checks the PTT
 * path runs in this file. A string is the reason; 0 means the radio's own checks are the only ones left.
 *
 * The cable is the serial guard's (app/serialguard.h), not "any byte in 5 s": an unplugged plug's isolated 00/FF is
 * contact noise and must not stop a CW session, while a programming hello or a monitor command (and any other byte,
 * while it is unqualified) must. The voice PTT keeps the plain 5 s rule below, as before. */
AppTxRefusal_t APP_TxRefusal(void)
{
	if (UPD_Busy())
		return APP_TX_UPDATING;
	if (tx_busy_locked())
		return APP_TX_BUSY;
	if (tx_batt_locked())
		return APP_TX_BATTERY;
	if (gStock.raw[SET_KEY_LOCK])
		return APP_TX_LOCK;
	if (SERIALGUARD_Confirmed(SYSTEM_Ms()))
		return APP_TX_CABLE;
	if (SERIALGUARD_Blocked(SYSTEM_Ms()))
		return APP_TX_SERIAL;
	return APP_TX_OK;
}

/* An app that declares APP_RF drives the radio itself: what it hears is its own business. */
#define IS_RF_APP (s_app && MODULES_RfAllowed(s_app))
#if INPUT_ENABLE
/* An app that claims both PTT contacts has them as paddles: raw levels, and it debounces them itself. */
#define PTT_PADDLE INPUT_Claimed(INPUT_PTT)

/* The core's contacts during a bounded radio wait (radio.h, APP_ContactPoll): a CW session's tick is 2 ms, but a mark's
 * 4 ms ramp and its 1 + 5 ms settle run inside RADIO_CwKeyTx, and a tap there must still reach the app. Reads the
 * keyboard and the core's own RAM only: no UART, display or BK4819 work. An edge seen here carries the current tick's
 * time. The same startup, LOCK PTT and paddle-claim gates as APP_Tick decide the level the app sees. */
void APP_ContactPoll(void)
{
	uint32_t raw = INPUT_PttMask(KEYBOARD_IsPttPressed(), KEYBOARD_IsPtt2Pressed());
	uint32_t shown = INPUT_PttShown(raw, s_ptt_filtered, PTT_PADDLE, s_ptt_armed, PTT_LOCKED);

	INPUT_Tick(gAppsUptimeMs, s_key_held, shown, raw | s_ptt_filtered);
}
#endif
static bool     s_asleep;
static uint32_t s_idle_sleep_ms;        /* how long nothing has happened (sleep_tick) */
static uint16_t s_blink_ms;
static uint16_t s_phase_ms;             /* time in this off or listen phase */
static bool     s_listening;            /* the receiver is awake for a listen window */
static bool     s_listen_other;         /* this window is on the other side (dual watch) */
static bool     s_by_signal;            /* woken by a signal, no key since: asleep again SLEEP_AGAIN_MS after it */
static bool     s_sleep_paused;         /* the open app was left for the sleep (s_paused) */

/* Back to the active side: end a listen window on the other side first. */
static void duty_rx_active(void)
{
	if (s_peek)
		dw_end();                        /* the active side again (RADIO_Apply) */
}

static void duty_start(void)
{
	if (s_duty_on)
		return;
	s_duty_on = true;
	s_phase_ms = 0;
	s_listening = false;
	s_listen_other = false;
	RADIO_Monitor(false);
	duty_rx_active();
	RADIO_RxSleep();
}

static void duty_stop(void)
{
	if (!s_duty_on)
		return;
	s_duty_on = false;
	s_listening = false;
	/* a signal heard on the other side: back to the active side, and dual watch finds it again within its cycle */
	duty_rx_active();
	DW_Reset();
	if (RADIO_RxAsleep())
		RADIO_Apply();
}

static void duty_tick(uint16_t off_ms, uint16_t listen_ms)
{
	s_phase_ms = (uint16_t)(s_phase_ms + APP_TICK_MS);
	if (!s_listening) {
		if (s_phase_ms >= off_ms) {          /* listen: the next side in turn with dual watch on, else this one */
			s_phase_ms = 0;
			s_listening = true;
			s_listen_other = gStock.raw[SET_DUAL_WATCH] && s_side[s_active ^ 1u].vfo.squelch && !s_listen_other;
			if (s_listen_other)
				dw_begin();              /* the other side's settings, receiver awake (RADIO_Apply) */
			else
				RADIO_Apply();
		}
	} else if (s_phase_ms >= (RADIO_Carrier() ? DUTY_HOLD_MS : listen_ms)) {
		s_phase_ms = 0;                      /* nothing for this radio: off again */
		s_listening = false;
		duty_rx_active();
		RADIO_RxSleep();
	}
}

static bool sleep_rx_free(void);         /* below */

static void sleep_enter(void)
{
	s_asleep = true;
	s_by_signal = false;
	if (s_screen == SCREEN_APP && s_app && RADIO_Probing() && sleep_rx_free()) {
		TEXT_End();
		s_app->leave();
#if INPUT_ENABLE
		INPUT_Reset(s_app);              /* asleep is not open: its contacts are the radio's (app/input.c) */
#endif
		SERIAL_Reset(s_app);             /* nor is the cable its session (app/serial.c) */
	IO_Reset(s_app);                       /* the pins, the wire and the clock are the radio's again (app/io.c) */
	LIGHT_Reset(s_light_on);          /* the lights, and the backlight as it was (app/light.c) */
		RF_Reset(s_app);
		APPDATA_Reset(s_app);
		s_paused = s_sleep_paused = true;
	}
	s_blink_ms = 0;
	BATTERY_Slept();
	BACKLIGHT_Set(false);
	s_light_on = false;
	ST7735S_Sleep(true);
#if APP_FM_ENABLE
	FMRX_BeepOff();                      /* no DAC current while asleep (an open FM radio keeps it) */
#endif
	if (sleep_rx_free())
		duty_start();
}

static void sleep_wake(void)
{
	s_idle_sleep_ms = 0;
	duty_stop();
	if (!s_asleep)
		return;
	s_asleep = false;
	if (s_sleep_paused && s_paused)
		s_pause_ms = s_by_signal ? 0 : CALL_MS;   /* a key: the app at once; a signal: 5 s after it */
	s_sleep_paused = false;
	if (RADIO_State() != RADIO_RX_OPEN)
		IO_LedRx(false);
	IO_LedTx(false);
	ST7735S_Sleep(false);
#if APP_FM_ENABLE
	FMRX_BeepPrepare();                  /* the beeps' DAC again */
#endif
	s_redraw = true;                     /* the panel kept its picture, but draw it all again anyway */
	s_light_on = false;
	light_wake();
}

static uint16_t s_news_ms;

/* an app has news: the screen on, the green LED three times */
void APP_Notify(void)
{
	sleep_wake();
	light_wake();
	s_news_ms = 600;
	s_call_app = 0;
	if (s_bg)
		s_news = s_bg;
}

/* busy: something that keeps the radio awake (a key down, PTT, transmit, an open squelch, scanning, typing) */
static void sleep_tick(bool busy)
{
	uint32_t limit = (uint32_t)SLEEP_S[s_sleep_set < SLEEP_N ? s_sleep_set : SLEEP_DEFAULT] * 1000u;
	uint8_t bs = s_bsave < 4 ? BSAVE_OFF[s_bsave] : 0;

	gSystemRest = false;
	if (busy) {
		if (s_awake_blink) {
			s_awake_blink = false;
			if (RADIO_State() != RADIO_RX_OPEN)
				IO_LedRx(false);
		}
		if (RADIO_State() == RADIO_RX)
			s_by_signal = false;         /* a key or the like */
		else if (s_asleep)
			s_by_signal = RADIO_State() == RADIO_RX_OPEN;
		sleep_wake();                    /* SLEEP NOW stays pending until the keys are let go */
		return;
	}
	if (s_sleep_now) {
		s_sleep_now = false;
		sleep_enter();
		return;
	}
	if (s_asleep) {                      /* the red LED on for 50 ms every 5 s */
		s_blink_ms = (uint16_t)(((unsigned)s_blink_ms + APP_TICK_MS) % 5000u);
		IO_LedTx(s_blink_ms < 50u);
		if (sleep_rx_free())
			duty_tick(SLEEP_OFF_MS, SLEEP_LISTEN_MS);
		/* the charger comes: the screen on, as with a signal. 300 ms after a listen window the battery is calm again */
		static uint16_t look_ms;
		if (s_duty_on && !s_listening && s_phase_ms >= 300u && !BCAST_On() && (look_ms = (uint16_t)(look_ms + APP_TICK_MS)) >= 100u) {
			look_ms = 0;
			if (BATTERY_WatchSleep(ADC_Sum(ADC_CH_BATTERY, 16))) {
				s_by_signal = true;      /* asleep again after a while */
				sleep_wake();
				return;
			}
		}
		/* the CPU stops between ticks: only with the receiver off, nothing coming in on the cable and no Bluetooth */
		gSystemRest = RADIO_RxAsleep() && !gSystemIdle && !UPD_Busy()
		              && !(s_cable_used && gAppsUptimeMs - s_cable_ms < 5000u)
#if BT_LE_ENABLE
		              && !BTLE_IsOn()
#endif
		              ;
		return;
	}
	s_blink_ms = (uint16_t)(((unsigned)s_blink_ms + APP_TICK_MS) % 5000u);
	if (s_awake_led && !s_news_ms && RADIO_State() == RADIO_RX) {      /* AWAKE LED: the green one, 50 ms every 5 s */
		s_awake_blink = s_blink_ms < 50u;
		IO_LedRx(s_awake_blink);
	} else if (s_awake_blink) {
		s_awake_blink = false;
		IO_LedRx(false);
	}
	if (BATTERY_Charging() && !s_chg_sleep)
		s_idle_sleep_ms = 0;             /* and no battery save: the receiver's going on and off would hide the unplugging */
	else if (s_idle_sleep_ms < 0xFFFF0000u)
		s_idle_sleep_ms += APP_TICK_MS;
	if (s_by_signal && (!limit || limit > SLEEP_AGAIN_MS))
		limit = SLEEP_AGAIN_MS;          /* also after SLEEP NOW with SLEEP off */
	if (limit) {
		if (!s_by_signal && s_idle_sleep_ms + SLEEP_WARN_MS >= limit && s_idle_sleep_ms < limit) {
			/* the last 10 s: the backlight on for 0.5 s every 2 s (as F4HWN) */
			BACKLIGHT_Set((limit - s_idle_sleep_ms) % 2000u >= 1500u);
			s_light_on = false;          /* a key then lights it again (light_wake) */
		}
		if (s_idle_sleep_ms >= limit) {
			sleep_enter();
			return;
		}
	}
	if (bs && s_screen == SCREEN_MAIN && !BCAST_On() && !s_mode_run && s_idle_sleep_ms >= BSAVE_IDLE_MS) {
		duty_start();
		duty_tick((uint16_t)(bs * 100u), BSAVE_LISTEN_MS);
	} else
		duty_stop();
}

/* A PTT pin counts as changed only after PTT_STABLE_MS of the same readings (it bounced on a radio). One reading never
 * stands for more than PTT_READ_MS: after a slow tick a single low one used to be enough, and with the remote control
 * busy PTT-B keyed by itself (Sean, radio, 2026-11-28). A press after a slow tick is looked at for 8 ms more, and while
 * bytes come in on the cable (its contacts are beside the speaker-mic's PTT) it has to stay longer. */
#define PTT_STABLE_MS 40u
#define PTT_CABLE_MS  150u
#define PTT_READ_MS   5u
#define PTT_ARM_MS    1000u        /* both PTTs released this long after power-on before either works */
static bool     s_tx_swapped;      /* the side a PTT transmits on was swapped in; swapped back when TX ends */
static uint16_t s_ptt_arm_ms;
static bool ptt_debounced(bool raw, unsigned i)
{
	static bool    state[2];
	static uint8_t ms[2];
	uint8_t step = (uint8_t)(APP_TICK_MS < PTT_READ_MS ? APP_TICK_MS : PTT_READ_MS);
	uint8_t need = raw && s_cable_used && gAppsUptimeMs - s_cable_ms < 500u ? PTT_CABLE_MS : PTT_STABLE_MS;

	if (raw && !state[i] && APP_TICK_MS > 2u * PTT_READ_MS) {
		for (unsigned k = 0; k < 16u && raw; k++) {
			SYSTEM_DelayUs(500);
			raw = i ? KEYBOARD_IsPtt2Pressed() : KEYBOARD_IsPttPressed();
		}
		step = (uint8_t)(APP_TICK_MS < 20u ? APP_TICK_MS : 20u);
	}
	if (raw == state[i])
		ms[i] = 0;
	else if ((ms[i] = (uint8_t)(ms[i] + step)) >= need) {
		state[i] = raw;
		ms[i] = 0;
	}
	return state[i];
}

/* The battery is empty (app/flat.h). Counted once a second while nothing transmits: FLAT_WARN_S seconds low, then it says so for as long
 * again, asleep it doesn't; then everything goes off. A key or PTT while it says so: FLAT_MORE_MS more, as often as one likes. */
#define FLAT_WARN_S  30u
#define FLAT_MORE_MS 300000u
static uint8_t  s_flat_s;
static bool     s_flat_more;
static uint32_t s_flat_until;

static void flat_enter(void)
{
	sweep_end();
	SCAN_Stop();
	tscan_stop();
	if (s_app) {
		const AppDef_t *a = s_app;
		s_app = 0;
		TEXT_End();
		app_leave(a);
	}
	APP_BackgroundEnd();
	BCAST_Stop();
	dw_end();
	duty_rx_active();
#if SETTINGS_ENABLE_SAVE
	if (s_save_due || s_fm_wait)
		save_now();
#endif
	BACKLIGHT_Set(false);
	ST7735S_Sleep(true);
	IO_Lamp(false);
	IO_LedRx(false);
	IO_LedTx(false);
#if APP_FM_ENABLE
	FMRX_BeepOff();
#endif
	RADIO_RxSleep();
	IO_Amp(0xFF, false);
#if BT_LE_ENABLE
	BT_Init(0);
	for (unsigned i = 0; i < 30u; i++) {     /* the link gets to say so */
		SYSTEM_DelayMs(10);
		BTLE_Tick();
	}
#endif
	FLAT_Run();
}

/* once a second */
static void flat_tick(void)
{
	uint16_t mv = BATTERY_Millivolts();

	if (s_flat_more && (int32_t)(gAppsUptimeMs - s_flat_until) >= 0)
		s_flat_more = false;
	if (mv < FLAT_MIN_MV || mv > FLAT_MV || s_flat_more || BATTERY_Charging() || UPD_Busy()
#if MON_ENABLE
	    || REMSET_Busy()
#endif
	    ) {
		s_flat_s = 0;
		return;
	}
	s_flat_s++;
	if (s_flat_s >= FLAT_WARN_S * (s_asleep ? 1u : 2u))
		flat_enter();
	if (s_flat_s >= FLAT_WARN_S && !s_asleep) {
		if (s_flat_s == FLAT_WARN_S)
			light_wake();
		note("EMPTY: KEY = 5 MIN", COLOR_TX);
		if (s_flat_s % 5u == 0)
			RADIO_Beep(500, 200);
	}
}

/* a key or PTT */
static void flat_key(void)
{
	if (s_flat_s >= FLAT_WARN_S) {
		s_flat_more = true;
		s_flat_until = gAppsUptimeMs + FLAT_MORE_MS;
		note("ON FOR 5 MIN MORE", COLOR_WARN);
	}
	s_flat_s = 0;
}

/* what an app's key or tick returned */
/* Broadcast FM in the VFO (bc_mode): tuning into 87.5-108 MHz picks WFM by itself, leaving 64-108 MHz drops it;
 * the FM receiver plays while the selected side is on WFM on the main screen or in the menus, and stops for an
 * app, a scan, a tone scan, dual watch's look at the other side or a transmission (PTT is refused on WFM by
 * RADIO_Park). It starts once the frequency has stayed BC_SETTLE_MS (starting takes about a second; then retuning
 * is quick). A start that fails is not tried again on that frequency. */
#define BC_SETTLE_MS 300u
static uint32_t s_bc_last[2];            /* each side's frequency at the last tick */
static uint32_t s_bc_fail;               /* the frequency a start failed on */
static uint32_t s_bc_freq;               /* where the FM receiver is tuned */
static uint8_t  s_bc_vol;
static uint16_t s_bc_wait;

static void bc_tick(void)
{
	bool want;

	if (!APP_FM_ENABLE)
		return;
	if (!s_peek) {
		uint32_t f = gVfo.freq, was = s_bc_last[s_active];
		bool auto_now = f >= BCAST_AUTO_MIN && f <= BCAST_MAX, auto_was = was >= BCAST_AUTO_MIN && was <= BCAST_MAX;
		if (f < BCAST_MIN || f > BCAST_MAX)
			gVfo.wfm = false;            /* tuned away: the BK4819 again, on W or N as before */
		else if (auto_now && !auto_was && !CRASH_Safe())
			gVfo.wfm = true;             /* into the broadcast band: WFM (not on a safe start) */
		if (f != was)
			s_bc_wait = 0;
		s_bc_last[s_active] = f;
	}
	want = bc_mode(&gVfo) && !s_peek && s_screen != SCREEN_APP && !SCAN_Active() && !s_tscan && !RADIO_IsOff()
	       && RADIO_State() != RADIO_TX && gVfo.freq != s_bc_fail;
	if (!want) {
		if (BCAST_On())
			BCAST_Stop();
		if (!bc_mode(&gVfo))
			s_bc_fail = 0;
		s_bc_wait = 0;
		return;
	}
	if (!BCAST_On()) {
		if ((s_bc_wait = (uint16_t)(s_bc_wait + APP_TICK_MS)) < BC_SETTLE_MS)
			return;
		s_bc_wait = 0;
		find_free(0);
		dw_end();
		RADIO_Monitor(false);
		if (!BCAST_Start(gVfo.freq, gVfo.volume)) {
			s_bc_fail = gVfo.freq;
			note("FM RECEIVER FAILED", COLOR_TX);
			return;
		}
		s_bc_freq = gVfo.freq;
		s_bc_vol = gVfo.volume;
		s_redraw = true;                 /* the start took about a second */
	}
	if (gVfo.freq != s_bc_freq) {
		s_bc_freq = gVfo.freq;
		BCAST_Tune(s_bc_freq);
	}
	if (gVfo.volume != s_bc_vol) {
		s_bc_vol = gVfo.volume;
		BCAST_Volume(s_bc_vol);
	}
	BCAST_Tick();
}

/* Receive priority (ENABLE_RX_PRIORITY): a call on the selected side (or, with dual watch on, the other one) while an
 * app is open takes over the app's top bar, and the app stays open (Sean, 2026-11-29; before, the main screen came up).
 * An app that leaves the receiver on gVfo: the squelch opening (RADIO_RX_OPEN, tone included) is enough, and it goes on
 * underneath. An app that has the receiver (spectrum, FM: RADIO_Probe*): once a second and side a few ms there
 * (RADIO_ProbePeek), two hits in a row; FM RADIO, which only has the MCU's receiver: all the time (fm_watch). It is left, so the call is heard, and entered again CALL_MS after it.
 * Programming over the cable is never interrupted (a CHIRP session runs inside PROGRAM_Poll); neither is
 * transmitting. */
#ifndef RX_PRIORITY
#define RX_PRIORITY 1
#endif

/* which app is open; a build without that app: never */
#define IS_METER (s_app && s_app == MODULES_Find(MOD_METER))
#define IS_APRS (s_app && s_app == MODULES_Find(MOD_APRS))
#define IS_SUBGHZ (s_app && s_app == MODULES_Find(MOD_SUBGHZ))
#define IS_FCOPY (s_app && s_app == MODULES_Find(MOD_FCOPY))
#define IS_TEXT (s_app && s_app == MODULES_Find(MOD_TEXT))
/* people's own (USER_APP_RX): an app with busy(), but for FIND HUB, whose it is another thing */
#define IS_OWN_RX (s_app && s_app->busy && s_app != MODULES_Find(MOD_FINDHUB))
#define IS_BTCHIRP (s_app && s_app == MODULES_Find(MOD_BTCHIRP))

/* an app with the selected side (APP_RF, SIGNAL METER) or the receiver on its own frequency (APRS, SUB-GHZ, FREQ
 * COPY) or the selected side's modem (TEXT): what it hears is its own business, so it is left open */
static bool hears(void) { return s_app == &APP_UPDATE || IS_RF_APP || IS_METER || IS_APRS || IS_SUBGHZ || IS_FCOPY || IS_TEXT || IS_OWN_RX; }

/* the receiver is free for the duty cycle: no app plays or records with it */
static bool sleep_rx_free(void)
{
	if (BCAST_On())
		return false;
	if (s_screen != SCREEN_APP || !s_app || s_paused)
		return true;
	return !(hears() && !IS_METER) && !IS_BTCHIRP && !RADIO_ProbeListening()
#if APP_FM_ENABLE
	       && s_app != MODULES_Find(MOD_FMRADIO)
#endif
	       ;
}

/* dual watch in the open app: not in one that has the receiver or its own frequency, nor the signal meter (the level
 * would jump), nor while BT CHIRP reads the settings. APP_RF: after 5 s without a signal, so a message isn't cut. */
static bool dw_in_app(void)
{
	static uint16_t quiet_ms;

	if (!s_app || RADIO_Probing() || RADIO_State() == RADIO_TX)
		return false;
	if (IS_BTCHIRP)
		return false;
	if (IS_RF_APP) {                     /* dual watch after 5 s with nothing heard, sent or busy */
		if (s_peek)
			return true;
		if (RADIO_Carrier() || RADIO_CwActive() || (s_app->busy && s_app->busy()))
			quiet_ms = 0;
		else if (quiet_ms < 5000u)
			quiet_ms = (uint16_t)(quiet_ms + APP_TICK_MS);
		return quiet_ms >= 5000u;
	}
	return !hears();
}

#if APP_FM_ENABLE
/* the BK4819 listens to the selected side while FM RADIO plays; with dual watch to both by turns, staying where a signal is
 * looked at (a tone takes a moment) */
static bool fm_watch(void)
{
	static uint8_t at, ms10;
	const Vfo_t *o = &s_side[s_active ^ 1u].vfo;
	bool dw = gStock.raw[SET_DUAL_WATCH] != 0, hit;

	if (!dw)
		at = 0;
	if (dw && ++ms10 >= (RADIO_ProbeWatchBusy() ? 60u : 15u)) {
		ms10 = 0;
		at ^= 1u;
	}
	if (bc_mode(at ? o : &gVfo))         /* broadcast FM: not the BK4819's */
		return false;
	if (at) {
		Vfo_t keep = gVfo;
		side_save();
		gVfo = *o;
		hit = RADIO_ProbeWatch();
		gVfo = keep;
	} else
		hit = RADIO_ProbeWatch();
	return hit;
}
#endif

static bool incoming(void)
{
	static uint16_t ms;
	static uint8_t  hits[2];
	static bool     other;
	uint8_t i;
	bool dw = gStock.raw[SET_DUAL_WATCH] != 0, hit;
	const Vfo_t *o = &s_side[s_active ^ 1u].vfo;

	if (!RX_PRIORITY || RADIO_State() == RADIO_TX || s_ptt_here || (hears() && !s_peek_held)) {
		hits[0] = hits[1] = 0;
		return false;
	}
#if APP_FM_ENABLE
	if (s_app && s_app == MODULES_Find(MOD_FMRADIO))
		return fm_watch();
#endif
	if ((ms = (uint16_t)(ms + APP_TICK_MS)) < (dw ? 500u : 1000u))
		return false;
	ms = 0;
	other = dw && !other;
	i = other;
	if (bc_mode(other ? o : &gVfo))      /* broadcast FM: not the BK4819's */
		return false;
	if (other) {
		Vfo_t keep = gVfo;
		side_save();
		gVfo = *o;
		hit = RADIO_ProbePeek();
		gVfo = keep;
	} else
		hit = RADIO_ProbePeek();
	hits[i] = hit ? (uint8_t)(hits[i] + 1u) : 0;
	if (hits[i] < 2u)
		return false;
	hits[0] = hits[1] = 0;
	return true;
}

static bool in_app(void) { return s_app && (s_screen == SCREEN_APP || s_screen == SCREEN_HELP); }

/* no ticks and keys for the app: it was left for a call, the call is on the other side and the app listens to the
 * receiver itself (APP_RF), or the call is being answered */
static bool app_frozen(void) { return s_paused || s_ptt_call || (IS_RF_APP && s_peek_held); }

/* the games and the like: their keys have nothing to do with the sides, so a call on the other one goes on, and so does
 * looking there (in a game keys come faster than DW_ACTIVE_MS: it never got to look) */
static bool key_keeps_call(KEY_Code_t k)
{
	static const uint8_t IDS[] = { MOD_SNAKE, MOD_TIMER, MOD_HAMREF };

	if (s_screen != SCREEN_APP || !s_app || KEY_BASE(k) == KEY_ACT_EXIT)
		return false;
	for (unsigned i = 0; i < sizeof IDS; i++)
		if (s_app == MODULES_Find(IDS[i]))
			return true;
	{
		const ModHead_t *h = MODULES_HeadOf(s_app);
		return h && (h->flags & MOD_F_QUIET);
	}
}

/* the top bar: side and name or frequency, and the strength */
static void call_show(void)
{
	UiStatus_t *u = &gUiStatus;
	const Side_t *o = &s_side[s_active ^ 1u];
	bool mr = s_peek ? o->mr : s_mr;
	const char *n = s_peek ? o->name : s_ch_name;
	char b[12], *p = u->call;

	*p++ = (char)('A' + (s_active ^ (s_peek ? 1u : 0u)));
	*p++ = ':';
	*p++ = ' ';
	if (!(mr && n[0])) {
		int k = 8;
		n = UI_FormatFreq(b, gVfo.freq);
		while (*n == ' ')
			n++;
		while (k > 6 && b[k] == '0')     /* 462.5625, 146.520 */
			b[k--] = 0;
	}
	copy_text(p, n, (unsigned)(u->call + sizeof u->call - p));
}

static void call_tick(bool ptt)
{
	UiStatus_t *u = &gUiStatus;
	bool tx = RADIO_State() == RADIO_TX;

	if (s_ptt_call && !ptt && !tx && !s_tx_swapped && !s_tail_ms && !s_eot)
		s_ptt_call = false;
	if (!RX_PRIORITY || !in_app()) {
		s_call_ms = 0;
		s_paused = s_ptt_call = false;
		u->call[0] = 0;
		return;
	}
	if (s_ptt_call && tx) {
		s_call_ms = CALL_MS;
		call_show();
		u->call_tx = true;
		u->call_bars = UI_CALL_BARS;
	} else if (!tx && !RADIO_Probing() && RADIO_State() == RADIO_RX_OPEN && gVfo.squelch && !RADIO_MonitorOn()
	           && !(hears() && !s_peek_held)) {
		s_call_ms = CALL_MS;
		call_show();
		u->call_tx = false;
		u->call_bars = meter_bars();
		s_pause_ms = 0;
	} else if (s_call_ms) {
		u->call_tx = false;
		u->call_bars = 0;
		if (!s_ptt_call)
			s_call_ms = s_call_ms > APP_TICK_MS ? (uint16_t)(s_call_ms - APP_TICK_MS) : 0;
	}
	if (!s_call_ms)
		u->call[0] = 0;
	if (!s_paused || s_asleep)           /* left for a call, or for the sleep (sleep_enter) */
		return;
	if (ptt || RADIO_State() != RADIO_RX || s_peek_held || s_tx_swapped || s_tail_ms || s_eot || s_screen != SCREEN_APP) {
		s_pause_ms = 0;                  /* still talking, or answering */
		return;
	}
	if ((s_pause_ms = (uint16_t)(s_pause_ms + APP_TICK_MS)) < CALL_MS)
		return;
	s_paused = false;
	dw_end();
	BCAST_Stop();
#if INPUT_ENABLE
	INPUT_Open(s_app);                   /* back from the call or the sleep: the contacts are its own (app/input.c) */
#endif
	SERIAL_Open(s_app);                  /* and it may claim the cable again (app/serial.c) */
	IO_Open(s_app);                      /* and the pins, the wire and the clock (app/io.c) */
	RF_Open(s_app);                      /* and the radio, if it declares APP_RF (app/rf.c) */
	APPDATA_Open(s_app);                 /* and its own bytes again (app/appdata.c) */
	s_app->enter();
	s_redraw = true;
}

static void find_tick(void)
{
#ifdef MOD_FINDHUB                       /* FIND HUB is an app of the apps repo since 2026-12-03 */
	const AppDef_t *f = BT_LE_ENABLE ? MODULES_Find(MOD_FINDHUB) : 0;
#else
	const AppDef_t *f = 0;
#endif

	if (!f || s_app == f || s_app == &APP_UPDATE || UPD_Busy())   /* it may be written just now (app_open ended it) */
		return;
	if (BCAST_On() || hears() || bt_app(s_app))
		f->leave();
	else
		f->busy();
}

/* The home app takes the main screen's place, as soon as the radio is not in the middle of something there. */
static void home_tick(bool ptt)
{
	uint8_t id = HOME_Get();
	const AppDef_t *a;

	if (!id || s_home_skip || s_app || s_screen != SCREEN_MAIN || ptt || s_key_held != KEY_INVALID)
		return;
	if (RADIO_State() == RADIO_TX || s_tx_swapped || s_tail_ms || s_eot || s_entry_len || SCAN_Active() || s_tscan
	    || UPD_WantsScreen())
		return;
	if (!(a = MODULES_Find(id))) {
		if (gAppsFlashOk)
			HOME_Forget();               /* it was taken off the radio */
		return;
	}
	app_open(a);
	if (!s_app)
		s_home_skip = true;              /* it did not load: the normal screen until the next power-on */
}

static void app_result(AppsResult_t r)
{
	if (r == APPS_RELOAD) {              /* BT CHIRP wrote new channels and settings: as after a cable upload */
		start_from_stock();
		return;
	}
	if (r != APPS_STAY) {
		const AppDef_t *next;
		bool home = home_open();
		app_close(r);
		if ((next = TASKS_Chosen()) != 0 || (next = LAUNCH_Next()) != 0)   /* TASK MANAGER, or the app asked for one */
			app_open(next);
		else if (r == APPS_EXIT && s_go_sec >= 0) {
			if (s_screen != SCREEN_MENU)
				go(SCREEN_MENU);         /* the app asked for a place in the menu (MenuFeature_t open) */
			menu_open(s_go_sec, s_go_row);
		} else if (home && r == APPS_EXIT && s_screen == SCREEN_MAIN) {
			go(SCREEN_MENU);             /* the home app's way to the menu; leaving the menu comes back to it */
			s_menu_sec = -1;
			s_menu_edit = 0;
		}
		s_go_sec = -1;
	}
}

#if RADIO_ENABLE_TX
/* VOX (stock setting 0x3A), not while PTT is held, scanning or in a menu, nor before PTT is armed at start-up. VOX
 * ends only a transmission it started (s_vox_tx), not PTT's tail, roger or PTT-ID, nor an app's. A VOX
 * transmission that runs into one of these ends, except under PTT, which takes it over. */
static void vox_tick(bool ptt)
{
	bool may = gStock.raw[0x3A] == 1u && s_ptt_armed && !ptt && !SCAN_Active() && !s_tscan && s_screen == SCREEN_MAIN;

	if (RADIO_State() != RADIO_TX || ptt)
		s_vox_tx = false;                /* it ended some other way, or PTT has it now */
	if (!may) {
		if (s_vox_tx) {
			s_vox_tx = false;
			RADIO_EndTx();
		}
		return;
	}
	if (RADIO_State() == RADIO_TX && !s_vox_tx)
		return;                          /* someone else's transmission */
	uint16_t a = ADC_Read(ADC_CH_PA1, 1);
	VoxAction_t v = VOX_Tick(a == 0xFFFFu ? 0 : (uint8_t)(a >> 2), gStock.raw[0x02], gStock.raw[0x20], s_vox_tx,
	                         APP_TICK_MS);

	if (v == VOX_START && !UPD_Busy() && !tx_busy_locked() && !tx_batt_locked()) {
		dw_end();
		s_vox_tx = RADIO_StartTx();
		if (s_vox_tx && DEBUG_ON)
			note("TX BY VOX", COLOR_WARN);
	} else if (v == VOX_STOP) {
		s_vox_tx = false;
		RADIO_EndTx();
	}
}
#endif

void APP_Tick(void)
{
	KEY_Code_t k;
	bool ptt;

	SYSTEM_WatchdogClear();
	if (RF_SessionActive())
		gSystemRest = false;              /* the real-time session keeps the 2 ms loop; never rest */
	if (UPD_WantsScreen() && RADIO_State() != RADIO_TX) {   /* the PC has an update: ask (app/updater.h) */
		if (s_app && s_app != &APP_UPDATE)
			app_close(APPS_EXIT);
		if (s_app != &APP_UPDATE) {
			app_open(&APP_UPDATE);
			s_app_from = SCREEN_MAIN;
			light_wake();
		}
	}
#if BT_LE_ENABLE
	if (!RF_SessionActive() || RF_ServiceDue(RF_SERVICE_BT))
		BTLE_Tick();                     /* the Bluetooth controller, while an app has it on (10 ms while in a session) */
#endif
#if INPUT_ENABLE
	/* A guarded RF app that owns both paddle inputs has the accessory to itself. */
	bool pause_cable = INPUT_Claimed(INPUT_PTT) && s_app && MODULES_RfAllowed(s_app)
	                   && !UPD_Busy() && !REMSET_Busy();
#else
	const bool pause_cable = false;
#endif
	if (PROGRAM_ENABLE)
		PROGRAM_PauseCable(pause_cable);

	if (PROGRAM_ENABLE && s_xf_ok && RADIO_State() != RADIO_TX
	    && (!RF_SessionActive() || RF_ServiceDue(RF_SERVICE_SERIAL))) {
#if MON_ENABLE
		int p = PROGRAM_IDLE;
#if PROGRAM_BT
		if (gMonBt && !s_app && !UPD_Busy() && !REMSET_Busy())
			p = PROGRAM_PollBt();        /* programming on the remote's link (MON_BtReceive); a BT app polls its own */
#endif
		if (p == PROGRAM_IDLE && !pause_cable) {
			uint8_t mb[32];
			int mn = UART_Receive(mb, sizeof mb, 0);
			if (mn > 0) {
				s_cable_ms = gAppsUptimeMs;
				s_cable_used = true;
			}
			MON_Feed(mb, mn);           /* monitor commands first, then CHIRP sees the same bytes */
			for (int more = 0; (UPD_Busy() || REMSET_Busy()) && mn > 0 && more < 64; more++) {
				mn = UART_Receive(mb, sizeof mb, 0);
				MON_Feed(mb, mn);
			}
			p = UPD_Busy() || REMSET_Busy() ? PROGRAM_IDLE : PROGRAM_PollBytes(mb, mn);
		}
		if (UPD_Busy() || REMSET_Busy() || p != PROGRAM_IDLE) {
			SERIAL_LinkTaken();          /* an update, a picture or a session (Bluetooth too) has the link (app/serial.c) */
			IO_LinkTaken();              /* and the app's pin, stream and fast clock go with it (app/io.c) */
			RF_LinkTaken();              /* and the radio (app/rf.c) */
		}
#else
		int p = PROGRAM_Poll();          /* a whole CHIRP session runs inside this call */
#endif
		if (p == PROGRAM_IDLE)
			MON_PUMP();
		/* An open app is closed before the reload: its leave() puts back what it changed (the VFO, the receiver, the
		 * held saves) and must not write old values over the new ones. */
		if (p != PROGRAM_IDLE && s_app)
			app_close(APPS_EXIT);
		if (p == PROGRAM_DONE_WRITTEN) {
#if SETTINGS_ENABLE_SAVE
			s_chan.due = false;          /* the PC's channels, not one still waiting */
#endif
			start_from_stock();          /* new channels and settings */
			if (s_mr && SCAN_Active()) scan_map();
		}
		if (p != PROGRAM_IDLE) {
			go(SCREEN_MAIN);
			return;
		}
	}

	/* power switch: PB11 high = off (stock sub_01E4C978); act after 0.2 s */
	if (POWER_SWITCH_OFF()) {             /* the FM transmitter drives PB11: read it as an input for a moment */
		if ((s_off_ticks = (uint16_t)(s_off_ticks + APP_TICK_MS)) >= 200u) {
			RADIO_EndTx();
			if (s_app) {                 /* its leave puts back what it changed (the APRS app's VFO) */
				const AppDef_t *a = s_app;
				s_app = 0;
				app_leave(a);
			}
#if SETTINGS_ENABLE_SAVE
			if (s_save_due || s_fm_wait) {   /* a change not saved yet (key still held): save it now */
				dw_end();
				save_now();
			}
#endif
			IO_Amp(0xFF, false);
			BACKLIGHT_FadeOut();         /* the screen dims out, then the power goes */
			uint8_t back = 0;
			while (BACKLIGHT_Fading()) {
				SYSTEM_DelayMs(10);
				SYSTEM_WatchdogClear();
				BACKLIGHT_Refresh(10);
				/* switched on again while it dims (Sean, 2026-12-17): restart now, don't wait for the fade. The power
				 * latch is still held, so the chip's own restart (as updater.c's) is a power-on. Two reads in a row, so that
				 * contact bounce is not taken for it. */
				back = POWER_SWITCH_OFF() ? 0u : (uint8_t)(back + 1u);
				if (back >= 2u) {
					CRASH_CleanOff();
					IRQ_GlobalOff();
					P33_Write(0xA0u, 0x10u);
					for (;;)
						;
				}
			}
			CRASH_CleanOff();            /* switched off: not a crash */
			BOARD_PowerOff();
		}
	} else
		s_off_ticks = 0;

	/* PTT; PTT-A transmits on side A and PTT-B on side B (see below). Neither counts until both have read released for
	 * PTT_ARM_MS since power-on: on a radio (2026-11-24) the radio switched to B and keyed 1-3 short blips at every
	 * start-up, so PTT-B (PA12) reads low for a while as the board powers up. A PTT held at power-on is ignored
	 * until it is let go. */
	bool raw_a = KEYBOARD_IsPttPressed(), raw_b = KEYBOARD_IsPtt2Pressed();
#if INPUT_ENABLE
	/* A paddle app debounces for itself. The 40/150 ms voice filter can miss taps and hide release gaps. */
	bool paddle = PTT_PADDLE;
	uint32_t raw_ptt = INPUT_PttMask(raw_a, raw_b);
#else
	const bool paddle = false;
#endif
	bool ptt_a = ptt_debounced(raw_a && !paddle, 0), ptt_b = ptt_debounced(raw_b && !paddle, 1);
#if INPUT_ENABLE
	s_ptt_filtered = INPUT_PttMask(ptt_a, ptt_b);
#endif
	if (!s_ptt_armed) {
		if (raw_a || raw_b)
			s_ptt_arm_ms = 0;
		else if ((s_ptt_arm_ms += APP_TICK_MS) >= PTT_ARM_MS)
			s_ptt_armed = true;
		ptt_a = ptt_b = false;
	}
	/* LOCK PTT on and the keys locked: PTT does nothing (said once a press) */
	bool ptt_locked = PTT_LOCKED;
	if (ptt_locked) {
		static bool said;
		if ((ptt_a || ptt_b) && !said)
			note("LOCKED: HOLD *", COLOR_WARN);
		said = ptt_a || ptt_b;
		ptt_a = ptt_b = false;
	}
#if INPUT_ENABLE
	uint32_t app_ptt = INPUT_PttShown(raw_ptt, INPUT_PttMask(ptt_a, ptt_b), paddle, s_ptt_armed, ptt_locked);
	/* An app that claimed one reads it through the feature's down() and edges() instead: it does not key the radio,
	 * leave the app or answer a call, and one held since the app left (INPUT_Reset) is not the radio's until it has been
	 * let go. */
	ptt_a = ptt_a && !INPUT_Taken(INPUT_BIT(INPUT_PTT_A));
	ptt_b = ptt_b && !INPUT_Taken(INPUT_BIT(INPUT_PTT_B));
#endif
	ptt = ptt_a || ptt_b;
	if (ptt && s_screen == SCREEN_APP && s_app && s_call_ms && !s_ptt_down && !RADIO_Probing())
		s_ptt_call = true;               /* answering a call shown on the app's bar: each PTT its side, the app stays */
	if (s_ptt_call)
		;
	else if (ptt && s_screen == SCREEN_APP && s_app && s_app->ptt_stays)
		s_ptt_here = true;               /* the signal meter: transmit on its side, the screen stays */
	else if (ptt && s_screen == SCREEN_APP) { /* PTT leaves an app (the spectrum has the receiver) */
		const AppDef_t *a = s_app;
		bool tunes = a && a->ptt_tunes && !s_paused;
		s_app = 0;
		app_leave(a);
		if (tunes) {
			/* the spectrum: transmit where it is tuned, on the selected side, whichever PTT (Sean, 2026-11-24) */
			if (gAppsTune && gAppsTune != gVfo.freq) {
				if (s_mr)
					menu_change(M_MEM, 0);
				s_ch = -1;
				gVfo.tx_freq = 0;
				gVfo.rx_only = false;
				vfo_retune(gAppsTune);
				RADIO_Apply();
			}
			s_ptt_here = true;
		}
		go(SCREEN_MAIN);
	}
	if (ptt) {
		dw_end();
		tscan_stop();
	}
	if (ptt && !s_ptt_down && (s_tail_ms || s_eot)) {   /* pressed again during the tail: start over */
		s_tail_ms = 0;
		s_eot = false;
		DTMFSEQ_Stop();
		RADIO_EndTx();
	}
	if (ptt && !s_ptt_down) {
		/* each PTT transmits on its own side (A wins if both), without changing the selection: the other side is
		 * swapped in for the transmission and swapped back when it ends (s_tx_swapped). Only A/B changes the
		 * selected side (Sean, 2026-11-24: PTT-B used to make B the selected side, and PTT-A sent on B then). */
		uint8_t want = s_ptt_here ? s_active : ptt_a ? 0u : 1u;
		if (s_active != want) {
			side_switch();
			s_tx_swapped = !s_tx_swapped;
		}
		light_wake();
		gTotTx.tot_hit = false;
#if RADIO_ENABLE_TX
		bool by_vox = s_vox_tx && RADIO_State() == RADIO_TX;   /* PTT takes it over (vox_tick): nothing to refuse */
#else
		const bool by_vox = false;
#endif
		gTotTx.tx_why = by_vox ? 0 : UPD_Busy() ? "NO TX: UPDATING" : tx_busy_locked() ? "NO TX: BUSY" : tx_batt_locked() ? "NO TX: BATTERY LOW" : RADIO_TxRefusal();
		gTotTx.tx_refused = gTotTx.tx_why || (!by_vox && !RADIO_StartTx());
		if (gTotTx.tx_refused)
			RADIO_Beep(400, 150);
		else {
			ptt_id_start(1);                 /* the up code also when PTT takes over a VOX transmission */
			if (DEBUG_ON && !by_vox)                    /* what keyed it (Sean, 2026-11-27: TX on EXIT and on blowing into the mic) */
				note(ptt_a && ptt_b ? "TX BY PTT-A+B" : ptt_a ? "TX BY PTT-A" : "TX BY PTT-B", COLOR_WARN);
		}
	} else if (!ptt && s_ptt_down) {
		if (RADIO_State() == RADIO_TX) {
			DTMFSEQ_Stop();                /* an up code still going is cut short */
			RADIO_TxToneOff();
			s_eot = ptt_id_start(2);
			if (!s_eot)
				tx_release();
		}
		gTotTx.tx_refused = gTotTx.tot_hit = false;
	}
	s_ptt_down = ptt;
	if (!ptt)
		s_ptt_here = false;

	if (RADIO_State() != RADIO_TX) {
		DTMFSEQ_Stop();
		s_eot = false;
	} else
		ptt_id_tick();
	if (s_tail_ms && (s_tail_ms = s_tail_ms > APP_TICK_MS ? (uint16_t)(s_tail_ms - APP_TICK_MS) : 0) == 0) {
		RADIO_EndTx();
		/* stock 0x01E4FF94: setting 0x15 x 100 ms with the receive audio held off */
		RADIO_MuteRx((uint16_t)((gStock.raw[SET_RPT_CLEAR] < 30 ? gStock.raw[SET_RPT_CLEAR] : 30) * 100u));
	}
	if (s_tx_swapped && !ptt && !s_tail_ms && !s_eot && RADIO_State() != RADIO_TX) {
		side_switch();                     /* the transmission on the other side is over: back to the selected one */
		s_tx_swapped = false;
		if (gStock.raw[SET_DUAL_WATCH] && (s_screen == SCREEN_MAIN || s_ptt_call)) {   /* the reply comes there: listen a moment more */
			dw_begin();
			s_peek_held = true;
			DW_HoldOther();
		}
	}
	{
		/* radio.c counts in 10 ms steps (beep length, squelch open / close, tone checks): one step each 10 ms of real
		 * time, however often this tick runs (Sean, 2026-11-27: at 2 ms ticks the beeps ran 5x long) */
		static uint16_t radio_ms;
		radio_ms = (uint16_t)(radio_ms + APP_TICK_MS);
		while (radio_ms >= 10u) {
			radio_ms = (uint16_t)(radio_ms - 10u);
			gRadioAmFix = s_am_fix && !s_app;   /* not under an app: some read the level */
			RADIO_Tick();
		}
	}
	AUDIO_Tick(!s_app && !gAppMode);     /* the wire's sound to the phone on the main screen (app/audiolink.h) */
	gAppsUptimeMs += APP_TICK_MS;
	CRASH_Tick(gAppsUptimeMs);
#if APP_FM_ENABLE
	FMRX_BeepTick(APP_TICK_MS);          /* keeps the beep's samples coming; the DAC off after 3 s quiet */
#endif
	{
		static RadioState_t last;
		RadioState_t st = RADIO_State();
		if (st != last)
			s_trx_ms = 0;
		else if (st != RADIO_RX && s_trx_ms < 0xFFFF0000u)
			s_trx_ms += APP_TICK_MS;
		last = st;
	}
	TOT_AppTick(&s_tx_ms, &s_tot_left_s, RADIO_State() == RADIO_TX, gStock.raw[SET_TOT], APP_TICK_MS);
	/* What is keyed because an app asked for it: not while PTT is held (voice, even under a ptt_stays app) and not
	 * through the tail or the PTT-ID code after it. That is what the ceiling counts, so the radio's own
	 * transmissions keep the TX TIMEOUT rule and nothing else (app/apptx.c). */
	bool app_tx = (s_app != 0 || s_bg != 0) && !s_ptt_down && !s_tail_ms && !s_eot;
	if (APPTX_Tick(APP_TICK_MS, app_tx, gStock.raw[SET_TOT])) {
		gTotTx.tot_hit = gTotTx.tx_refused = true;
		gTotTx.tx_why = "TX TIME OUT";
		RADIO_Beep(400, 300);
	}
	APPTX_Guard();                       /* the PA off behind a transmission that ended without RADIO_EndTx */
	RF_Tick();                           /* the app RF deadline, and the core taking the radio (app/rf.c) */
	tscan_tick();
	entry_tick();
	heard_tick();
	dtmf_tick();
	cw_tick();
#if RADIO_ENABLE_TX
	vox_tick(ptt);
#endif
	BT_Quiet(RADIO_State() == RADIO_TX);   /* the Bluetooth chip's advertising is heard in the transmitted audio */
	/* the microphone meter on the bottom line, after the MIC GAIN: the BK4819's voice amplitude (REG_64, which the UV-K5
	 * firmware also reads for its transmit bar), on a log scale: 6 dB a segment from 8, a quarter segment a step, kept at
	 * its peak and let fall by a step a tick. Not measured on a radio: the scale is a guess. */
	if (s_mic_on && RADIO_State() == RADIO_TX && s_screen == SCREEN_MAIN) {
		uint16_t a = BK4819_GetVoiceLevel();
		uint8_t m = 0;

		if (a >= 8u) {
			unsigned b = 4;                      /* the bit length of a, from 4 */

			while (b < 15u && (a >> b))
				b++;
			m = (uint8_t)((b - 3u) * 4u + ((a >> (b - 3u)) & 3u));   /* 8..15 = 4..7 */
		}
		s_mic = m > s_mic ? m : (uint8_t)(s_mic ? s_mic - 1u : 0u);
	} else
		s_mic = 0;
	bc_tick();
	/* Squelch 0 on the active side is a signal that never ends, so dual watch stays on it, as stock does (issue 89).
	 * A side at squelch 0 that isn't the active one is not jumped to either: it would be noise every time (Sean,
	 * 2026-12-16). The active side's own squelch: during a peek gVfo holds the other side's. */
	bool sq_open = !(s_peek ? s_side[s_active].vfo.squelch : gVfo.squelch) || !s_side[s_active ^ 1u].vfo.squelch;
	/* shown on the main screen: paused by a key entry, a scan, a signal, the 2 s after one... (battery save looks at both
	 * sides in turn by itself) */
		s_dw_runs = gStock.raw[SET_DUAL_WATCH] && !RADIO_OverlayOn() && !(ptt || RADIO_MonitorOn() || s_tscan || SCAN_Active() || s_entry_len || s_mode[s_active]
	            || RADIO_State() == RADIO_TX || s_tail_ms || s_peek_held || DW_Waiting() || (!s_peek && RADIO_Carrier())
	            || sq_open || cw_shown() || bc_mode(&gVfo) || bc_mode(&s_side[s_active ^ 1u].vfo));
	if (!s_duty_on && !RADIO_OverlayOn()) /* not while broadcast FM or the APP_RF overlay owns receive */
		dw_tick(ptt || RADIO_MonitorOn() || sq_open || s_tscan || SCAN_Active() || s_entry_len || s_mode[s_active]   /* a mode keeps its side */
		        || !(s_screen == SCREEN_MAIN || (s_screen == SCREEN_APP && dw_in_app()))
		        || RADIO_State() == RADIO_TX || (s_screen == SCREEN_MAIN && cw_shown()) || bc_mode(&gVfo) || bc_mode(&s_side[s_active ^ 1u].vfo));
	if (RADIO_State() == RADIO_RX_OPEN)
		light_wake();
	else
		light_tick();
	BACKLIGHT_Refresh(APP_TICK_MS);
	if (UPD_KeepsLight())
		light_wake();
	if (ptt)
		SCAN_Stop();
	else
		scan_tick();
	if (!SCAN_Active())
		sweep_end();

	/* battery about once a second, never while transmitting (the voltage sags) */
	if (RADIO_State() == RADIO_TX) {
		BATTERY_Sagged();
		s_flat_s = 0;
	}
	if ((s_batt_ticks = (uint16_t)(s_batt_ticks + APP_TICK_MS)) >= 1000u && RADIO_State() != RADIO_TX) {
		/* A reading holds the receive wire's sampling for about 10 ms (driver/wire.h): once a second that put a hole in every
		 * decoder's audio (P25 lost frames, 2026-12-11). While the wire is in use, read about every 10 s, the last value between. */
		uint32_t sum = WIRE_On() && gAppsUptimeMs % 10000u >= 1500u && BATTERY_Raw() ? (uint32_t)BATTERY_Raw() * 128u
		             : ADC_Sum(ADC_CH_BATTERY, 32);
		s_batt_ticks = 0;
		SCANSKIP_Tick(&s_skip, SYSTEM_Ms());
		BATTERY_Set(sum == 0xFFFFFFFFu ? 0xFFFF : (uint16_t)(sum / 32u));
		/* what draws current: while a station is heard or an app plays it changes all the time */
		bool was = BATTERY_Charging();
		uint8_t full = BATTERY_Full();
		BATTERY_Watch(sum, s_asleep || s_app || RADIO_State() == RADIO_RX_OPEN ? 0
		              : 1u | (uint32_t)RADIO_State() << 1 | (uint32_t)s_light_on << 5 | (uint32_t)s_lamp_mode << 6 | (uint32_t)SCAN_Active() << 8
		                | (uint32_t)s_screen << 9);
		batcal_save(full);
		if (BATTERY_Charging() && !was)
			light_wake();
		flat_tick();
	}
	{
		/* under 5 %: "BATTERY LOW" and a low beep at once, then every minute (not while transmitting or asleep) */
		static uint32_t warn_ms = 60000u;
		if (BATTERY_Raw() && BATTERY_Percent() < 5 && s_flat_s < FLAT_WARN_S) {
			if ((warn_ms += APP_TICK_MS) >= 60000u && RADIO_State() != RADIO_TX && !s_asleep) {
				warn_ms = 0;
				note("BATTERY LOW", COLOR_TX);
				RADIO_Beep(500, 300);
			}
		} else
			warn_ms = 60000u;
	}

	k = key_event();
#if INPUT_ENABLE
	INPUT_Tick(gAppsUptimeMs, s_key_held, app_ptt, raw_ptt | s_ptt_filtered);
	/* a key an app claimed is that app's: it is read through the feature's down() and edges() and goes no further here
	 * (EXIT cannot be claimed). s_key_held still knows it is down, and the feature has its edge. */
	if (k != KEY_INVALID && (unsigned)KEY_BASE(k) < 32u && INPUT_Taken(INPUT_BIT((unsigned)KEY_BASE(k))))
		k = KEY_INVALID;
#endif
	if (s_asleep && (k != KEY_INVALID || s_key_held != KEY_INVALID)) {
		sleep_wake();                      /* the key that wakes the radio does nothing else */
		k = KEY_INVALID;
		s_wait_release = true;
	}
	/* while transmitting, a held digit, * or # sends its DTMF pair (stock 0x01E5457E / 0x01E5072C) */
	if (RADIO_State() == RADIO_TX && DTMFSEQ_Busy())
		k = KEY_INVALID;                   /* keys wait while a PTT-ID is sent */
	else if (RADIO_State() == RADIO_TX) {
		/* the tone starts when the key goes down: digits on the main screen have a held job, so their key event
		 * only comes when they are let go (1.0.20: no DTMF from the keypad at all) */
		static KEY_Code_t tone_key = KEY_INVALID;
		int d = KEY_Digit(s_key_held);

		if (s_key_held == KEY_STAR)
			d = 14;
		else if (s_key_held == KEY_HASH)
			d = 15;
		else if (s_key_held == KEY_EQUALS)
			d = 19;                        /* = held: the 1750 Hz repeater tone burst (K5 feature 1.14) */
		if (d >= 0) {
			if (s_key_held != tone_key)
				RADIO_TxTone((uint8_t)d, gStock.raw[SET_DTMF_MON] & 1u);
			k = KEY_INVALID;
		} else {
			if (tone_key != KEY_INVALID && RADIO_TxToneOn())   /* only the tone a key started: not the roger */
				RADIO_TxToneOff();
			if (KEY_Digit(k) >= 0 || k == KEY_STAR || k == KEY_HASH || k == KEY_EQUALS)
				k = KEY_INVALID;           /* its let-go event: the tone was its job */
		}
		tone_key = d >= 0 ? s_key_held : KEY_INVALID;
	}
	if (k != KEY_INVALID || ptt)
		flat_key();
	if (k != KEY_INVALID || s_key_held != KEY_INVALID)   /* a press lights the screen and still does its job */
		light_wake();
	/* Key lock (stock setting 0x1B, kept across power-off): * held 1 s locks and unlocks; while locked, only PTT
	 * works. Auto lock (setting 0x10): locks after KEY_AUTOLOCK_MS on the main screen with no key (our timing). */
	if (k == KEY_ACT_LOCK) {
		APP_KeyLock(!gStock.raw[SET_KEY_LOCK]);
		k = KEY_INVALID;
	} else if (k != KEY_INVALID && gStock.raw[SET_KEY_LOCK] && !(k == KEY_ACT_LAMP && s_key_act[K_LAMP] == KA_LAMP)
	           && k != KEY_LONG(KEY_ACT_LAMP)
	           && !(s_screen == SCREEN_HELP && k == KEY_ACT_EXIT)) {
		/* the flashlight and its help still work while locked */
		if (k != KEY_STAR)
			note("LOCKED: HOLD *", COLOR_WARN);
		k = KEY_INVALID;
	}
	if (k != KEY_INVALID || ptt || s_screen != SCREEN_MAIN || s_entry_len)
		s_idle_ms = 0;
	else if (gStock.raw[SET_AUTO_LOCK] && !gStock.raw[SET_KEY_LOCK] && (s_idle_ms += APP_TICK_MS) >= KEY_AUTOLOCK_MS) {
		gStock.raw[SET_KEY_LOCK] = 1;
		note("KEYS LOCKED", COLOR_WARN);
#if SETTINGS_ENABLE_SAVE
		save_soon();
#endif
	}
	/* menu time-out (stock setting 0x21: 5-50 s in 5 s steps, then 60 s), not while a value is being edited */
	if (k != KEY_INVALID || s_screen == SCREEN_MAIN || s_screen == SCREEN_APP || s_screen == SCREEN_HELP
	    || s_menu_edit || s_menu_hidden)
		s_menu_ms = 0;
	else if ((s_menu_ms += APP_TICK_MS) >= (gStock.raw[0x21] < 10 ? 5000u * (gStock.raw[0x21] + 1u) : 60000u)) {
		s_menu_ms = 0;
		go(SCREEN_MAIN);
	}
	if (k != KEY_INVALID) {
		if (!key_keeps_call(k))
			dw_end();                      /* keys act on the active side */
		sweep_end();                       /* and find the receiver tuned, scanning or not */
	}
	if (k != KEY_INVALID || ptt)
		s_by_signal = false;
	if (!s_bg && !s_bg_again)
		find_tick();
	mode_tick();
	bg_tick();
	if (k != KEY_INVALID || ptt)
		s_call_app = 0;
	if (!RADIO_OverlayOn())
		call_tick(ptt);
	if (timer_tick()) {
		sleep_wake();
		light_wake();
	}
#if SETTINGS_ENABLE_SAVE
	if (k != KEY_INVALID)
		save_soon();
	if (s_fm_wait && (s_fm_wait = s_fm_wait > APP_TICK_MS ? (uint16_t)(s_fm_wait - APP_TICK_MS) : 0) == 0)
		save_soon();                     /* the FM station has settled */
	save_tick(ptt || s_tx_swapped || s_peek || s_tscan || SCAN_Active() || s_entry_len);
#endif
	if (s_note_ms)
		s_note_ms = s_note_ms > APP_TICK_MS ? s_note_ms - APP_TICK_MS : 0;
	if (s_lamp_mode == 2 && (s_lamp_ms += APP_TICK_MS) >= LAMP_STROBE_MS) {
		s_lamp_ms = 0;
		IO_Lamp(!IO_LampIsOn());
	}
	if (k != KEY_INVALID && (k != KEY_EQUALS || s_screen == SCREEN_APP) && !ptt && !s_tx_swapped) {
		/* = is eq_tick's on the main screen; an app gets it as a key */
		if (gStock.raw[SET_BEEP])
			RADIO_Beep(1000, 40);
		if (k == KEY_ACT_LAMP) {                 /* tap: the light, on the main screen what BUTTON MAP says */
			if (s_screen != SCREEN_MAIN)
				lamp_step();
			else if (!s_entry_len)
				key_do(K_LAMP);
		} else if (k == KEY_LONG(KEY_ACT_LAMP))
			help_open();
		else if (s_screen == SCREEN_HELP) {
			if (k == KEY_ACT_EXIT)
				help_close();
			else if (k == KEY_ACT_UP && s_help_top) {
				s_help_top--;
				s_redraw = true;
			} else if (k == KEY_ACT_DOWN && s_help_top + UI_HELP_ROWS < s_help_rows) {
				s_help_top++;
				s_redraw = true;
			}
		} else if (k == KEY_HASH && !gTextActive)
			s_fkey = !s_fkey;                    /* F; while typing (ui/textentry.h) # is the field's letters/numbers */
		else if (s_screen == SCREEN_MAIN)
			key_main(k);
		else if (s_screen == SCREEN_APP) {
			KEY_Code_t a = KEY_BASE(k);
			AppsResult_t r;
			if (s_fkey && a == KEY_ACT_UP)       /* F in an app: UP / DOWN are the app's # and * */
				a = KEY_HASH;
			else if (s_fkey && a == KEY_ACT_DOWN)
				a = KEY_STAR;
			s_fkey = false;                      /* F is for one key, then off */
			if (s_home_ask && s_app) {
				if (a == KEY_ACT_MENU || a == KEY_ACT_EXIT) {
					uint8_t id = MODULES_Id(s_app);
					HOME_MarkAsked(id);
					if (a == KEY_ACT_MENU) {
						HOME_Set(id);
						s_home_skip = false;
					}
					s_home_ask = false;
					s_redraw = true;
				}
				r = APPS_STAY;
			} else if (s_app && app_frozen()) {     /* a call: EXIT closes the app, MENU to the main screen; the rest waits */
				if (a == KEY_ACT_MENU)
					s_app_from = SCREEN_MAIN;
				r = a == KEY_ACT_EXIT || a == KEY_ACT_MENU ? APPS_EXIT : APPS_STAY;
			} else
				r = s_app ? s_app->key(a) : APPS_EXIT;
			app_result(r);
		} else if (s_screen == SCREEN_ABOUT) {
			s_fkey = false;
			if (k == KEY_STAR) {             /* rescue mode, every build: the serial (USB) lines let go, then the restart */
				UI_PrintPadded("RESCUE...", DEBUGGING ? 58 : 76, DEBUGGING ? 105 : 94, COLOR_WARN, COLOR_BG, DEBUGGING ? 11 : 9);
				reboot_to_rescue();
			}
			if (MODULES_Find(MOD_SYSINFO) && k == KEY_1) {   /* SYSTEM INFO lives here since 1.0.0 (Sean); EXIT comes back */
				app_open(MODULES_Find(MOD_SYSINFO));
			} else if (DEBUGGING && k == KEY_ACT_MENU) {   /* the debug switch, kept with the settings */
				gDebug = !gDebug;
				s_redraw = true;
#if SETTINGS_ENABLE_SAVE
				save_soon();
#endif
			} else
				go(SCREEN_MENU);
		}
		else {
			s_fkey = false;
			key_menu(k == KEY_LONG(KEY_ACT_EXIT) ? k : KEY_BASE(k));
		}
	}

	eq_tick(ptt);

	{
		bool saving = false;
#if SETTINGS_ENABLE_SAVE
		saving = s_save_due;             /* a change still to be written: stay awake until it is */
#endif
		/* every screen sleeps the same way (Sean, 2026-11-27); an app keeps running with its screen off */
		sleep_tick(RF_SessionActive() || UPD_KeepsLight() || ptt || s_key_held != KEY_INVALID || RADIO_State() != RADIO_RX || SCAN_Active() || s_tscan
		           || s_entry_len || s_eot || s_tail_ms || saving);
	}
	if (s_news_ms) {
		s_news_ms = s_news_ms > APP_TICK_MS ? (uint16_t)(s_news_ms - APP_TICK_MS) : 0;
		IO_LedRx(s_news_ms % 200u >= 100u || RADIO_State() == RADIO_RX_OPEN);
	}
	home_tick(ptt);
	status_fill();
	if (s_redraw)
		UI_StatusHide();                   /* the screen draws its bar again, or has none */
	if (s_screen == SCREEN_APP && s_app && RADIO_Probing() && incoming()) {   /* a call: the receiver goes to it */
		TEXT_End();
		s_app->leave();
#if INPUT_ENABLE
		INPUT_Reset(s_app);              /* the call takes the app away: its claims end with it (app/input.c) */
#endif
		SERIAL_Reset(s_app);             /* and the cable is not its session (app/serial.c) */
	IO_Reset(s_app);                       /* the pins, the wire and the clock are the radio's again (app/io.c) */
	LIGHT_Reset(s_light_on);          /* the lights, and the backlight as it was (app/light.c) */
		RF_Reset(s_app);
		APPDATA_Reset(s_app);
		s_paused = true;
		s_pause_ms = 0;
		if (s_asleep)
			sleep_tick(true);            /* wake the screen for it */
		light_wake();
	}
	if (s_screen == SCREEN_APP) {          /* asleep too: the FM radio plays on */
		if (s_app && app_frozen() && !(s_redraw && !s_paused)) {
			if (s_redraw && !s_asleep) {     /* back from the help page or sleep with the app left: a bar and nothing else */
				ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
				UI_TitleBar(s_app->name, "");
				s_redraw = false;
			}
		} else {
			bool full = s_redraw && !s_asleep;
			s_redraw = false;            /* an app that closes here leaves the next screen to be drawn whole */
			if (s_home_ask && s_app) {
				if (full) {
					ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
					UI_TitleBar(s_app->name, "");
					UI_PrintString("SET AS HOME?", 28, 48, COLOR_TEXT, COLOR_BG, 1);
					UI_PrintString("MENU YES   EXIT NO", 10, 80, COLOR_DIM, COLOR_BG, 1);
				}
			} else
				app_result(s_app ? s_app->tick(full) : APPS_EXIT);
		}
		if (!s_asleep && s_screen == SCREEN_APP)
			UI_StatusRefresh();
		return;
	} else if (s_asleep)
		;                                  /* the panel is off: nothing drawn */
	else if (s_screen == SCREEN_MAIN && (!RF_SessionActive() || RF_ServiceDue(RF_SERVICE_DISPLAY))) {
		if (main_draw_due())
			draw_main();
	} else if (s_redraw && s_screen == SCREEN_ABOUT)
		draw_about();
	else if (s_redraw && s_screen == SCREEN_HELP)
		draw_help();
	else if (s_redraw && s_screen != SCREEN_HELP)
		draw_menu();
	if (!s_asleep && s_screen != SCREEN_MAIN)
		UI_StatusRefresh();
	s_redraw = false;
}

#if MON_ENABLE
/* ------------------------------------------------------------------------------------------- settings over the link
 * app/remset.h: what the web page's Tools tab lists. The rows come from the menu's own sections, so a new menu row is
 * there by itself: as a list if it is one of SET_ITEMS or known to list_info, else with a + and a - (menu_change).
 * Settings an app keeps with the radio's (they are not in the menu) are in EXTRA, shown only while the app is in the
 * radio. */
enum { X_FM = 200, X_FMVOL, X_CALL, X_SSID, X_ICON, X_EVERY, X_LAT, X_LON };
typedef struct { uint8_t id, bt, mod; const char *name; } Extra_t;   /* bt: under BLUETOOTH; mod: the app it needs, 0 = none */
static const Extra_t EXTRA[] = {
#if APP_FM_ENABLE
	{ X_FM,    0, 0, "FM RADIO STATION" },
	{ X_FMVOL, 0, 0, "FM RADIO VOLUME" },
#endif
#if APRS_SETTINGS
	{ X_CALL,  0, MOD_APRS, "APRS CALL SIGN" },
	{ X_SSID,  0, MOD_APRS, "APRS SSID" },
	{ X_ICON,  0, MOD_APRS, "APRS ICON" },
	{ X_EVERY, 0, MOD_APRS, "APRS BEACON" },
	{ X_LAT,   0, MOD_APRS, "APRS LATITUDE" },
	{ X_LON,   0, MOD_APRS, "APRS LONGITUDE" },
#endif
	{ 0, 0, 0, 0 },
};

static bool is_setting(int id)           /* a menu row that is a value to change, now */
{
	switch (id) {
	case M_SCAN: case M_TSCAN: case M_CHSAVE: case M_CHDEL: case M_SLEEPNOW: case M_TASKS: case M_BTNMAP: case M_ABOUT:
#if KEYTEST_ENABLE
	case M_KEYTEST:
#endif
	case M_PCINST: case M_BATRST: case M_ZONE:   /* not over the link */
		return false;
	case M_NAME:
		return SETTINGS_ENABLE_SAVE && s_xf_ok;
	case M_CHNAME: case M_SCANADD:       /* the channel the radio is on */
		return SETTINGS_ENABLE_SAVE && s_xf_ok && s_mr && s_ch >= 0;
	case M_REGION:
		return !TXLOCK_RegionFixed();
	default:
		return true;
	}
}

int         SETLIST_Sections(void) { return SEC_COUNT; }
const char *SETLIST_Section(int sec) { return SECTIONS[sec].name; }

int SETLIST_Row(int sec, int r)
{
	if (SECTIONS[sec].items) {
		for (int i = 0; i < sec_len(sec); i++)
			if (is_setting(sec_item(sec, i)) && r-- == 0)
				return sec_item(sec, i);
		return -1;
	}
	if (SECTIONS[sec].bt && BT_ROW && r-- == 0)
		return SI(29);
	for (const Extra_t *x = EXTRA; x->name; x++)
		if (x->bt == SECTIONS[sec].bt && (!x->mod || MODULES_Find(x->mod)) && r-- == 0)
			return x->id;
	return -1;
}

static const Extra_t *extra(int id)
{
	for (const Extra_t *x = EXTRA; x->name; x++)
		if (x->id == id)
			return x;
	return 0;
}

static bool listed(int id)               /* one of the rows there are now */
{
	const Extra_t *x = extra(id);

	if (x)
		return !x->mod || MODULES_Find(x->mod);
	if (id == SI(29))
		return BT_ROW;
	for (int sec = 0; sec < SEC_COUNT; sec++)
		for (int i = 0; SECTIONS[sec].items && i < sec_len(sec); i++)
			if (sec_item(sec, i) == id)
				return is_setting(id);
	return false;
}

/* 1/100000 as text with a point: "145.5", "-12.25" (zeros at the end left out) */
static char *put_dec(char *p, int32_t v)
{
	uint32_t a = (uint32_t)(v < 0 ? -v : v), f = a % 100000u, d = 10000u;

	if (v < 0)
		*p++ = '-';
	p = put_num(p, (unsigned)(a / 100000u));
	*p++ = '.';
	do {
		*p++ = (char)('0' + f / d);
		f %= d;
		d /= 10u;
	} while (f);
	*p = 0;
	return p;
}

static bool get_dec(const char *s, int32_t *v)
{
	bool neg = *s == '-', any = false;
	int32_t x = 0, d = 100000;

	if (neg)
		s++;
	for (; *s >= '0' && *s <= '9'; s++, any = true)
		if ((x = x * 10 + (*s - '0')) > 2000)
			return false;
	x *= 100000;
	if (*s == '.')
		for (s++; *s >= '0' && *s <= '9'; s++, any = true)
			x += (*s - '0') * (d /= 10);
	while (*s == ' ')
		s++;
	*v = neg ? -x : x;
	return any && !*s;
}

static bool get_int(const char *s, int *v)
{
	int x = 0;

	if (*s < '0' || *s > '9')
		return false;
	for (; *s >= '0' && *s <= '9'; s++)
		if ((x = x * 10 + (*s - '0')) > 99999)
			return false;
	*v = x;
	return !*s;
}

#if APRS_SETTINGS
static AprsConf_t aprs_conf(void)
{
	AprsConf_t c;

	aprsconf_unpack(s_aprs, &c);
	return c;
}
static const char *const L_EVERY[] = { "OFF", "10 MIN", "20 MIN", "30 MIN" };
#endif

/* how many choices a list row has and which is set; 0 = not a list */
static int list_info(int id, int *at)
{
	if (id >= M_SET0 && id < M_SETEND) {
		*at = set_index(&SET_ITEMS[id - M_SET0]);
		return set_count(&SET_ITEMS[id - M_SET0]);
	}
	switch (id) {
	case M_AB:       *at = s_active; return 2;
	case M_HOME:     *at = HOME_Index(); return HOME_Choices();
	case M_DW:       *at = (int)watch_mode(); return 3;
	case M_MEM:      *at = s_mr; return 2;
	case M_SCANMODE: *at = scanmode_index(); return 3;
	case M_TSCANSAVE: *at = tsave_index(); return 3;
	case M_SQL:      *at = gVfo.squelch; return 10;
	case M_VOL:      *at = gVfo.volume; return 16;
	case M_STEP:     *at = gVfo.step; return RADIO_StepCount;
	case M_BW:       *at = bw_index(); return bw_count();
	case M_MOD:      *at = mode_index(s_mode[s_active]) >= 0 ? 4 + mode_index(s_mode[s_active]) : (int)gVfo.mod; return 4 + mode_count();
	case M_RXTONE:   *at = TONE_Index(gVfo.rx_tone); return TONE_INDEXES;
	case M_TXTONE:   *at = TONE_Index(gVfo.tx_tone); return TONE_INDEXES;
	case M_SHIFT:    *at = gVfo.rx_only ? -1 : vfo_shift() > 0 ? 1 : vfo_shift() < 0 ? 2 : 0; return 3;
	case M_POWER:    *at = power_index(); return 3;
	case M_SCANADD: {
		Channel_t c;
		*at = s_ch >= 0 && CHANNEL_Load((uint16_t)s_ch, &c) && c.scan;
		return 2;
	}
	case X_FMVOL:    *at = s_fm_vol <= 15u ? s_fm_vol : -1; return 16;
#if APRS_SETTINGS
	case X_SSID:     *at = aprs_conf().ssid; return 16;
	case X_ICON:     *at = aprs_conf().icon; return (int)APRS_ICONS;
	case X_EVERY:    *at = aprs_conf().every; return 4;
#endif
	default:         return 0;
	}
}

const char *SETLIST_Option(int id, int k, char b[24])
{
	if (id >= M_SET0 && id < M_SETEND)
		return set_label(&SET_ITEMS[id - M_SET0], (uint8_t)k, b);
	switch (id) {
	case M_HOME:     return HOME_NameAt(k);
	case M_AB:       return L_AB[k];
	case M_DW:       return L_WATCH[k];
	case M_SCANADD:  return L_ONOFF[k];
	case M_MEM:      return L_MEM[k];
	case M_SCANMODE: return L_SCANMODE[k];
	case M_TSCANSAVE: return L_TSAVE[k];
	case M_STEP:     return fmt_step(b, (uint16_t)(RADIO_Steps[k] / (gVfo.mod == MOD_USB ? 25u : 1u)));
	case M_BW:       return L_BW[k];
	case M_MOD:
		return k < 4 ? L_MOD[k] : mode_at(k - 4, b) ? b : "";
	case M_RXTONE: case M_TXTONE: return TONE_Format(b, TONE_Step(0, k));
	case M_SHIFT:    return L_SHIFT[k];
	case M_POWER:    return L_POWER[k];
#if APRS_SETTINGS
	case X_ICON:     return APRSCONF_ICONS[k].name;
	case X_EVERY:    return L_EVERY[k];
#endif
	default:         *put_num(b, (unsigned)k) = 0; return b;   /* a plain number: squelch, volume, SSID */
	}
}

bool SETLIST_Get(int id, SetRow_t *o)
{
	const Extra_t *x = extra(id);
	int n, at = 0;

	if (!listed(id))
		return false;
	dw_end();                            /* gVfo is the active side's */
	o->name = x ? x->name : menu_name(id);
	o->value = "";
	o->buf[0] = 0;
	o->a = o->b = 0;
	n = list_info(id, &at);
	if (n) {
		o->kind = SETK_LIST;
		o->a = n;
		o->b = at;
		o->value = at >= 0 ? SETLIST_Option(id, at, o->buf) : id < M_APP0 ? menu_value(id, o->buf) : "NOT SET";
		return true;
	}
	o->kind = SETK_DEC;
	switch (id) {
	case M_FREQ:
		o->a = (int)(FREQ_MIN / 100000u);
		o->b = (int)(FREQ_MAX / 100000u);
		copy_text(put_dec(o->buf, (int32_t)gVfo.freq), " MHZ", 5);
		break;
	case M_OFFSET:
		o->b = 99;
		copy_text(put_dec(o->buf, (int32_t)vfo_offset()), " MHZ", 5);
		break;
	case M_SCANLO: case M_SCANHI: {
		uint32_t lo, hi;
		bool on = scan_range(&lo, &hi);
		o->kind = SETK_NUM;
		o->a = (int)(FREQ_MIN / 100000u);
		o->b = (int)(FREQ_GAP_LO / 100000u);
		if (on)
			copy_text(put_num(o->buf, (unsigned)((id == M_SCANLO ? lo : hi) / 100000u)), " MHZ", 5);
		else
			copy_text(o->buf, "ALL", 4);
		break;
	}
	case M_NAME: case M_CHNAME:
		o->kind = SETK_TEXT;
		o->a = id == M_NAME ? 12 : CHANNEL_NAME_MAX;
		o->value = id == M_NAME ? gRadioName : s_ch_name;
		return true;
	case X_FM:
		o->a = 64;
		o->b = 108;
		if (s_fm_10k)
			copy_text(put_dec(o->buf, (int32_t)s_fm_10k * 1000), " MHZ", 5);
		break;
#if APRS_SETTINGS
	case X_CALL:
		o->kind = SETK_TEXT;
		o->a = 6;
		copy_text(o->buf, aprs_conf().call, 7);
		break;
	case X_LAT: case X_LON:              /* 1/100 minute to 1/100000 degree */
		o->b = id == X_LAT ? 90 : 180;
		o->a = -o->b;
		n = id == X_LAT ? aprs_conf().lat : aprs_conf().lon;
		put_dec(o->buf, (n * 50 + (n < 0 ? -1 : 1)) / 3);
		break;
#endif
	default:                             /* a row this code has not heard of */
		o->kind = SETK_STEP;
		o->value = menu_value(id, o->buf);
		return true;
	}
	o->value = o->buf;
	return true;
}

static const char *put_list(int id, int k)
{
	int at = 0, n = list_info(id, &at);

	if (k >= n)
		return "not one of its values";
	if (id >= M_SET0 && id < M_SETEND) {
		set_to(&SET_ITEMS[id - M_SET0], k);
		set_changed(&SET_ITEMS[id - M_SET0]);
		return 0;
	}
	switch (id) {
	case M_HOME:   HOME_Set(HOME_IdAt(k)); s_home_skip = false; return 0;
	case M_RXTONE: gVfo.rx_tone = TONE_Step(0, k); RADIO_Apply(); return 0;
	case M_TXTONE: gVfo.tx_tone = TONE_Step(0, k); RADIO_Apply(); return 0;
	case M_STEP:   gVfo.step = (uint8_t)k; RADIO_Apply(); channel_keep(); return 0;
	case M_SQL:    gVfo.squelch = (uint8_t)k; RADIO_Apply(); channel_keep(); return 0;
	case M_VOL:    gVfo.volume = (uint8_t)k; RADIO_Apply(); return 0;
	case M_SCANADD:
#if SETTINGS_ENABLE_SAVE
		{
			Channel_t c;
			if (!CHANNEL_Load((uint16_t)s_ch, &c))
				return "no channel there";
			c.scan = k != 0;
			return CHANNEL_Save((uint16_t)s_ch, &c) ? "the flash did not take it" : 0;
		}
#else
		return "built without saving";
#endif
	case X_FMVOL:  APP_SetFm(APP_FmKhz(), (uint8_t)k); return 0;
#if APRS_SETTINGS
	case X_SSID: case X_ICON: case X_EVERY: {
		AprsConf_t c = aprs_conf();
		uint8_t p[APRS_PACK_LEN];
		*(id == X_SSID ? &c.ssid : id == X_ICON ? &c.icon : &c.every) = (uint8_t)k;
		aprsconf_pack(&c, p);
		APP_SetAprsConf(p);
		return 0;
	}
#endif
	default:                             /* as the menu does it, one step at a time */
		for (int i = 0; i < n && at != k; i++) {
			menu_change(id, 1);
			list_info(id, &at);
		}
		return at == k ? 0 : "not possible now";
	}
}

static const char *put_other(int id, const char *v)
{
	int32_t d = 0;
	int n = 0;

	switch (id) {
	case M_FREQ:
		if (!get_dec(v, &d) || d < 0 || !FREQ_OK((uint32_t)d))
			return "outside the receiver";
		vfo_retune((uint32_t)d);
		RADIO_Apply();
		return 0;
	case M_OFFSET:
		if (!get_dec(v, &d) || d < 0 || d >= 10000000)
			return "0 to 99 MHz";
		n = vfo_shift();
		s_offset = (uint32_t)d;
		if (n)
			shift_set(n);
		RADIO_Apply();
		return 0;
	case M_SCANLO: case M_SCANHI: {
		uint32_t lo, hi;
		if (!get_int(v, &n))
			return "whole MHz, 0 is all";
		scan_range_set(id == M_SCANLO, (uint32_t)n);
		if (!n)
			return 0;
		return scan_range(&lo, &hi) && (id == M_SCANLO ? lo : hi) == (uint32_t)n * 100000u ? 0 : "out of range";
	}
	case M_NAME: case M_CHNAME:
#if SETTINGS_ENABLE_SAVE
		return put_name(id, v);
#else
		return "built without saving";
#endif
	case X_FM:
		if (!get_dec(v, &d) || d < 6400000 || d > 10800000)
			return "64 to 108 MHz";
		APP_SetFm((uint32_t)d / 100u, s_fm_vol);
		return 0;
#if APRS_SETTINGS
	case X_CALL: case X_LAT: case X_LON: {
		AprsConf_t c = aprs_conf();
		uint8_t p[APRS_PACK_LEN];
		if (id == X_CALL) {
			for (n = 0; v[n]; n++) {
				char ch = v[n] >= 'a' && v[n] <= 'z' ? (char)(v[n] - 32) : v[n];
				if (n >= 6 || !((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')))
					return "6 letters and digits at most";
				c.call[n] = ch;
			}
			c.call[n] = 0;
		} else {
			int32_t lim = id == X_LAT ? 9000000 : 18000000;
			if (!c.call[0])
				return "set the call sign first";   /* without one nothing is kept (aprsconf_unpack) */
			if (!get_dec(v, &d) || d < -lim || d > lim)
				return "degrees, as 12.345 or -12.345";
			d = d * 3;
			d = (d + (d < 0 ? -25 : 25)) / 50;
			*(id == X_LAT ? &c.lat : &c.lon) = d;
		}
		aprsconf_pack(&c, p);
		APP_SetAprsConf(p);
		return 0;
	}
#endif
	default:
		if ((v[0] != '+' && v[0] != '-') || v[1])
			return "+ or -";
		menu_change(id, v[0] == '+' ? 1 : -1);
		return 0;
	}
}

static const char *set_put(int id, const char *v, bool by_app)
{
	const char *why;
	int at, k;

	if (!listed(id))
		return "not in this radio";
	if (RADIO_State() == RADIO_TX || s_ptt_down || s_tx_swapped)
		return "the radio is transmitting";
	if (SCAN_Active() || s_tscan)
		return "the radio is scanning";
	if (s_entry_len || (s_screen == SCREEN_MENU && s_menu_edit))
		return "typing on the radio";
	if (!by_app && s_screen == SCREEN_APP && !home_open() && (id < M_SET0 || id >= M_APP0 || id == M_REGION || id == M_TXLOCK))
		return "an app is open";   /* it has the VFO, or keeps its own copy */
	sleep_wake();
	dw_end();
	sweep_end();
	if (list_info(id, &at))
		why = get_int(v, &k) ? put_list(id, k) : "a number";
	else
		why = put_other(id, v);
	if (!why) {
		s_redraw = true;
#if SETTINGS_ENABLE_SAVE
		save_soon();
#endif
	}
	return why;
}
#endif

const char *SETLIST_Put(int id, const char *v) { return set_put(id, v, false); }

const char *APP_MenuPut(int id, const char *v)
{
	if (id == M_REGION || id == M_TXLOCK || id == M_HOME)
		return "not for an app";         /* where it may transmit, and what it opens as, are the owner's */
	return set_put(id, v, true);
}

/* ui/theme.c: the colors changed, so the screen in sight is drawn again. */
void APP_ThemeChanged(void) { s_redraw = true; }

#if MON_ENABLE
void APP_MonRedraw(void) { s_redraw = true; }

/* !state on the cable (app/monitor.h) */
void APP_MonState(char *out, unsigned max)
{
	static const char *const SCR[] = { "MAIN", "MENU", "ABOUT", "APP", "HELP" };
	char b[160], *o = b;
	const char *q;
	uint16_t r = RADIO_Rssi();

	for (q = "screen "; *q; ) *o++ = *q++;
	for (q = SCR[s_screen]; *q; ) *o++ = *q++;
	if (s_screen == SCREEN_APP && s_app) {
		for (q = " app "; *q; ) *o++ = *q++;
		for (q = s_app->name; *q; q++)
			*o++ = *q == ' ' ? '_' : *q;
	}
	if (s_mode_run && mode_name(s_mode_run)) {   /* an app running as the main screen's mode */
		for (q = " mode "; *q; ) *o++ = *q++;
		for (q = mode_name(s_mode_run); *q; q++)
			*o++ = *q == ' ' ? '_' : *q;
	}
	for (q = " freq "; *q; ) *o++ = *q++;
	o = APPS_FormatMhz(o, gVfo.freq);
	for (q = RADIO_State() == RADIO_TX ? " TX" : " RX"; *q; ) *o++ = *q++;
	for (q = " rssi "; *q; ) *o++ = *q++;
	o = APPS_PutInt(o, r ? (int)(r / 2u) - 160 : -160);
	for (q = RADIO_Carrier() ? " carrier" : " quiet"; *q; ) *o++ = *q++;
	for (q = s_mr ? " MR " : " VFO "; *q; ) *o++ = *q++;
	o = APPS_PutInt(o, s_ch);
	for (q = " up_ms "; *q; ) *o++ = *q++;
	o = APPS_PutInt(o, (int)gAppsUptimeMs);
	for (q = " tick "; *q; ) *o++ = *q++;
	o = APPS_PutInt(o, gAppTickMs);
	*o = 0;
	{
		unsigned i = 0;
		for (; i + 1u < max && b[i]; i++)
			out[i] = b[i];
		out[i] = 0;
	}
}
#endif
