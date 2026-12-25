/* Open-UV5R-Mini: the radio core: one VFO, receive with squelch, transmit (guarded).
 *
 * Written for this radio from the stock app's hardware facts (docs/RE-NOTES.md, "Peripheral sweep"), with the
 * structure of the UV-K5 open firmware (DualTachyon) as a reference for how a radio firmware is laid out. Not tried
 * on a radio yet.
 */
#ifndef APP_RADIO_H
#define APP_RADIO_H

#include <stdbool.h>
#include <stdint.h>

/* Transmit: switched by ENABLE_TX in features.mk (on since 2026-11-23, receive works on a radio). Even when on, it
 * only works inside the amateur bands in radio.c, and only with the radio's own PA calibration (store/calib.h). */
#ifndef RADIO_ENABLE_TX
#define RADIO_ENABLE_TX 0
#endif

#define FREQ_MIN  1800000u    /* 18 MHz, in 10 Hz units */
#define FREQ_MAX 130000000u   /* 1300 MHz */
/* The BK4819 tunes 18-660 and 840-1300 MHz (the range the UV-K5 open firmwares' wide receive opens: they only lift the
 * limits and step over the gap). Above 660 MHz nothing in this radio is made for it: the 400-520 MHz front end is what
 * there is, so it hears little, and it never transmits there (RADIO_TxRefusal). */
#define FREQ_GAP_LO 66000000u /* the last of the lower part */
#define FREQ_GAP_HI 84000000u /* the first of the upper */
#define FREQ_OK(f) ((f) >= FREQ_MIN && (f) <= FREQ_MAX && ((f) <= FREQ_GAP_LO || (f) >= FREQ_GAP_HI))
#define FREQ_SAVED_MAX 99999999u   /* stock's records hold 8 digits: from 1000 MHz on nothing can be saved */

typedef enum { MOD_AUTO = 0, MOD_FM, MOD_AM, MOD_USB } Modulation_t;   /* USB: both sidebands, as the chip has it; receive only, as AM */
typedef enum { RADIO_RX = 0, RADIO_RX_OPEN, RADIO_TX } RadioState_t;

typedef struct {
	uint32_t     freq;        /* 10 Hz units */
	uint8_t      step;        /* index into RADIO_Steps */
	uint8_t      squelch;     /* 0 (open) .. 9 */
	uint8_t      volume;      /* 0 .. 15 */
	bool         narrow;
	Modulation_t mod;
	uint16_t     rx_tone;     /* radio/tones.h encoding (stock): 0 none, CTCSS 0.1 Hz, DCS index */
	uint16_t     tx_tone;
	uint8_t      power;       /* POWER_HIGH / POWER_LOW (store/calib.h) */
	uint32_t     tx_freq;     /* 10 Hz; 0 = same as freq */
	bool         rx_only;     /* a channel with no TX frequency */
	uint8_t      ptt_id;      /* channel byte 13: bit 0 send the up code at TX start, bit 1 the down code at the end */
	bool         wfm;         /* broadcast FM (WFM) on the MCU's FM receiver where it reaches (app.c, app/bcast.h);
	                           * the radio core ignores it (the app parks the BK4819, RADIO_Park) */
} Vfo_t;

extern Vfo_t gVfo;
extern const uint16_t RADIO_Steps[];    /* 10 Hz units */
extern const uint8_t  RADIO_StepCount;
uint16_t RADIO_StepAt(uint8_t i);        /* for the app modules */
uint8_t  RADIO_StepN(void);

void         RADIO_Init(void);
void         RADIO_Apply(void);            /* after any change to gVfo */
void         RADIO_Tick(void);             /* every 10 ms: squelch */
bool         RADIO_ToneHeard(void);        /* the receive tone is heard (true with no receive tone) */
bool         RADIO_Carrier(void);          /* a signal is there (squelch or RSSI), whether or not its tone matches */
char         RADIO_DtmfPoll(void);         /* a DTMF character heard, or 0 */
bool         RADIO_CwKey(bool tone, uint16_t level, uint16_t *raw);   /* CW keyed on receive (radio/morse.h) */
RadioState_t RADIO_State(void);
uint16_t     RADIO_Rssi(void);             /* last raw RSSI (dBm = raw / 2 - 160) */
bool         RADIO_IsAm(void);
uint16_t     RADIO_Step(void);              /* gVfo's tuning step, 10 Hz units: a 25th of its step in USB */
extern bool  gRadioAmFix;                   /* AM FIX: the gain held where the AM demodulator isn't overloaded (app.c) */
extern uint8_t gRadioMicTrim;                /* MIC GAIN: 0..30, 15 = as calibrated; each notch moves the chip's gain one step, 0.5 dB (radio.c) */
bool         RADIO_TxAllowed(void);
const char  *RADIO_TxRefusalAt(uint32_t freq);   /* the same checks for a frequency the app asked for */
const char  *RADIO_TxRefusal(void);        /* why transmit is refused here (for the screen), or 0 if allowed */
bool         RADIO_StartTx(void);          /* false if refused */
void         RADIO_EndTx(void);
/* CW for the guarded RF table (app/rf.c): a carrier keyed with the PA gated and its bias ramped, so a mark starts and
 * ends inside the app's 4 + 1 + 5 ms budget (RF_RAMP_DOWN_MS + RF_DEAD_MS + RF_SETTLE_MS). The times are requested,
 * not measured on hardware (docs/APP-API-DECISIONS.md 10.10). The channel's calibrated power; the frequency is the
 * app's request (app/rf.c's RF_MODE_CW), and every transmit check runs here again (RADIO_CwTxRefusalAt).
 * prepare tunes the transmit path with the PA off (safe again after a mark); key on ramps the bias up, key off ramps it
 * down, gates the PA off and puts receive back. Active stays true between marks, until RADIO_EndTx. */
const char  *RADIO_CwTxRefusalAt(uint32_t freq);   /* the checks for a CW carrier there, with the channel's power */
bool         RADIO_CwPrepare(void);        /* PA-off, ready to key; also the retune in the gap before a mark */
bool         RADIO_CwKeyTx(bool on);       /* a mark on, or off back to receive */
bool         RADIO_CwActive(void);         /* a CW session is set up (between marks too) */
bool         RADIO_CwKeyed(void);
bool         RADIO_CwReady(void);          /* set up, and the transmitter is on */
bool         RADIO_CwCheckPll(void);       /* ends NRFB CW transmit if the synthesizer is unlocked */
bool         RADIO_CwPllFault(void);       /* the last CW prepare or key transition failed on lock */
void APP_ContactPoll(void);                /* app.c, weak: the contacts inside a bounded CW wait; no bus or radio calls */
void         RADIO_Beep(uint16_t hz, uint16_t ms);
void         RADIO_BeepCancel(void);     /* the sidetone off now (the countdown, the beep amp) */
/* When set and it returns true, it played the beep (the MCU's DAC, app.c); otherwise the BK4819's tone generator on
 * its transmit audio path does, which can put a blip on the air (Sean, 2026-11-27). */
extern bool (*gRadioBeepHook)(uint16_t hz, uint16_t ms);
void         RADIO_Monitor(bool on);        /* squelch held open while on */
void         RADIO_Overlay(bool on);        /* APP_RF: USB, 700 Hz beat, squelch open, gVfo unchanged */
bool         RADIO_OverlayOn(void);
/* The BK4819 asleep and left alone while the MCU's FM receiver plays broadcast FM on gVfo (app.c): RADIO_Apply
 * keeps gVfo only, no squelch, monitor, beep or transmit; false wakes it on gVfo */
void         RADIO_Park(bool on);
bool         RADIO_Parked(void);
void         RADIO_Off(void);      /* safe mode (EXIT held at power-on): no receive and no transmit until the next start */
bool         RADIO_IsOff(void);
void         RADIO_RxSleep(void);           /* the receiver (BK4819) asleep until RADIO_Apply or RADIO_StartTx */
bool         RADIO_RxAsleep(void);
/* Spectrum: audio off, the squelch idle; RADIO_ProbeRssi(f) tunes to f, waits settle_us and reads the raw RSSI;
 * RADIO_ProbeEnd tunes back to gVfo (RADIO_Apply). */
void         RADIO_ProbeBegin(void);
uint16_t     RADIO_ProbeRssi(uint32_t freq, uint16_t settle_us);
void         RADIO_ProbeEnd(void);
/* While an app probes: a short look at gVfo (tuned there, read, tuned back where the app was, listening again if it
 * was), true if its signal is above the squelch's open level. For the receive priority (app.c). */
bool         RADIO_ProbePeek(void);
bool         RADIO_ProbeWatch(void);     /* probing, every 10 ms: the receiver stays on gVfo, quiet; true: a call there */
bool         RADIO_ProbeWatchBusy(void); /* a signal is being looked at: not the time to go to the other side */
bool         RADIO_ProbeHit(void);       /* probing: a signal on gVfo.freq, near the squelch's level and over the noise */
bool         RADIO_Probing(void);
bool         RADIO_ProbeListening(void);    /* an app's station is playing (RADIO_ProbeListen) */
/* Spectrum listening: the receiver parked on f with the audio on (wide, no sub-audio, squelch open), gVfo left
 * alone; 0 mutes it again. RADIO_ProbeLevel reads the RSSI there (raw, as RADIO_Rssi). */
void         RADIO_ProbeListen(uint32_t freq);
uint16_t     RADIO_ProbeLevel(void);
bool         RADIO_MonitorOn(void);

/* Tones sent while transmitting (stock sub_01E510A2): code 0-15 = DTMF 0-9, A, B, C, D, *, #; 17-20 = one tone of
 * 1000, 1450, 1750 or 2100 Hz. Until RADIO_TxToneOff. monitor: heard locally with the mic left out (stock setting
 * 0x09 bit 0). Does nothing unless transmitting. */
bool         RADIO_TxTone(uint8_t code, bool monitor);
/* Two pitches in Hz on the channel while transmitting (0: that one silent), until RADIO_EndTx. False: not transmitting. */
bool         RADIO_TxPitch(uint16_t hz1, uint16_t hz2);
void         RADIO_TxToneOff(void);
bool         RADIO_SendAfsk(const uint8_t *frame, unsigned len, unsigned pre_flags);   /* APRS, while transmitting */
void         RADIO_TxToneSilence(void);        /* between the codes of a sequence (generator left on) */
bool         RADIO_TxToneOn(void);
/* Roger beep at the end of transmit (stock sub_01E4DCC2): 1000 Hz then 850 Hz, mic out, heard locally. It plays on
 * RADIO_Tick for 2 x RADIO_ROGER_NOTE_MS; tail_after: then the squelch tail (RADIO_TxTail). False: not transmitting.
 * RADIO_TxToneOff, RADIO_TxTone and RADIO_EndTx cut it short. */
#define RADIO_ROGER_NOTE_MS 100u
bool         RADIO_Roger(bool tail_after);
bool         RADIO_RogerBusy(void);
/* When set, it plays a sent tone locally (1 or 2 pitches; both 0 = silence, ms 0 = off) and returns true (the MCU's
 * DAC, app.c); otherwise the BK4819's monitor does. */
extern bool (*gRadioToneHook)(uint16_t hz1, uint16_t hz2, uint16_t ms);
/* Squelch tail elimination (stock setting 0x14): the 55 Hz tail, or the DCS turn-off, until RADIO_EndTx. */
void         RADIO_TxTail(void);
/* Receive audio stays off for ms (stock "repeater tail clear", setting 0x15 x 100 ms after transmit ends). */
void         RADIO_MuteRx(uint16_t ms);
/* Stock keeps transmitting 400 ms after PTT is let go (sub_01E4DCC2 sets a 40-tick count, 0x01E4FB9E waits for it). */
#define RADIO_TX_TAIL_MS 400u

#endif
