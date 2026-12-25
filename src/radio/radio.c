/* Open-UV5R-Mini: the radio core. See radio/radio.h. */
#include "radio/ax25.h"
#include "radio/radio.h"
#if APP_FM_ENABLE
#include "platform/jl_sdk/fmrx.h"
#endif
#include "store/calib.h"
#include "radio/tones.h"
#include "radio/txlock.h"
#include "board.h"
#include "driver/bk4819.h"
#include "driver/gpio.h"
#include "driver/io.h"
#include "driver/system.h"
#include "module/feature.h"
#include "module/map.h"
#include "variant.h"

Vfo_t gVfo;

const uint16_t RADIO_Steps[] = { 250, 500, 625, 1000, 1250, 2000, 2500, 5000, 10000 };
const uint8_t  RADIO_StepCount = sizeof RADIO_Steps / sizeof RADIO_Steps[0];
uint16_t RADIO_StepAt(uint8_t i) { return RADIO_Steps[i < RADIO_StepCount ? i : 0]; }
uint16_t RADIO_Step(void) { return gVfo.mod == MOD_USB ? (uint16_t)(RADIO_Steps[gVfo.step] / 25u) : RADIO_Steps[gVfo.step]; }
uint8_t  RADIO_StepN(void) { return RADIO_StepCount; }

static RadioState_t s_state;
static uint16_t s_rssi;
/* CW keying (RADIO_CwPrepare, below): the registers receive needs back, the calibrated bias and gain, and whether the
 * tagged session is up or a mark is on. In .ram2: the image has no free bss. */
typedef struct {
	uint16_t r40, r50, r58;
	uint8_t bias, gain;
	bool active : 1;
	bool keyed : 1;
	bool pll_fault : 1;
	bool pitch : 1;            /* RADIO_TxPitch has the tone generators (here for the free bit) */
} CwTx_t;
_Static_assert(sizeof(CwTx_t) == 10, "CW keeps its existing RAM budget");
static CwTx_t s_cw_tx __attribute__((section(".ram2.cwtx")));
static uint8_t s_open_count, s_close_count;
static uint16_t s_beep_ms;
static uint8_t s_tone_count, s_tone_miss;     /* debounce of the receive tone */
static bool s_tone_heard;
static void squelch_levels(void);
/* the end of a transmission (squelch tail): the audio cut ahead of the squelch closing, see tail_cut() */
static bool     s_cut;
static uint16_t s_sig_avg;                    /* the RSSI of what is being heard, 8ths */
static uint8_t  s_gone;                       /* 10 ms steps it has looked gone (under the open level, the chip open: a dip) */

/* ------------------------------------------------------------------------------------------- bands
 * The stock app sorts a frequency into five bands (sub_01E3F682 / sub_01E3F6AA) and switches the front end by band
 * (sub_01E41382): below 300 MHz PC7 high and BK4819 GPIO5 off, 300 MHz and up PC7 low and GPIO5 on; transmit
 * through GPIO3 (VHF) or GPIO4 (UHF); 108-136 MHz and 200-300 MHz have no transmit path. */
typedef enum { BAND_VHF = 0, BAND_UHF = 1, BAND_220 = 2, BAND_350 = 3, BAND_AIR = 4 } Band_t;

static Band_t band_of(uint32_t f)
{
	if (f >= 10800000u && f < 13600000u)
		return BAND_AIR;
	if (f < 20000000u)
		return BAND_VHF;
	if (f < 30000000u)
		return BAND_220;
	if (f < 40000000u)
		return BAND_350;
	return BAND_UHF;
}

static uint8_t  s_settle;      /* 10 ms steps the squelch isn't believed for: the receiver just woke up */

/* no receive path: stock's idle mode of the same switch (sub_01E41382): PC7 high and GPIO5 set, so neither of the
 * two front ends is on (VHF needs GPIO5 clear, UHF PC7 low); the UV-K5 turns its receive amplifier off too */
static void front_end_off(void)
{
	BK4819_SetGpio(BK4819_GPIO_TX_VHF, false);
	BK4819_SetGpio(BK4819_GPIO_TX_UHF, false);
	GPIO_Write(PIN_RX_FRONT, true);
	BK4819_SetGpio(BK4819_GPIO_RX_UHF, true);
}

static void front_end(Band_t band, bool tx)
{
	bool uhf_rx = band == BAND_UHF || band == BAND_350;

	if (tx) {
		BK4819_SetGpio(BK4819_GPIO_TX_VHF, band == BAND_VHF);
		BK4819_SetGpio(BK4819_GPIO_TX_UHF, band == BAND_UHF || band == BAND_350);
	} else {
		BK4819_SetGpio(BK4819_GPIO_TX_VHF, false);
		BK4819_SetGpio(BK4819_GPIO_TX_UHF, false);
		GPIO_Write(PIN_RX_FRONT, !uhf_rx);
		BK4819_SetGpio(BK4819_GPIO_RX_UHF, uhf_rx);
	}
}

bool RADIO_IsAm(void)
{
	return gVfo.mod == MOD_AM || (gVfo.mod == MOD_AUTO && band_of(gVfo.freq) == BAND_AIR);
}

/* ------------------------------------------------------------------------------------------- sub-audio */
static void css_set(uint16_t tone)
{
	switch (TONE_Kind(tone)) {
	case TONE_CTCSS:
		BK4819_SetCtcss(tone, CALIB_CtcssLevel());
		break;
	case TONE_DCS_N:
	case TONE_DCS_I:
		BK4819_SetDcs(TONE_Golay(TONE_DcsCode(tone)), TONE_Kind(tone) == TONE_DCS_I, CALIB_DcsLevel());
		break;
	default:
		BK4819_CssOff();
		break;
	}
}

static BK4819_Tone_t css_kind(uint16_t tone)
{
	switch (TONE_Kind(tone)) {
	case TONE_CTCSS: return BK4819_TONE_CTCSS;
	case TONE_DCS_N: return BK4819_TONE_DCS_N;
	case TONE_DCS_I: return BK4819_TONE_DCS_I;
	default:         return BK4819_TONE_OFF;
	}
}

bool RADIO_ToneHeard(void) { return s_tone_heard; }

/* ------------------------------------------------------------------------------------------- receive */
static uint16_t s_mute_ms;     /* receive audio held off after transmit (repeater tail) */
static bool     s_monitor;     /* squelch held open (RADIO_Monitor) */
static bool     s_overlay __attribute__((section(".ram2.overlay")));  /* APP_RF: USB, 700 Hz beat, monitor held */
static bool     s_overlay_monitor __attribute__((section(".ram2.overlay")));  /* monitor before the overlay */
static bool     s_parked;      /* RADIO_Park: the BK4819 asleep while the MCU's FM receiver has the VFO */
static bool     s_rx_asleep;   /* the BK4819 is asleep (RADIO_RxSleep) until RADIO_Apply or transmit */
static uint16_t s_cw_wait_ms;            /* just retuned or woken: the level is still settling */
static uint16_t s_cw_sig_ms;             /* left of the time the chip's squelch counts as open */
static void beep_end(void);
static void roger_tick(void);
static bool     s_probe;       /* the spectrum has the receiver (RADIO_ProbeBegin) */
static bool     s_off;         /* safe mode (RADIO_Off) */

static void rx_squelch_reset(void)
{
	gVfo.rx_tone = TONE_Normalise(gVfo.rx_tone);
	css_set(gVfo.rx_tone);
	s_tone_count = s_tone_miss = 0;
	s_tone_heard = gVfo.rx_tone == 0;
	s_open_count = s_close_count = 0;
	s_cut = false;
}

static void audio(bool open)
{
	if (s_mute_ms || s_parked || s_off)
		open = false;
	BK4819_SetAF(open && !s_cut ?
		(s_overlay || gVfo.mod == MOD_USB ? BK4819_AF_BB2 : RADIO_IsAm() ? BK4819_AF_AM : BK4819_AF_FM) :
		BK4819_AF_MUTE);
	IO_Amp(AUDIO_RX, open);
	IO_LedRx(open);
}

/* ------------------------------------------------------------------------------------------- AM and USB
 * Receive only. Register facts as egzumer's UV-K5 firmware has them for the same chip (Apache-2.0; AM FIX after
 * OneOfEleven's); the code is ours. Stock has AM without any of it, and no USB.
 *
 * USB: the IF at 0 (REG_3D), no AFC (REG_73 bit 4), the narrowest filter. There is no sideband filter: both sidebands are heard.
 * AM FIX: the AM demodulator distorts above about -89 dBm, and the chip's own gain control doesn't look after that. So
 * it is stopped (REG_7E bit 15, its place 3), and that place's gain (REG_13) is set here, every 10 ms. */
bool gRadioAmFix;
uint8_t gRadioMicTrim = 15;
enum { D_FM, D_AM, D_FIX, D_USB };
/* REG_13: bits 8-9 LNA short (0, -19, -24, -28 dB), 5-7 LNA, 3-4 mixer, 0-2 PGA; and the gain against 0x03BE, the usual one */
static const struct { uint16_t reg; int16_t db; } GAIN[] = {
	{ 0x03FF, 7 }, { 0x03BF, 3 }, { 0x03BE, 0 }, { 0x037E, -5 }, { 0x02FF, -12 }, { 0x02BF, -16 }, { 0x00FF, -21 }, { 0x00BF, -25 },
	{ 0x007F, -30 }, { 0x005F, -35 }, { 0x003F, -40 }, { 0x001F, -45 }, { 0x001D, -51 }, { 0x000D, -57 }, { 0x000B, -66 }, { 0x0009, -78 },
};
#define GAIN_N   ((int)(sizeof GAIN / sizeof GAIN[0]))
#define AM_LEVEL ((-89 + 160) * 2)
static uint8_t s_gain, s_gain_hold, s_demod;

static uint8_t demod_of(void)
{
	return s_overlay || gVfo.mod == MOD_USB ? D_USB : !RADIO_IsAm() ? D_FM : gRadioAmFix ? D_FIX : D_AM;
}

static void demod(uint8_t m)
{
	static uint16_t r3d;

	if (m == s_demod)
		return;
	if (m == D_USB)
		r3d = BK4819_ReadRegister(0x3D);
	if (m == D_USB || s_demod == D_USB)
		BK4819_WriteRegister(0x3D, m == D_USB ? 0 : r3d);
	BK4819_WriteRegister(0x73, (uint16_t)((BK4819_ReadRegister(0x73) & ~0x10u) | (m ? 0x10u : 0)));
	if (m == D_FIX || s_demod == D_FIX) {
		BK4819_WriteRegister(0x7E, (uint16_t)((BK4819_ReadRegister(0x7E) & 0x0FFFu) | (m == D_FIX ? 0xB000u : 0x3000u)));
		BK4819_WriteRegister(0x13, m == D_FIX ? 0x03BE : gVariantRf.agc13);   /* the table's usual gain; the init's */
		s_gain = 2;
		s_gain_hold = 0;
	}
	s_demod = m;
}

static void am_fix(void)                 /* s_rssi just read; goes on as if the gain were the usual one */
{
	static uint16_t was;
	int d = (int)(s_rssi + was) / 2 - AM_LEVEL, g = s_gain, db = GAIN[g].db;   /* half dBs too much */

	was = s_rssi;
	if (d > 0) {                         /* 10 dB and more: nearly there at once; less: one down */
		while (++g < GAIN_N - 1 && d >= 20 && GAIN[g].db > db - d / 2 + 8)
			;
		if (g >= GAIN_N)
			g = GAIN_N - 1;
		s_gain_hold = 30;
	} else if (!g || d / 2 + GAIN[g - 1].db - db > -3)
		s_gain_hold = 30;                /* one up would be too much again */
	else if (s_gain_hold)
		s_gain_hold--;
	else
		g--;
	if (g != s_gain) {
		BK4819_WriteRegister(0x13, GAIN[g].reg);
		was = (uint16_t)(was + 2 * (GAIN[g].db - db) > 0 ? was + 2 * (GAIN[g].db - db) : 0);
		s_gain = (uint8_t)g;
	}
	s_rssi = (uint16_t)((int)s_rssi > 2 * db ? (int)s_rssi - 2 * db : 0);
}

#define RADIO_OVERLAY_OFFSET 70u   /* 700 Hz in 10 Hz units: the beat the receive overlay tunes beside gVfo */

static uint32_t rx_freq(void)
{
	if (!s_overlay)
		return gVfo.freq;
	/* Zero IF hears either side of the dial. Stay inside the receive ranges. */
	uint32_t above = gVfo.freq + RADIO_OVERLAY_OFFSET;
	return FREQ_OK(above) ? above : gVfo.freq - RADIO_OVERLAY_OFFSET;
}

void RADIO_Apply(void)
{
	if (gVfo.freq < FREQ_MIN)
		gVfo.freq = FREQ_MIN;
	if (gVfo.freq > FREQ_MAX)
		gVfo.freq = FREQ_MAX;
	if (!FREQ_OK(gVfo.freq))
		gVfo.freq = gVfo.freq - FREQ_GAP_LO < FREQ_GAP_HI - gVfo.freq ? FREQ_GAP_LO : FREQ_GAP_HI;
	if (s_cw_tx.active || s_state == RADIO_TX || s_parked || s_off)
		return;                    /* CW owns its own transitions; parked: gVfo is kept until RADIO_Park(false) */
	if (s_rx_asleep)
		s_settle = 4;
	s_rx_asleep = false;               /* BK4819_RxOn below wakes the chip (REG_37) */
	s_cw_wait_ms = 100;
	s_cw_sig_ms = 0;
	if (s_beep_ms) {                   /* retuning puts receive back on, which would leave the beep half set up */
		s_beep_ms = 0;
		BK4819_Beep(0);
		IO_Amp(AUDIO_BEEP, false);
	}
	BK4819_SetFrequency(rx_freq());
	BK4819_SetFilterBandwidth(s_overlay || gVfo.narrow || RADIO_IsAm());
	demod(demod_of());
	if (s_demod == D_USB)
		BK4819_WriteRegister(0x43, 0x3658);   /* 3 kHz, 6.25 kHz mode, audio to 2.5 kHz */
	BK4819_SetVolume(gVfo.volume);
	front_end(band_of(gVfo.freq), false);
	BK4819_SetPa(0, 0);
	gVfo.tx_tone = TONE_Normalise(gVfo.tx_tone);
	rx_squelch_reset();
	BK4819_RxOn();
	BK4819_DtmfRxOn();
	squelch_levels();
	s_state = RADIO_RX;
	audio(gVfo.squelch == 0 || s_monitor);
	if (gVfo.squelch == 0 || s_monitor)
		s_state = RADIO_RX_OPEN;
}

/* Monitor (K5 feature 1.13): the squelch held open, as squelch 0, until turned off; then the squelch decides again. */
void RADIO_Monitor(bool on)
{
	if (s_monitor == on)
		return;
	s_monitor = on;
	if (s_state == RADIO_TX || s_parked)
		return;
	s_cut = false;
	if (on) {
		s_state = RADIO_RX_OPEN;
		if (!s_beep_ms)
			audio(true);
	} else if (gVfo.squelch) {
		s_state = RADIO_RX;
		s_open_count = 0;
		if (!s_beep_ms)
			audio(false);
	}
}

bool RADIO_MonitorOn(void) { return s_monitor; }

/* APP_RF receive overlay: USB with a 700 Hz beat, squelch open, gVfo unchanged. The monitor and the tuned
 * frequency are restored on the way out; scan, dual watch, calls and beeps are suppressed by app.c while it is up. */
void RADIO_Overlay(bool on)
{
	if (on == s_overlay)
		return;
	if (on && (s_state == RADIO_TX || s_parked))
		return;                    /* the overlay is receive-only; off is always allowed, even while keyed */
	if (on) {
		s_overlay_monitor = s_monitor;
		s_overlay = true;
		s_monitor = true;
	} else {
		s_overlay = false;
		s_monitor = s_overlay_monitor;
	}
	RADIO_Apply();
}

bool RADIO_OverlayOn(void) { return s_overlay; }

/* Parked (broadcast FM in the VFO, app.c): the BK4819 asleep with its audio off, as RADIO_RxSleep, and kept so:
 * RADIO_Apply only clamps gVfo, the squelch and monitor don't open, no beeps, no transmit (RADIO_TxRefusal).
 * RADIO_Park(false) wakes it on gVfo again. */
void RADIO_Park(bool on)
{
	if (on == s_parked || (on && s_state == RADIO_TX))
		return;
	if (on) {
		RADIO_ProbeListen(0);            /* only acts while the spectrum is parked listening */
		RADIO_RxSleep();
		front_end(band_of(gVfo.freq), false);   /* as before: broadcast FM may come through it */
		s_parked = true;
	} else {
		s_parked = false;
		RADIO_Apply();
	}
}

bool RADIO_Parked(void) { return s_parked; }

void RADIO_Off(void)
{
	RADIO_RxSleep();
	s_off = true;
}

bool RADIO_IsOff(void) { return s_off; }

/* The receiver asleep, for the radio's sleep mode: audio off, then the BK4819 off as stock's power saving and
 * F4HWN's sleep do (REG_30 = 0, REG_37 = 0x1D00: BK4819_Sleep). Nothing is heard until RADIO_Apply wakes it. */
void RADIO_RxSleep(void)
{
	if (s_state == RADIO_TX || s_rx_asleep)
		return;
	if (s_beep_ms)
		beep_end();
	audio(false);
	s_state = RADIO_RX;
	s_open_count = s_close_count = 0;
	BK4819_Sleep();
	front_end_off();
	s_rx_asleep = true;
}

bool RADIO_RxAsleep(void) { return s_rx_asleep; }

/* Probe, for the spectrum app: the audio muted and the squelch left alone while the receiver is moved from
 * frequency to frequency and its RSSI read. As F4HWN's spectrum (its app/spectrum.c SetF and GetRssi): set the
 * frequency, REG_30 off and on again so the VCO re-calibrates, wait (its default 3.2 ms), wait while REG_63's low
 * byte (a glitch level) is 200 or more, then read REG_67 twice and keep the second (the AGC may still be moving).
 * On a radio (2026-11-24) our first version (1.5 ms, one read) read about 0 everywhere. RADIO_ProbeEnd tunes back
 * to gVfo. */
static Band_t   s_probe_band = (Band_t)0xFF;   /* the front end ProbeRssi last set */
static uint32_t s_watch_f;                     /* RADIO_ProbeWatch: what it is tuned to, 0 = not */

void RADIO_ProbeBegin(void)
{
	if (s_state == RADIO_TX || s_off)
		return;
	if (s_beep_ms)
		beep_end();
	s_monitor = false;
	audio(false);
	demod(D_FM);
	s_state = RADIO_RX;
	s_open_count = s_close_count = 0;
	s_probe = true;
	s_watch_f = 0;
}

static bool     s_listen;                      /* RADIO_ProbeListen: parked with the audio on */

uint16_t RADIO_ProbeRssi(uint32_t f, uint16_t settle_us)
{
	Band_t b = band_of(f);

	if (!s_probe)
		return 0;
	if (s_listen)
		RADIO_ProbeListen(0);
	s_watch_f = 0;
	if (b != s_probe_band) {
		front_end(b, false);
		s_probe_band = b;
	}
	BK4819_SetFrequency(f);
	BK4819_RxOn();
	s_rx_asleep = false;
	SYSTEM_WaitUs(settle_us);            /* real time: the loop delay ran 4x short at 160 MHz (no signal, 2026-12) */
	for (unsigned guard = 50; guard && (BK4819_ReadRegister(0x63) & 0xFFu) >= 200u; guard--)
		SYSTEM_DelayUs(1);
	(void)BK4819_GetRSSI();
	return BK4819_GetRSSI();
}

/* Parked on f to hear it (Sean, 2026-11-24: a station tuned on the spectrum was never heard, as the sweep keeps the
 * audio off). Wide filter, sub-audio off, the audio path opened as RADIO_Monitor does; AM in the airband when the
 * VFO's modulation is AUTO. Broadcast FM (75 kHz deviation) is wider than the BK4819's widest filter, so it is heard
 * loud and distorted; the AC695N's own FM receiver (ROADMAP 3.9) is what plays it properly. */
void RADIO_ProbeListen(uint32_t f)
{
	bool am;

	if (!s_probe)
		return;
	if (f == 0) {
		if (s_listen) {
			s_listen = false;
			BK4819_SetAF(BK4819_AF_MUTE);
			IO_Amp(AUDIO_RX, false);
			IO_LedRx(false);
		}
		return;
	}
	am = gVfo.mod == MOD_AM || (gVfo.mod == MOD_AUTO && band_of(f) == BAND_AIR);
	s_probe_band = band_of(f);
	front_end(s_probe_band, false);
	BK4819_SetFrequency(f);
	BK4819_SetFilterBandwidth(am);
	BK4819_SetVolume(gVfo.volume);
	BK4819_CssOff();
	BK4819_RxOn();
	s_rx_asleep = false;
	s_listen = true;
	BK4819_SetAF(am ? BK4819_AF_AM : BK4819_AF_FM);
	IO_Amp(AUDIO_RX, true);
	IO_LedRx(true);
}

uint16_t RADIO_ProbeLevel(void)
{
	return s_listen ? BK4819_GetRSSI() : 0;
}

bool RADIO_Probing(void) { return s_probe; }
bool RADIO_ProbeListening(void) { return s_listen; }

/* the squelch's open and close RSSI levels for gVfo (raw, as RADIO_Rssi); squelch 0 as 1 */
static void sq_levels(uint8_t *o, uint8_t *c)
{
	uint8_t sq = gVfo.squelch ? gVfo.squelch : 1u;
	if (CALIB_Present())
		CALIB_Squelch(gVfo.freq, sq, o, c);
	else {
		*o = (uint8_t)((-127 + 5 * sq + 160) * 2);
		*c = (uint8_t)(*o - 6u);
	}
}

/* CW as the receiver hears it (radio/morse.h), every tick: tone = the BK4819's audio level (REG_64) over level;
 * otherwise the carrier: the RSSI at the squelch's open level turns it on, under its close level off. False while
 * transmitting, probing, parked or asleep. *raw: the value compared (for the MORSE app's meter). */
static uint16_t s_floor;                 /* the level with no signal, 8ths of an RSSI unit; 0 = not known */

/* every 10 ms with the receiver on */
static void cw_level(bool open)
{
	if (s_cw_wait_ms) {
		s_cw_wait_ms = (uint16_t)(s_cw_wait_ms - 10u);
		return;
	}
	if (open)
		s_cw_sig_ms = 1500u;
	else if (s_cw_sig_ms)
		s_cw_sig_ms = (uint16_t)(s_cw_sig_ms - 10u);
	else                                 /* quiet a while: the noise */
		s_floor = s_floor ? (uint16_t)(s_floor - s_floor / 8u + s_rssi) : (uint16_t)(s_rssi * 8u);
}

bool RADIO_CwKey(bool tone, uint16_t level, uint16_t *raw)
{
	static bool on;
	uint8_t o, c;

	if (raw)
		*raw = 0;
	if (s_state == RADIO_TX || s_probe || s_parked || s_rx_asleep || s_beep_ms || s_cw_wait_ms)
		return on = false;
	if (tone) {
		uint16_t v = BK4819_GetVoiceLevel();
		if (raw)
			*raw = v;
		return on = v >= level && s_cw_sig_ms;
	}
	if (raw)
		*raw = s_rssi;
	sq_levels(&o, &c);
	if (c >= o)
		c = (uint8_t)(o - 4u);
	if (s_floor / 8u + 12u > o && s_floor / 8u + 12u < 250u) {   /* at least 6 dB over the noise */
		o = (uint8_t)(s_floor / 8u + 12u);
		c = (uint8_t)(o - 4u);
	}
	if (!s_cw_sig_ms)                    /* the chip's own squelch (RSSI, noise and glitches) hears no signal */
		return on = false;
	on = on ? s_rssi >= c : s_rssi >= o;
	return on;
}

/* A call on gVfo while an app has the receiver. The level 3 ms after tuning only says "maybe": with the FM radio's
 * clocks on, or a noisy place, the noise alone is over the squelch's RSSI level, and every such app was closed by a call
 * that was none (Sean's radio, 2026-11-28: the FM radio left as soon as it played, the waterfall began again every
 * third line). So it must also be 4 dB over what was there before, and the chip's own squelch (RSSI, noise and
 * glitches) must open within 60 ms. A level that does not pass is the new floor, so the long look is rare. */
static bool peek_open(void)
{
	uint16_t bw = BK4819_ReadRegister(0x43);
	unsigned run = 0;

	BK4819_SetFilterBandwidth(gVfo.narrow || RADIO_IsAm());
	squelch_levels();
	SYSTEM_DelayUs(15000);
	for (unsigned n = 0; n < 9u && run < 4u; n++) {
		SYSTEM_DelayUs(5000);
		run = BK4819_SquelchOpen() ? run + 1u : 0;
	}
	BK4819_WriteRegister(0x43, bw);
	return run >= 4u;
}

static bool peek_new(uint16_t r)         /* over the floor of this frequency? */
{
	static struct { uint32_t f; uint16_t floor; } s[2];
	static uint8_t at;
	unsigned i = s[0].f == gVfo.freq ? 0u : s[1].f == gVfo.freq ? 1u : 2u;
	uint8_t o, c;

	sq_levels(&o, &c);
	if (i == 2u) {
		i = at ^= 1u;
		s[i].f = gVfo.freq;
		s[i].floor = 0;
	}
	if (r >= o && r >= s[i].floor + 8u) {
		if (peek_open())
			return true;
		s[i].floor = r;
	} else
		s[i].floor = (uint16_t)((s[i].floor * 3u + r) / 4u);
	return false;
}

bool RADIO_ProbePeek(void)
{
	if (!s_probe || !gVfo.squelch || s_state == RADIO_TX)
		return false;                    /* squelch 0 (always open) would always take over */
	if (s_listen)
		return false;                    /* an app's station is playing (WEATHER, MARINE): each look was a gap in it (Sean, 2026-11-28) */
	return peek_new(RADIO_ProbeRssi(gVfo.freq, 3200));
}

/* FM RADIO (the MCU's own receiver plays): the BK4819 has nothing else to do, so it stays on gVfo with its audio off and is
 * looked at every 10 ms. As peek_new: over the squelch's level and 4 dB over what was there before, and the chip's
 * squelch open for 80 ms without a gap; with a receive tone, that heard too. What stays up for a second and never opens
 * the squelch is the new floor. */
#define WATCH_SETTLE 6u                  /* ticks after tuning */
#define WATCH_START  100u                /* and after ProbeBegin: the FM receiver starts */
#define WATCH_OPEN   8u
static uint8_t s_watch_wait, s_watch_open, s_watch_tone, s_watch_up;

bool RADIO_ProbeWatchBusy(void) { return s_watch_open != 0; }

bool RADIO_ProbeWatch(void)
{
	static struct { uint32_t f; uint16_t floor16; } s[2];   /* floor16: the level x 16 */
	static uint8_t at;
	unsigned i = s[0].f == gVfo.freq ? 0u : s[1].f == gVfo.freq ? 1u : 2u;
	uint16_t r, tone = TONE_Normalise(gVfo.rx_tone);
	uint8_t o, c;

	if (!s_probe || s_listen || !gVfo.squelch || s_state == RADIO_TX)
		return false;
	if (s_watch_f != gVfo.freq) {
		front_end(band_of(gVfo.freq), false);
		s_probe_band = band_of(gVfo.freq);
		BK4819_SetFrequency(gVfo.freq);
		BK4819_SetFilterBandwidth(gVfo.narrow || RADIO_IsAm());
		css_set(tone);
		BK4819_RxOn();
		s_rx_asleep = false;
		squelch_levels();
		s_watch_wait = s_watch_f ? WATCH_SETTLE : WATCH_START;
		s_watch_f = gVfo.freq;
		s_watch_open = s_watch_tone = s_watch_up = 0;
		return false;
	}
	if (s_watch_wait && --s_watch_wait)
		return false;
	if (i == 2u) {
		i = at ^= 1u;
		s[i].f = gVfo.freq;
		s[i].floor16 = 0;
	}
	r = BK4819_GetRSSI();
	sq_levels(&o, &c);
	if (r < o || r * 16u < s[i].floor16 + 8u * 16u) {
		s[i].floor16 = (uint16_t)(s[i].floor16 + ((int)(r * 16u) - (int)s[i].floor16) / 8);
		s_watch_open = s_watch_tone = s_watch_up = 0;
		return false;
	}
	if (!BK4819_SquelchOpen()) {
		s_watch_open = s_watch_tone = 0;
		if (++s_watch_up >= 100u) {
			s[i].floor16 = (uint16_t)(r * 16u);
			s_watch_up = 0;
		}
		return false;
	}
	s_watch_up = 0;
	if (s_watch_open < WATCH_OPEN)
		s_watch_open++;
	s_watch_tone = tone && !BK4819_CssHeard(css_kind(tone)) ? 0 : s_watch_tone < 3u ? (uint8_t)(s_watch_tone + 1u) : 3u;
	return s_watch_open >= WATCH_OPEN && s_watch_tone >= 3u;
}

/* Fast scan's look. The squelch's open level alone is not enough: where it is under the noise (VHF with stock's formula,
 * 1.0.22), every step was a hit and the scan waited on each (issue 23). So a hit must also stand out of what the looks
 * before it read, unless it is far over the open level anyway. */
#define HIT_OVER_NOISE 8u                 /* 4 dB */
#define HIT_SURE       24u                /* 12 dB over the open level */
static uint16_t s_hit_noise;              /* the average of the looks lately, 8ths; 0 = none yet */

bool RADIO_ProbeHit(void)
{
	uint8_t o, c;
	uint16_t r, noise = s_hit_noise / 8u;

	sq_levels(&o, &c);
	r = RADIO_ProbeRssi(gVfo.freq, 3200);
	s_hit_noise = s_hit_noise ? (uint16_t)(s_hit_noise - noise + r) : (uint16_t)(r * 8u);
	return r + 4u >= o && (!noise || r >= noise + HIT_OVER_NOISE || r >= o + HIT_SURE);
}

void RADIO_ProbeEnd(void)
{
	if (!s_probe)
		return;
	RADIO_ProbeListen(0);
	s_probe = false;
	s_probe_band = (Band_t)0xFF;
	RADIO_Apply();
}

void RADIO_Init(void)
{
	s_overlay = s_overlay_monitor = false;
	s_cw_tx = (CwTx_t){0};          /* .ram2 is not cleared: a stale CW session would hold RADIO_Apply off */
	gVfo.freq = 14552000u;     /* 145.520 MHz */
	gVfo.step = 4;             /* 12.5 kHz */
	gVfo.squelch = 3;
	gVfo.volume = 10;
	gVfo.narrow = false;
	gVfo.mod = MOD_AUTO;
	gVfo.rx_tone = 0;
	gVfo.tx_tone = 0;
	gVfo.power = POWER_LOW;
	gVfo.tx_freq = 0;
	gVfo.rx_only = false;
	IO_Init();
	GPIO_ConfigOutput(PIN_RX_FRONT, true);
	s_state = RADIO_RX;
	RADIO_Apply();
}

/* Squelch the stock way: the thresholds go into the BK4819 (REG_78, open << 8 | close) and the chip's own squelch
 * result, REG_0C bit 1, opens and closes the audio (stock sub_01E4DE3C, read by the squelch-open routine
 * sub_01E4E408). Thresholds: the radio's own (store/calib.h), else level 1 opens at about -122 dBm, each level 5 dB
 * more, 3 dB hysteresis. An RSSI compare in software (the first receiver build) opened only for a blink on a radio
 * (2026-11-21), so the RSSI is now read only for the bar. */
static void squelch_levels(void)
{
	uint8_t o, c;

	if (CALIB_Present())
		CALIB_Squelch(gVfo.freq, gVfo.squelch, &o, &c);
	else {
		o = (uint8_t)((-127 + 5 * gVfo.squelch + 160) * 2);
		c = (uint8_t)(o - 6u);
	}
	BK4819_WriteRegister(BK4819_REG_78, (uint16_t)(o << 8 | c));
	BK4819_RxBand(gVfo.freq);            /* REG_4F by band (stock V0.04 writes it with REG_78; NRF none) */
}

/* A signal is there, tone or not: the chip's own squelch result (REG_0C bit 1, no tone in it). Dual watch uses it
 * so a carrier keeps it on a side while the tone detector locks, which takes a couple of hundred ms (radio,
 * 2026-11-22: with dual watch on, the other side never received). Not the RSSI against the REG_78 threshold: our
 * software RSSI compare was already wrong on a radio (squelch_levels), so it may have held dual watch on the active
 * side for ever. With squelch 0 the audio is always open, so only the chip's squelch counts. */
bool RADIO_Carrier(void)
{
	if (s_state == RADIO_TX || s_rx_asleep || s_probe || s_settle)
		return false;
	return BK4819_SquelchOpen() || (gVfo.squelch && !s_monitor && s_state == RADIO_RX_OPEN);
}

/* The beep's tone off and receive back on (BK4819_Beep turns the chip's receive path off while it plays). */
static void beep_end(void)
{
	s_beep_ms = 0;
	BK4819_Beep(0);
	IO_Amp(AUDIO_BEEP, false);
	if (s_state != RADIO_TX) {
		BK4819_RxOn();
		audio(s_state == RADIO_RX_OPEN);
	}
}

/* The squelch tail (Sean, 2026-12-02: a loud rush for half a second when the other station stops). The chip's squelch
 * closes late, and we wait 150 ms more before believing it, so the speaker played the noise all that time. Once the
 * chip's squelch has closed, the audio alone is muted 30 ms later (unless the RSSI says a signal is still there), while
 * the state stays open for the 150 ms so scan and dual watch see no difference. While the chip's squelch is open the
 * level has to stay 8 dB under what has been heard for 100 ms before the audio is muted: a dip of a few ticks is a
 * fading voice (2026-12-04: 30 ms of it chopped a signal that was still there, while the green LED said RX), a loss
 * that lasts is the station gone and the chip not caught up yet. A signal back above the level is heard again, and one
 * that stays far weaker (about 30 dB at once) with the squelch still open is taken as the new level after 600 ms (as in 1.0.21): without that,
 * the rest of its transmission stayed muted.
 *
 * The level is compared with what has been heard, never with REG_78's open level: on a radio (2026-12-05) the RSSI
 * read a step or more under that level with a strong signal, and a 100 ms compare against it muted the whole signal.
 * The average is held while the audio is cut, so a station that comes back is heard at once. */
#define TAIL_LOSS_TICKS 10u
#define TAIL_WEAKER_TICKS 60u
static void tail_cut(bool sq)
{
	uint8_t o, c;
	bool drop, faded, cut;

	sq_levels(&o, &c);
	faded = s_demod == D_FM && s_rssi + 16u <= s_sig_avg / 8u;   /* 8 dB under what has been heard */
	drop = faded && s_rssi < o;
	if (sq) {                            /* the chip says a signal is there: a dip is not the station gone */
		if (!s_cut)                      /* held while cut: the level a station has to come back to */
			s_sig_avg = s_sig_avg ? (uint16_t)(s_sig_avg - s_sig_avg / 8u + s_rssi) : (uint16_t)(s_rssi * 8u);
		s_gone = faded ? (s_gone < 255u ? (uint8_t)(s_gone + 1u) : s_gone) : 0;
		if (s_gone >= TAIL_WEAKER_TICKS) {
			s_sig_avg = (uint16_t)(s_rssi * 8u);
			s_gone = 0;
		}
		cut = s_gone >= TAIL_LOSS_TICKS;
	} else {
		if (s_rssi >= o && !drop) {      /* closed, but the level says a carrier is still there (a fade, not a tail) */
			s_gone = 0;
			s_sig_avg = s_sig_avg ? (uint16_t)(s_sig_avg - s_sig_avg / 8u + s_rssi) : (uint16_t)(s_rssi * 8u);
		} else if (s_gone < 255u)
			s_gone++;
		cut = s_gone >= 3u;
	}
	if (cut != s_cut) {
		s_cut = cut;
		if (!s_beep_ms)
			audio(true);
	}
}

void RADIO_Tick(void)
{
	bool sq;

	if (s_state == RADIO_TX)
		roger_tick();
	if (s_mute_ms && (s_mute_ms = s_mute_ms > 10u ? (uint16_t)(s_mute_ms - 10u) : 0) == 0 && s_state == RADIO_RX_OPEN)
		audio(true);
	if (s_beep_ms) {
		if (s_beep_ms > 10u)
			s_beep_ms -= 10u;
		else
			beep_end();
	}
	if (s_cw_tx.active && (s_state == RADIO_TX || s_overlay))   /* an ordinary receive gap still runs squelch */
		return;
	if (s_settle && --s_settle)
		return;
	if (s_state == RADIO_TX || s_beep_ms || s_rx_asleep || s_probe)   /* off while a beep plays, asleep, probing */
		return;
	s_rssi = BK4819_GetRSSI();
	demod(demod_of());                   /* AM FIX turned on or off */
	if (s_demod == D_FIX)
		am_fix();
	sq = BK4819_SquelchOpen();
	cw_level(sq);
	if (gVfo.squelch == 0 || s_monitor) {
		if (s_state != RADIO_RX_OPEN) {
			s_state = RADIO_RX_OPEN;
			s_cut = false;
			audio(true);
		}
		return;
	}
	/* Tone squelch: heard for 30 ms to open, missing for 200 ms to close (DCS and CTCSS decoders drop out briefly
	 * on a weak signal). */
	if (gVfo.rx_tone) {
		if (BK4819_CssHeard(css_kind(gVfo.rx_tone))) {
			s_tone_miss = 0;
			if (s_tone_count < 3u && ++s_tone_count == 3u)
				s_tone_heard = true;
		} else {
			s_tone_count = 0;
			if (s_tone_miss < 20u && ++s_tone_miss == 20u)
				s_tone_heard = false;
		}
	}
	if (s_state == RADIO_RX) {
		s_open_count = sq ? s_open_count + 1 : 0;
		if (s_open_count >= 3 && s_tone_heard) {
			s_state = RADIO_RX_OPEN;
			s_close_count = 0;
			s_cut = false;
			s_gone = 0;
			s_sig_avg = (uint16_t)(s_rssi * 8u);
			if (!s_beep_ms)
				audio(true);
		}
	} else {
		tail_cut(sq);
		s_close_count = !sq ? s_close_count + 1 : 0;
		if (s_close_count >= 15 || !s_tone_heard) {         /* 150 ms of quiet, or the tone gone */
			s_state = RADIO_RX;
			s_open_count = 0;
			s_cut = false;
			if (!s_beep_ms)
				audio(false);
		}
	}
}

RadioState_t RADIO_State(void) { return s_state; }

/* A DTMF character heard on receive, or 0 (only while the squelch is open, so noise can't make codes). */
char RADIO_DtmfPoll(void)
{
	static const char MAP[16] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', '*', '#' };
	int c;

	if (s_state != RADIO_RX_OPEN) {
		/* What the chip latched from noise is dropped while there is no carrier, so it does not come out when the squelch
		 * opens. With a carrier it is kept: a first digit heard while the squelch is still opening. */
		if (s_state == RADIO_RX && !RADIO_Carrier())
			(void)BK4819_DtmfTake();
		return 0;
	}
	c = BK4819_DtmfTake();
	return c < 0 ? 0 : MAP[c & 15];
}
uint16_t RADIO_Rssi(void) { return s_rssi; }

/* ------------------------------------------------------------------------------------------- transmit
 * Only where the TX lock allows (radio/txlock.h; the amateur bands by default, AGENTS.md rule 5), and only through
 * a transmit path the hardware has. */
static uint32_t tx_freq(void)
{
	return gVfo.tx_freq ? gVfo.tx_freq : gVfo.freq;
}

static const char *tx_refusal(uint32_t f, bool low, bool narrow, bool cw)
{
	Band_t b = band_of(f);
	const char *why;
	uint8_t bias;

	if (s_off)
		return "NO TX: SAFE MODE";
	if (!RADIO_ENABLE_TX)
		return "TX OFF IN BUILD";
	if (s_parked)
		return "NO TX ON BROADCAST";
	if (gVfo.rx_only)
		return "RX ONLY CHANNEL";
	if (!cw && s_overlay)
		return "NO VOICE TX IN CW";      /* the overlay is a CW receiver: a voice carrier there would be alone */
	if (!cw && demod_of())              /* a CW carrier is not a voice path: the demodulation does not forbid it */
		return "NO TX IN AM/USB";
	if (f < FREQ_MIN || f > FREQ_GAP_LO)        /* whatever the TX lock says: UNLOCKED too */
		return "NO TX PATH HERE";
	if ((why = TXLOCK_Check(f, low, narrow)) != 0)
		return why;
	if (b == BAND_AIR || b == BAND_220)
		return "NO TX PATH HERE";
	if (!CALIB_Present())
		return "NO TX: NO CALIB";
	if ((bias = CALIB_PaBias(f, gVfo.power)) == 0)   /* no calibration for this frequency: no TX */
		return "NO TX: CALIB 0";
	/* An erased endpoint is not a measured CW power setting (the p3 build's check). Voice admits 0xFF as before: this is
	 * not a calibration-integrity check. */
	if (cw && bias == 0xFFu)
		return "NO CW: CALIB FF";
	return 0;
}

const char *RADIO_TxRefusal(void)
{
	return tx_refusal(tx_freq(), gVfo.power == POWER_LOW, gVfo.narrow, false);
}

const char *RADIO_TxRefusalAt(uint32_t freq)
{
	return tx_refusal(freq, gVfo.power == POWER_LOW, gVfo.narrow, false);
}

const char *RADIO_CwTxRefusalAt(uint32_t freq)
{
	return tx_refusal(freq, gVfo.power == POWER_LOW, gVfo.narrow, true);
}

bool RADIO_TxAllowed(void) { return RADIO_TxRefusal() == 0; }

bool RADIO_StartTx(void)
{
	if (s_state == RADIO_TX || s_cw_tx.active || !RADIO_TxAllowed())
		return false;
	if (s_beep_ms)
		beep_end();
	audio(false);
	demod(D_FM);
	BK4819_DtmfRxOff();
	if (s_rx_asleep)                     /* the receive switches as they always were when transmitting */
		front_end(band_of(gVfo.freq), false);
	s_rx_asleep = false;
	s_probe = s_listen = false;    /* the TX set-up writes REG_37 again (BK4819_TxOn) */
	s_probe_band = (Band_t)0xFF;
	s_state = RADIO_TX;
	BK4819_SetFrequency(tx_freq());
	BK4819_SetFilterBandwidth(gVfo.narrow);
	front_end(band_of(tx_freq()), true);
	css_set(gVfo.tx_tone);
	{
		/* the calibrated gain, moved by the MIC GAIN setting (one chip step a notch) and kept inside the chip's field */
		int g = (int)CALIB_MicGain() + (int)(gRadioMicTrim > 30u ? 15u : gRadioMicTrim) - 15;

		BK4819_SetMicGain((uint8_t)(g < 0 ? 0 : g > (int)gVariant.mic_mask ? (int)gVariant.mic_mask : g));
	}
	BK4819_TxMute(false);
	BK4819_TxOn();
	BK4819_SetPa(CALIB_PaBias(tx_freq(), gVfo.power), CALIB_PaGain(gVfo.power));
	IO_LedTx(true);
	return true;
}

/* ------------------------------------------------------------------------------------------- CW keying
 * Ported from the owner's 1.0.15-p3 CW paddle build (build 20ed434, source.patch): a 4 ms bias ramp, 1 ms dead time and
 * 5 ms receive settle. Use the normal TX synthesizer state while keying. The frequency and
 * power are the guarded RF request's (the channel's calibrated power, docs/APP-API-DECISIONS.md 10.10) rather than the
 * p3 screen's 144-146 MHz LOW; receive is RADIO_Overlay (USB, 700 Hz, squelch open) rather than a private CW flag; and
 * the checks p3 made in app.c (programming, update, cable bytes, key lock, battery) are APP_TxRefusal, which app/rf.c
 * asks before every request and key. Everything here runs on the main thread, never in an interrupt. */
#define CW_PA_OFF_REG30 ((uint16_t)(BK4819_REG30_TX_ON & ~BK4819_REG30_PA_GAIN))
#define CW_RAMP_STEPS 16u
#define CW_RAMP_MS    4u
#define CW_RAMP_LATE_STEPS 3u
#define CW_WAIT_FAILED UINT32_MAX
#define CW_VCO_POWER_MS 1u
#define CW_CAL_TRIES    5u
#define CW_FIFTH_LIMIT_MS 19u  /* reserve the rest of a 40 WPM gap for key-up and RX */
#define CW_CAL_MS       3u
#define CW_CONFIRM_MS   3u
#define CW_PLL_LOCK     (1u << 9)       /* FD6818 REG_0C */

#if INPUT_ENABLE
void APP_ContactPoll(void) __attribute__((weak));   /* app.c, with INPUT_ENABLE: the core's contacts in a bounded wait */
#endif

static uint32_t cw_ticks(uint32_t tps, uint32_t ms)
{
	return (tps / 1000u) * ms + (tps % 1000u) * ms / 1000u;
}

/* No variable-speed delay and no idle callback (the BK4819 bus must not be re-entered): the poll hook only reads
 * contacts. A late or stopped timer fails closed; the poll limit bounds a stopped clock even though that clock cannot
 * supply a wall-time deadline, and is reset whenever the raw timer moves. */
static uint32_t cw_wait(uint32_t start, uint32_t after, uint32_t late)
{
	uint32_t previous = start;
	unsigned stalled = 0;

	for (;;) {
		uint32_t now = SYSTEM_Raw(), elapsed = now - start;
#if INPUT_ENABLE
		if (APP_ContactPoll)
			APP_ContactPoll();
#endif
		if (now == previous) {
			if (++stalled >= 4096u)
				return CW_WAIT_FAILED;
		} else {
			previous = now;
			stalled = 0;
		}
		if (elapsed > after + late)
			return CW_WAIT_FAILED;
		if (elapsed >= after)
			return elapsed;
		SYSTEM_WatchdogClear();
	}
}

/* Gate first: SetPa(0) uses the normal off gain byte, which must not be changed under an enabled gate at the end of the
 * falling envelope. Shutdown never waits for a ramp. */
static void cw_force_off(void)
{
	BK4819_WriteRegister(BK4819_REG_30, CW_PA_OFF_REG30);
	BK4819_SetPa(0, 0);
	IO_LedTx(false);
	s_cw_tx.keyed = false;
}

static void cw_restore(void)
{
	BK4819_WriteRegister(BK4819_REG_40, s_cw_tx.r40);
	BK4819_WriteRegister(BK4819_REG_50, s_cw_tx.r50);
	BK4819_WriteRegister(BK4819_REG_58, s_cw_tx.r58);
}

bool RADIO_CwActive(void) { return s_cw_tx.active; }
bool RADIO_CwKeyed(void) { return s_cw_tx.keyed; }
bool RADIO_CwReady(void) { return s_cw_tx.active && s_state == RADIO_TX; }
bool RADIO_CwPllFault(void) { return s_cw_tx.pll_fault; }

bool RADIO_CwCheckPll(void)
{
	if (gVariantKind != SYS_KIND_NRFB || (BK4819_ReadRegister(BK4819_REG_0C) & CW_PLL_LOCK))
		return true;
	RADIO_EndTx();
	s_cw_tx.pll_fault = true;
	return false;
}

static bool cw_receive_gap(void)
{
	uint32_t tps = SYSTEM_TicksPerSec();

	/* cw_force_off has closed the gate and zeroed the bias after the fall. */
	BK4819_WriteRegister(BK4819_REG_30, 0);
	front_end_off();
	if (cw_wait(SYSTEM_Raw(), cw_ticks(tps, 1u), cw_ticks(tps, 1u)) == CW_WAIT_FAILED)
		goto fail;
	BK4819_WriteRegister(BK4819_REG_40, s_cw_tx.r40);
	BK4819_WriteRegister(BK4819_REG_50, s_cw_tx.r50);
	BK4819_SetFrequency(rx_freq());
	BK4819_SetFilterBandwidth(s_overlay || gVfo.narrow || RADIO_IsAm());
	demod(demod_of());
	if (s_demod == D_USB)
		BK4819_WriteRegister(0x43, 0x3658);
	if (!s_overlay)
		rx_squelch_reset();
	BK4819_RxOn();
	if (!s_overlay)
		BK4819_DtmfRxOn();
	front_end(band_of(gVfo.freq), false);
	if (cw_wait(SYSTEM_Raw(), cw_ticks(tps, 5u), cw_ticks(tps, 1u)) == CW_WAIT_FAILED)
		goto fail;
	s_state = s_overlay || s_monitor || gVfo.squelch == 0 ? RADIO_RX_OPEN : RADIO_RX;
	audio(s_state == RADIO_RX_OPEN);
	return true;
fail:
	RADIO_EndTx();
	return false;
}

static bool cw_pa_off(void)
{
	return BK4819_ReadRegister(BK4819_REG_36) == 0x007Fu &&
	       !(BK4819_ReadRegister(BK4819_REG_30) & BK4819_REG30_PA_GAIN) &&
	       !(BK4819_ReadRegister(BK4819_REG_33) & (BK4819_GPIO_TX_VHF | BK4819_GPIO_TX_UHF));
}

/* One NRFB failed to lock at 145.650 MHz with the PLL isolated. Keep the muted TX blocks powered and
 * pulse only CAL. Make room for a fifth attempt by shortening intermediate misses only.
 * The caller restores receive on any failure. A lock lost during confirmation is never retried. */
static bool cw_nrfb_prepare(uint32_t tps, uint32_t begin)
{
	uint32_t late = cw_ticks(tps, 1u);
	uint32_t retry_low = (tps + 3999u) / 4000u;   /* at least 250 us */
	uint32_t limit = cw_ticks(tps, CW_FIFTH_LIMIT_MS);
	uint32_t latest = limit - retry_low - cw_ticks(tps, CW_CAL_MS) - cw_ticks(tps, CW_CONFIRM_MS);
	uint32_t start;

	if (!cw_pa_off())
		return false;
	BK4819_TxPrepare(true);
	if (cw_wait(SYSTEM_Raw(), cw_ticks(tps, CW_VCO_POWER_MS), late) == CW_WAIT_FAILED)
		return false;
	for (unsigned attempt = 1; attempt <= CW_CAL_TRIES; attempt++) {
		uint16_t status = 0, seen = 0;

		if (attempt > 1) {
			if (!cw_pa_off())
				return false;
			if (attempt == CW_CAL_TRIES && SYSTEM_Raw() - begin > latest)
				goto unlocked;
			BK4819_WriteRegister(BK4819_REG_30, BK4819_REG30_TX_PLL_ON);
			if (cw_wait(SYSTEM_Raw(), retry_low, late) == CW_WAIT_FAILED)
				return false;
		}
		BK4819_WriteRegister(BK4819_REG_30, CW_PA_OFF_REG30);
		start = SYSTEM_Raw();
		/* In 267 attempts on one NRFB, every lock at 3 ms was visible at 2 ms.
		 * Two lows can end a miss early. Only the 3 ms sample can start confirmation.
		 * Keep the full fourth attempt when the fifth no longer fits. */
		for (unsigned ms = 1; ms <= CW_CAL_MS; ms++) {
			if (cw_wait(start, cw_ticks(tps, ms), late) == CW_WAIT_FAILED)
				return false;
			status = BK4819_ReadRegister(BK4819_REG_0C);
			seen |= status;
			if (ms == 2 && !(seen & CW_PLL_LOCK) && attempt > 1 && attempt < CW_CAL_TRIES &&
			    (attempt < CW_CAL_TRIES - 1u || SYSTEM_Raw() - begin <= latest))
				break;
		}
		if (!(status & CW_PLL_LOCK))
			continue;

		start = SYSTEM_Raw();
		for (unsigned ms = 1; ms <= CW_CONFIRM_MS; ms++) {
			if (cw_wait(start, cw_ticks(tps, ms), late) == CW_WAIT_FAILED)
				return false;
			if (!(BK4819_ReadRegister(BK4819_REG_0C) & CW_PLL_LOCK))
				goto unlocked;
		}
		/* Include register and software time in the final check before routing TX. */
		return cw_pa_off() && (attempt != CW_CAL_TRIES || SYSTEM_Raw() - begin <= limit);
	}
unlocked:
	s_cw_tx.pll_fault = true;
	return false;
}

bool RADIO_CwPrepare(void)
{
	uint32_t tps = SYSTEM_TicksPerSec();
	bool pulses = gVariantKind == SYS_KIND_NRFB;
	uint32_t begin = pulses ? SYSTEM_Raw() : 0;

	s_cw_tx.pll_fault = false;
	if (!s_cw_tx.active) {
		if (s_state == RADIO_TX || RADIO_CwTxRefusalAt(tx_freq()))
			return false;              /* the radio is keyed by something else, or the checks say no */
		if (s_beep_ms)
			beep_end();
		s_cw_tx.r40 = BK4819_ReadRegister(BK4819_REG_40);
		s_cw_tx.r50 = BK4819_ReadRegister(BK4819_REG_50);
		s_cw_tx.r58 = BK4819_ReadRegister(BK4819_REG_58);
		s_cw_tx.bias = CALIB_PaBias(tx_freq(), gVfo.power);
		s_cw_tx.gain = CALIB_PaGain(gVfo.power);
		s_cw_tx.active = true;
		s_rx_asleep = s_probe = s_listen = false;
		s_probe_band = (Band_t)0xFF;
		IO_LedTx(false);
	}
	if (s_cw_tx.keyed)
		return false;
	if (tps < 1000u || RADIO_CwTxRefusalAt(tx_freq())) {
		RADIO_EndTx();
		return false;
	}
	if (s_state == RADIO_TX)
		return RADIO_CwCheckPll();      /* prepared already, with the PA off */
	/* RX_OPEN is no longer true once preparation starts muting and changing the path. A failed wait must take
	 * RADIO_EndTx's complete receive branch. */
	s_state = RADIO_RX;
	audio(false);
	BK4819_WriteRegister(BK4819_REG_30, 0);
	BK4819_SetPa(0, 0);
	front_end_off();
	if (!pulses && cw_wait(SYSTEM_Raw(), cw_ticks(tps, 1u), cw_ticks(tps, 1u)) == CW_WAIT_FAILED)
		goto fail;
	demod(D_FM);
	BK4819_DtmfRxOff();
	BK4819_WriteRegister(BK4819_REG_70, 0);
	BK4819_CssOff();
	BK4819_WriteRegister(BK4819_REG_58, (uint16_t)(s_cw_tx.r58 & ~1u));
	BK4819_TxMute(true);
	BK4819_WriteRegister(BK4819_REG_40, (uint16_t)(s_cw_tx.r40 & ~BK4819_REG40_TX_DEVIATION));
	BK4819_SetFrequency(tx_freq());
	BK4819_SetFilterBandwidth(gVfo.narrow);
	if (pulses) {
		if (!cw_nrfb_prepare(tps, begin))
			goto fail;
	} else {
		BK4819_TxPrepare(false);
		if (cw_wait(SYSTEM_Raw(), cw_ticks(tps, 5u), cw_ticks(tps, 1u)) == CW_WAIT_FAILED)
			goto fail;
	}
	front_end(band_of(tx_freq()), true);
	s_state = RADIO_TX;
	return true;
fail:
	RADIO_EndTx();
	return false;
}

bool RADIO_CwKeyTx(bool on)
{
	/* A symmetric requested bias curve, not a calibrated RF-amplitude curve. Logical ON/OFF start the rise/fall: the
	 * gate window includes the 4 ms fall. The keyer must count the blocked time in its next elapsed interval, without
	 * shortening marks or adding gap time. */
	static const uint8_t rise[CW_RAMP_STEPS + 1u] = {
		0, 2, 10, 21, 37, 57, 79, 103, 128, 152, 176, 198, 218, 234, 245, 253, 255
	};
	uint32_t tps, start, span, late;

	s_cw_tx.pll_fault = false;
	if (!s_cw_tx.active || (on && !RADIO_CwReady()))
		return false;
	if (on == s_cw_tx.keyed)
		return true;
	if (!RADIO_CwCheckPll())
		return false;
	tps = SYSTEM_TicksPerSec();
	if (tps < 1000u) {
		RADIO_EndTx();
		return false;
	}
	span = cw_ticks(tps, CW_RAMP_MS);
	late = span * CW_RAMP_LATE_STEPS / CW_RAMP_STEPS + 1u;
	if (on) {
		/* Select the calibrated gain while bias and PACTL are zero, before opening the PA gate. */
		BK4819_WriteRegister(BK4819_REG_36, (uint16_t)(s_cw_tx.gain & ~0x80u));
		BK4819_WriteRegister(BK4819_REG_30, BK4819_REG30_TX_ON);
	}
	start = SYSTEM_Raw();
	for (unsigned i = 1; i <= CW_RAMP_STEPS;) {
		uint32_t at = (span * i + CW_RAMP_STEPS - 1u) / CW_RAMP_STEPS;
		uint32_t elapsed = cw_wait(start, at, late);
		if (elapsed == CW_WAIT_FAILED) {
			RADIO_EndTx();
			return false;
		}
		if (on && i == 1u && !RADIO_CwCheckPll())
			return false;
		/* Use the bias for the current ramp time when service falls briefly behind.
		 * Replaying expired steps would extend the envelope into the next keyer interval. */
		unsigned step = elapsed >= span ? CW_RAMP_STEPS : elapsed * CW_RAMP_STEPS / span;
		unsigned level = rise[on ? step : CW_RAMP_STEPS - step];
		uint8_t bias = (uint8_t)((s_cw_tx.bias * level + 127u) / 255u);
		/* Keep the selected gain at zero bias too; the ordinary 0x007F off value comes only after the PA gate has
		 * closed, so key-up never briefly raises the internal gain. */
		BK4819_WriteRegister(BK4819_REG_36, bias ? (uint16_t)(bias << 8 | s_cw_tx.gain)
		                                            : (uint16_t)(s_cw_tx.gain & ~0x80u));
		i = step + 1u;
	}
	if (on) {
		if (!RADIO_CwCheckPll())
			return false;
		s_cw_tx.keyed = true;
		IO_LedTx(true);
		return true;
	}
	cw_force_off();
	return cw_receive_gap();
}

static void pitch_off(void)
{
	if (!s_cw_tx.pitch)
		return;
	s_cw_tx.pitch = false;
	BK4819_TxTonesOff();
	BK4819_TxMonitor(false);
	BK4819_SetVolume(gVfo.volume);
	IO_Amp(AUDIO_TONE, false);
}

void RADIO_EndTx(void)
{
	if (s_state != RADIO_TX && !s_cw_tx.active)
		return;
	if (s_cw_tx.active) {
		if (s_state == RADIO_TX)
			cw_force_off();
		else {
			BK4819_SetPa(0, 0);
			IO_LedTx(false);
		}
		cw_restore();                  /* RX_Apply rebuilds mode, tone and squelch, but not these */
		s_cw_tx.active = false;
	} else
	{
		pitch_off();
		RADIO_TxToneOff();
	}
	BK4819_SetPa(0, 0);
	BK4819_CssOff();
	front_end(band_of(gVfo.freq), false);
	IO_LedTx(false);
	s_state = RADIO_RX;
	RADIO_Apply();
}

/* ------------------------------------------------------------------------------------------- tones over the air */
/* DTMF pairs in the order of the stock table (0x01E66136): 0-9, A, B, C, D, *, #. */
static const uint16_t DTMF_HZ[16][2] = {
	{ 941, 1336 }, { 697, 1209 }, { 697, 1336 }, { 697, 1477 }, { 770, 1209 }, { 770, 1336 }, { 770, 1477 },
	{ 852, 1209 }, { 852, 1336 }, { 852, 1477 }, { 697, 1633 }, { 770, 1633 }, { 852, 1633 }, { 941, 1633 },
	{ 941, 1209 }, { 941, 1477 },
};
/* codes 17-20, stock bytes in 10 Hz at 0x01E654A2 */
static const uint16_t SINGLE_HZ[4] = { 1000, 1450, 1750, 2100 };
/* s_txmon: heard locally; s_txbk: through the BK4819's own monitor (no DAC, or APRS), else through the MCU's DAC */
static bool s_txtone, s_txmon, s_txdual, s_txbk;
static uint8_t  s_roger;                 /* the roger's note now, 1 or 2; 0 = none */
static uint16_t s_roger_ms;
static bool     s_roger_tail;            /* the squelch tail tone when it ends */

/* The local sound of a sent tone. Stock monitors it through the BK4819 (TX mode 4, AF out at a fixed low gain); on
 * these radios that gave a speaker pop and no tone (issue 96, NRFB V0.04 and V0.05), so it is played on the MCU's
 * DAC as the key beeps and the CW sidetone are. Without the DAC (FM radio playing, or a build without it) the BK4819
 * monitor as before. */
bool (*gRadioToneHook)(uint16_t hz1, uint16_t hz2, uint16_t ms);
#define TX_LOCAL_MS 60000u               /* long enough for any held key; ended by RADIO_TxToneOff */

static void tx_local(uint16_t hz1, uint16_t hz2)
{
	if (s_txbk)
		return;
	if (gRadioToneHook && gRadioToneHook(hz1, hz2, TX_LOCAL_MS))
		return;
	IO_Amp(AUDIO_TONE, true);
	BK4819_TxMonitor(true);
	s_txbk = true;
}

/* The generator on with the mic out, a first pitch pair, heard locally or not (dac: may use the MCU's DAC) */
static void tx_tone_begin(bool dual, uint16_t hz1, uint16_t hz2, uint16_t w1, uint16_t w2, bool monitor, bool dac)
{
	pitch_off();
	RADIO_TxToneOff();
	BK4819_TxTonesOn(dual);
	BK4819_TxTonePair(w1, w2);
	BK4819_TxToneMode(true);
	if (monitor) {
		if (!dac) {
			IO_Amp(AUDIO_TONE, true);
			BK4819_TxMonitor(true);
			s_txbk = true;
		} else
			tx_local(hz1, hz2);
	}
	s_txtone = true;
	s_txdual = dual;
	s_txmon = monitor;
}

static bool tx_tone(uint8_t code, bool monitor, bool dac)
{
	if (s_state != RADIO_TX || s_cw_tx.active || (code > 15 && (code < 17 || code > 20)))
		return false;
	if (code < 16) {
		uint16_t lo = DTMF_HZ[code][0], hi = DTMF_HZ[code][1];
		if (s_txtone && s_txdual && !s_roger && s_txmon == monitor) {   /* the next code of a sequence */
			BK4819_TxTonePair(BK4819_ToneWord(lo), BK4819_ToneWord(hi));
			if (monitor)
				tx_local(lo, hi);
			return true;
		}
		tx_tone_begin(true, lo, hi, BK4819_ToneWord(lo), BK4819_ToneWord(hi), monitor, dac);
	} else
		tx_tone_begin(false, SINGLE_HZ[code - 17], 0,
		              (uint16_t)((uint32_t)(SINGLE_HZ[code - 17] / 10u) * 1032444u / 10000u), 0,   /* stock sub_01E40B52 */
		              monitor, dac);
	return true;
}

bool RADIO_TxTone(uint8_t code, bool monitor) { return tx_tone(code, monitor, true); }

/* An AX.25 frame as Bell 202 AFSK (APRS), while transmitting: the one-tone generator in the stock DTMF-sidetone
 * mode (mic off, heard locally), its frequency word changed at each bit, 1200 Hz or 2200 Hz, 1200 bits a second
 * timed on Timer 2. The generator keeps its phase when the word changes (to be checked on a radio). Blocks for
 * the whole frame: about 1 s for a position report with 300 ms of flags first. */
bool RADIO_SendAfsk(const uint8_t *frame, unsigned len, unsigned pre_flags)
{
	Ax25Tx_t t;
	int lv;
	uint32_t t0, tps = SYSTEM_TicksPerSec(), k = 0;
	const uint16_t mark = BK4819_ToneWord(1200), space = BK4819_ToneWord(2200);

	if (!tx_tone(17, true, false))            /* heard through the BK4819: the DAC can't follow the bits */
		return false;
	AX25_TxStart(&t, frame, len, pre_flags, 3);
	t0 = SYSTEM_Raw();
	while ((lv = AX25_TxNext(&t)) >= 0) {
		BK4819_TxTonePair(lv ? mark : space, 0);
		k++;
		while (SYSTEM_Raw() - t0 < k * (tps / 8u) / 150u)      /* k / 1200 s, no 64-bit division */
			;
		if (!(k & 63u))
			SYSTEM_WatchdogClear();
	}
	RADIO_TxToneOff();
	return true;
}

/* Any two pitches on the channel, for apps: the two tone generators in the stock sidetone mode (microphone out, heard
 * locally). It stays until RADIO_EndTx. The key scan's RADIO_TxToneOff leaves it alone; a DTMF key takes the
 * generators over, and the next call takes them back. 0 Hz: that one silent. */
bool RADIO_TxPitch(uint16_t hz1, uint16_t hz2)
{
	if (s_state != RADIO_TX || s_cw_tx.active)
		return false;
	if (!s_cw_tx.pitch) {
		RADIO_TxToneOff();
		BK4819_TxTonesOn(true);
		IO_Amp(AUDIO_TONE, true);
		BK4819_TxMonitor(true);
		s_cw_tx.pitch = true;
	}
	BK4819_TxTonePair(hz1 ? BK4819_ToneWord(hz1) : 0, hz2 ? BK4819_ToneWord(hz2) : 0);
	return true;
}

void RADIO_TxToneSilence(void)
{
	if (!s_txtone)
		return;
	BK4819_TxTonePair(0, 0);
	if (s_txmon && !s_txbk && gRadioToneHook)
		(void)gRadioToneHook(0, 0, TX_LOCAL_MS);   /* silence, the amp kept on: no pop between codes */
}

void RADIO_TxToneOff(void)
{
	s_roger = 0;
	if (!s_txtone)
		return;
	BK4819_TxTonesOff();
	if (s_txbk) {
		BK4819_TxMonitor(false);
		BK4819_SetVolume(gVfo.volume);
		IO_Amp(AUDIO_TONE, false);
	} else {
		if (s_txmon && gRadioToneHook)
			(void)gRadioToneHook(0, 0, 0);
		BK4819_TxToneMode(false);         /* the mic back */
	}
	s_txtone = s_txmon = s_txbk = false;
}

bool RADIO_TxToneOn(void) { return s_txtone; }

/* Roger beep: stock's two pitches, 1000 Hz then 850 Hz, each RADIO_ROGER_NOTE_MS (stock: 40 ms, which was too short
 * to be heard on the air once the transmitter had settled). Played by RADIO_Tick, so nothing blocks. */
static const uint16_t ROGER_HZ[2] = { 1000, 850 };

bool RADIO_Roger(bool tail_after)
{
	if (s_state != RADIO_TX || s_cw_tx.active)
		return false;
	tx_tone_begin(false, ROGER_HZ[0], 0, BK4819_ToneWord(ROGER_HZ[0]), 0, true, true);
	s_roger = 1;
	s_roger_ms = RADIO_ROGER_NOTE_MS;
	s_roger_tail = tail_after;
	return true;
}

bool RADIO_RogerBusy(void) { return s_roger != 0; }

static void roger_tick(void)
{
	if (!s_roger || (s_roger_ms = s_roger_ms > 10u ? (uint16_t)(s_roger_ms - 10u) : 0) != 0)
		return;
	if (s_roger < 2u) {
		s_roger++;
		s_roger_ms = RADIO_ROGER_NOTE_MS;
		BK4819_TxTonePair(BK4819_ToneWord(ROGER_HZ[1]), 0);
		if (!s_txbk && gRadioToneHook)
			(void)gRadioToneHook(ROGER_HZ[1], 0, TX_LOCAL_MS);
		return;
	}
	RADIO_TxToneOff();                   /* s_roger = 0 */
	if (s_roger_tail)
		RADIO_TxTail();
}

void RADIO_MuteRx(uint16_t ms)
{
	s_mute_ms = ms;
	if (ms)
		audio(false);
}

void RADIO_TxTail(void)
{
	ToneKind_t k = TONE_Kind(gVfo.tx_tone);

	if (s_state != RADIO_TX || s_cw_tx.active)
		return;
	BK4819_TailTone(k == TONE_DCS_N || k == TONE_DCS_I, CALIB_CtcssLevel());
}

/* A short local tone (key beep, errors), never sent over the air. */
bool (*gRadioBeepHook)(uint16_t hz, uint16_t ms);

void RADIO_BeepCancel(void)
{
#if APP_FM_ENABLE
	FMRX_BeepCancel();                 /* the MCU's DAC: the tone's own count and the amp */
#endif
	if (s_beep_ms)
		beep_end();                    /* the BK4819 path: tone off, receive and its audio back */
}

void RADIO_Beep(uint16_t hz, uint16_t ms)
{
	if (s_cw_tx.active && s_state == RADIO_TX) {
		/* The CW sidetone plays while the transmitter is prepared for a mark, and during the mark: the MCU's DAC
		 * only. The BK4819's tone generator runs on its transmit audio path, so without the hook there is no local
		 * sound and none is claimed (app/rf.c's sidetone). */
		if (gRadioBeepHook)
			(void)gRadioBeepHook(hz, ms);
		return;
	}
	/* not while transmitting; not while the spectrum probes either: each step turns the receive path on again,
	 * which with the beep's audio routing played receiver noise (radio, 2026-11-24: "white noise" on UP/DOWN) */
	if (s_state == RADIO_TX || s_overlay || s_off)
		return;
	if (gRadioBeepHook && gRadioBeepHook(hz, ms))
		return;                          /* the MCU's DAC played it (app.c): the BK4819 untouched */
	if (s_probe || s_parked)
		return;
	IO_Amp(AUDIO_BEEP, true);
	BK4819_Beep(hz);
	s_beep_ms = ms;
}
