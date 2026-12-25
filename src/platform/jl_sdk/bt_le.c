/* Open-UV5R-Mini: the bare-metal BLE backend (ENABLE_BT_LE): bt/bt.h on JieLi's Bluetooth controller library.
 *
 * The controller (btctrler.a, JieLi's public BR23 SDK, Apache-2.0, copied into build/sdk/ by tools/sdk/fm_libs.sh;
 * docs/THIRD-PARTY.md) is driven the way JieLi's own host drives it: commands through its direct calls
 * (ll_hci_scan_set_params, ll_hci_scan_enable, ll_hci_adv_set_*), events back as standard HCI event packets to
 * hci_packet_handler, which the host defines (here). The controller's task is run from our main loop
 * (BTLE_Tick: its message queue, then hci_controller_run_loop) instead of an OS task; bt_glue.c has the stand-ins.
 *
 * Bluetooth runs only while an app has it (scanning or advertising): started on the first request, stopped when
 * nothing needs it. Its RAM (the library's variables, our queue and the Bluetooth heap) is low RAM 0x3000..0xC000
 * ("btram", firmware.ld), set up fresh at every start. Scanning, non-connectable advertising (beacons), and one
 * connection as a peripheral for the serial link (BT_Init): connectable advertising under the radio's name (store/name.h) with the Nordic
 * UART Service, whose GATT server is bt/gatt.c. Pairing (bt/smp.h): legacy pairing in pairing mode, passkey on
 * the screen, keys made again from a secret instead of stored. Nothing is written to flash (docs/BLUETOOTH.md). */
#include "platform/jl_sdk/bt_ctl.h"
#include <stddef.h>
#include "bt/bt.h"
#include "module/map.h"
#include "bt/gatt.h"
#include "bt/smp.h"
#include "driver/flash.h"
#include "store/calib.h"
#include "store/name.h"
#include "bsp/ac695n.h"
#include "driver/system.h"
#include "platform/jl_sdk/bt_glue.h"
#include "platform/jl_sdk/bt_le.h"
#if APP_FM_ENABLE
#include "platform/jl_sdk/fmrx.h"
#endif

/* ------------------------------------------------------------------ the library's calls we use */
extern const void *hci_transport_h4_controller_instance(void);
#if BT_CLASSIC_ENABLE
#endif
extern int  btctrler_task_init(const void *transport, const void *config);
extern void hci_controller_init(void);
extern void hci_controller_run_loop(void);
extern void ll_event_handler(int *msg);
extern void ll_hci_cmd_handler(int *msg);
#if BT_CLASSIC_ENABLE
#endif
extern void hci_controller_destory(void);
extern void bt_pll_para(uint32_t osc, uint32_t sys, uint8_t low_power, uint8_t xosc);
extern void bt_max_pwr_set(uint8_t pwr, uint8_t pg_pwr, uint8_t iq_pwr, uint8_t ble_pwr);
extern void dev_hci_set_event_mask(const uint8_t *mask);
extern void ll_hci_set_event_mask(const uint8_t *mask);
extern int  le_controller_set_mac(void *addr);
extern int  le_controller_set_random_mac(void *addr);
extern void ll_hci_scan_set_params(uint8_t scan_type, uint16_t interval, uint16_t window);
extern int  ll_hci_scan_enable(uint8_t enable, uint8_t filter_duplicates);
/* type: HCI's advertising type, and the own address type (1 random) in bits 8-15: the library puts the two bytes side by side */
extern void ll_hci_adv_set_params(uint16_t min, uint16_t max, uint32_t type, uint8_t direct_type,
                                  const uint8_t *direct_addr, uint8_t channel_map, uint8_t filter);
extern void ll_hci_adv_set_data(uint8_t len, const uint8_t *data);
extern int  ll_hci_adv_enable(uint8_t enable);
extern void ll_hci_adv_scan_response_set_data(uint8_t len, const uint8_t *data);
extern int config_btctler_le_roles, config_btctler_le_hw_nums;
extern void ll_hci_private_free_dma_rx(const uint8_t *packet);
extern int  ll_hci_long_term_key_request_reply(uint16_t handle, const uint8_t *ltk);
extern int  ll_hci_long_term_key_request_nagative_reply(uint16_t handle);

/* the serial service only for paired phones (features.mk ENABLE_BT_PAIRED_ONLY) */
#ifndef BT_PAIRED_ONLY
#define BT_PAIRED_ONLY 0
#endif

/* the controller task's messages (SDK btctrler_task.h: Q_USER + n) */
#define MSG_LL_EVENT     0x400005
#define MSG_HCI_CMD_TO_LL 0x400006
#define MSG_LMP_EVENT     0x400001     /* classic: the controller's own task loop handles these three the same way */
#define MSG_LMP_HCI_CMD   0x400002
#define MSG_LMP_CMD_CONN  0x400003
#define MSG_TASK_READY   0x40000C

/* firmware.ld: the btram region's initialised part (copied from the flash) and its zeroed part */
extern uint8_t __btram_data_start[], __btram_data_end[], __btram_data_load[], __btram_bss_start[], __btram_bss_end[];
extern uint8_t __btram_heap_start[], __btram_heap_end[];

#define OSC_HZ   24000000u               /* the crystal */
#define BLE_PWR  7u                      /* BR23 BLE TX power level 0-9: 7 = +2.1 dBm (SDK table) */
#define SYS_HZ   48000000u               /* the CPU clock outside the FM radio (RE-NOTES: CLK_CON2 192 MHz / 4) */

/* ------------------------------------------------------------------ state */
#define REP_N 8
#define IN_N  32u                        /* a power of two. Three lines of an update (UPD_AHEAD) are 24 frames */
static struct {
	BT_LeReport_t rep[REP_N];
	uint8_t  rr, rw, rn;
	uint32_t reports, dropped, events;
	uint8_t  addr[6];                    /* our random static address, most significant byte first */
	/* L2CAP frames received on the connection, handled in BTLE_Tick (the main loop) */
	uint8_t  in[IN_N][GATT_MTU + 8];
	uint8_t  in_len[IN_N];
	uint8_t  ir, iw, in_n;
	uint8_t  frag[GATT_MTU + 8];         /* a frame that came in more than one ACL packet */
	uint8_t  frag_len, frag_want;
	/* pairing */
	uint8_t  peer[6], peer_type;         /* the phone's address as on the air (LSB first) */
	uint8_t  ltk_rand[8];
	uint16_t ltk_ediv;
	uint8_t  pool[16];                   /* randomness gathered from the radio's events */
	uint32_t rnd_n;
} R BTRAM_BSS;

static uint8_t s_er[16];                 /* the radio's pairing secret (made once, from its own flash) */
static bool    s_er_ok;
static volatile uint8_t s_ltk_due, s_enc_due, s_sec_due;
static uint8_t s_guard;                  /* this link is for a paired phone: one that isn't has to go */
static uint32_t s_conn_ms;
static uint8_t s_key_at = 4;             /* the next key to hand out, of 4 */
static uint8_t s_irk[16];                /* the identity key: paired phones know the radio by it under any address */
static volatile uint8_t s_upd_due, s_upd_n; /* ask the phone for another connection interval (see rate) */
static bool     s_fast;                  /* much goes over the link */
static uint8_t  s_upd_id;
static uint32_t s_rate_ms, s_busy_ms, s_rate_n;

static uint8_t s_on;                     /* the controller is running */
static uint8_t s_scan, s_adv;            /* what the apps asked for */
static uint8_t s_ser;                    /* the serial link is wanted (BT_Init with a handler) */
static uint8_t s_raw;                    /* an app has links of its own (BT_Raw): 1, or 2 to be found for another */
static uint8_t s_kind;                   /* what is advertised: 0 nothing, 1 the serial link, 2 the app's */
static bool    s_private;                /* the serial link for paired phones only, under changing addresses, without the name */
static uint8_t s_own[6], s_ra[6];        /* advertised now; for the serial link */
static uint8_t s_air[2][6];              /* the addresses of the two, least significant byte first; they change every 15 minutes */
#define AIR_MS (15u * 60000u)
static uint32_t s_air_ms;
static volatile uint8_t s_conn;          /* a phone is connected */
static volatile uint8_t s_quiet;         /* transmitting: advertise nothing while no phone is connected (BT_Quiet) */
static volatile uint8_t s_credits;       /* ACL packets the controller can still take */
static uint16_t s_handle;
static uint32_t s_credit_ms;             /* when the last packet went out without a credit back */
static BT_ReceiveHandler_t s_rx;
/* The connection rate we ask for (1.25 ms units; L2CAP Connection Parameter Update Request): 30-50 ms for the battery, 15 ms (the
 * least an iPhone gives) while much goes over the link. No latency, 4 s timeout. */
#define CONN_MIN 24u
#define CONN_MAX 40u
#define CONN_FAST 12u
#define FAST_FRAMES 8u                   /* frames in half a second that are much; */
#define FAST_MS 5000u                    /* and how long after the last such half second it stays fast */
#define CONN_TIMEOUT 400u
#define CREDITS 6                        /* of config_btctler_le_acl_total_nums (8) */
BtLeStats_t gBtLe;
BtRaw_t gBtRaw;

/* ------------------------------------------------------------------ events from the controller */
static void report(const uint8_t *p, int n)  /* LE Advertising Report, after the subevent byte */
{
	int k = 1, num = n > 0 ? p[0] : 0;

	for (int i = 0; i < num && k + 9 <= n; i++) {
		const uint8_t *e = p + k;        /* event type, address type, address (LSB first), length, data, RSSI */
		uint8_t len = e[8];
		BT_LeReport_t *r;

		if (k + 9 + len + 1 > n)
			break;
		R.reports++;
		if (R.rn >= REP_N) {
			R.dropped++;
		} else {
			r = &R.rep[R.rw];
			r->type = e[0];
			r->addr_type = e[1] & 1u;
			for (int j = 0; j < 6; j++)
				r->addr[j] = e[7 - j];
			r->len = len > BT_ADV_MAX ? BT_ADV_MAX : len;
			for (int j = 0; j < r->len; j++)
				r->data[j] = e[9 + j];
			r->rssi = (int8_t)e[9 + len];
			R.rw = (uint8_t)((R.rw + 1u) % REP_N);
			R.rn++;
		}
		k += 10 + len;
	}
}

/* The library decrypts a received packet with a counter of its own and throws the check of the result away: once the counter is
 * one off, all that comes is rubbish while the link stays up. So the check is made here (the Makefile puts this in place of the
 * library's), and after a wrong one the counters near it are tried. key: in the library's link, the counter is 12 bytes before it
 * (le_hw_upload_data). The packet that is not to be used is filled with FF: no length, no opcode. */
BtMic_t gBtMic;
static const uint8_t *s_mic_key;
static uint32_t s_mic_conn;
static bool     s_mic_seen;              /* this link had a right one: the check is what we think it is */
static uint8_t  s_mic_row;               /* wrong ones in a row */

void __real_ccm_memory_v2(const uint8_t *key, const uint8_t *nonce, const uint8_t *aad, uint32_t aad_len, uint8_t *out, uint32_t len,
                          const uint8_t *in, uint8_t *mic, uint32_t mic_len, uint32_t decrypt);

static bool mic_ok(const uint8_t *a, const uint8_t *b)
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

void __wrap_ccm_memory_v2(const uint8_t *key, uint8_t *nonce, const uint8_t *aad, uint32_t aad_len, uint8_t *out, uint32_t len,
                          const uint8_t *in, uint8_t *mic, uint32_t mic_len, uint32_t decrypt)
{
	static const int8_t TRY[] = { -1, 1, -2, 2, 3, 4, 5, 6, 7, 8, -3, -4 };
	volatile uint32_t *count = (volatile uint32_t *)(uintptr_t)(key - 12);
	uint32_t c;

	__real_ccm_memory_v2(key, nonce, aad, aad_len, out, len, in, mic, mic_len, decrypt);
	if (!decrypt || mic_len != 4u)
		return;
	if (key != s_mic_key || s_mic_conn != gBtLe.conns) {
		s_mic_key = key;
		s_mic_conn = gBtLe.conns;
		s_mic_seen = false;
		s_mic_row = 0;
	}
	if (mic_ok(mic, in + len)) {
		s_mic_seen = true;
		s_mic_row = 0;
		gBtMic.ok++;
		return;
	}
	if (!s_mic_seen)
		return;
	c = nonce[0] | nonce[1] << 8 | nonce[2] << 16 | (uint32_t)nonce[3] << 24;
	for (unsigned i = 0; i < sizeof TRY; i++) {
		uint32_t t = c + (uint32_t)(int32_t)TRY[i];
		if (TRY[i] < 0 && c < (uint32_t)-TRY[i])
			continue;
		for (int k = 0; k < 4; k++)
			nonce[k] = (uint8_t)(t >> 8 * k);
		__real_ccm_memory_v2(key, nonce, aad, aad_len, out, len, in, mic, mic_len, decrypt);
		if (!mic_ok(mic, in + len))
			continue;
		gBtMic.slip = (uint8_t)TRY[i];
		gBtMic.last_slip_ok = gBtMic.ok;
		s_mic_row = 0;
		if (TRY[i] > 0) {                    /* what was lost stays lost; this one is good */
			gBtMic.lost++;
			*count = t + 1u;
			return;
		}
		gBtMic.twice++;
		*count = c;                          /* it came before: it doesn't count */
		for (uint32_t k = 0; k < len; k++)
			out[k] = 0xFF;
		return;
	}
	gBtMic.bad++;
	if (s_mic_row < 255u)
		s_mic_row++;
	for (uint32_t k = 0; k < len; k++)
		out[k] = 0xFF;
}

static void in_push(const uint8_t *f, int n)   /* one whole L2CAP frame: length, channel, payload */
{
	if (R.in_n >= IN_N || n > (int)sizeof R.in[0]) {
		gBtLe.acl_dropped++;
		return;
	}
	for (int i = 0; i < n; i++)
		R.in[R.iw][i] = f[i];
	R.in_len[R.iw] = (uint8_t)n;
	R.iw = (uint8_t)((R.iw + 1u) & (IN_N - 1u));
	R.in_n++;
}

static void acl_in(const uint8_t *p, int size)  /* an HCI ACL packet: handle and flags, length, data */
{
	int len;

	if (size < 4)
		return;
	len = p[2] | p[3] << 8;
	if (len > size - 4)
		return;
	gBtLe.acl_in++;
	p += 4;
	if ((p[-3] & 0x30u) == 0x10u) {      /* a continuation */
		if (!R.frag_want)
			return;
		for (int i = 0; i < len && R.frag_len < sizeof R.frag; i++)
			R.frag[R.frag_len++] = p[i];
		if (R.frag_len >= R.frag_want) {
			in_push(R.frag, R.frag_want);
			R.frag_want = 0;
		}
		return;
	}
	R.frag_want = 0;
	if (len < 4)
		return;
	int want = 4 + (p[0] | p[1] << 8);
	if (len >= want) {
		in_push(p, want);
	} else if (want <= (int)sizeof R.frag) {
		for (int i = 0; i < len; i++)
			R.frag[i] = p[i];
		R.frag_len = (uint8_t)len;
		R.frag_want = (uint8_t)want;
	} else {
		gBtLe.acl_dropped++;
	}
}

/* the host's receive side, called by the controller's transport (h4_controller_interface: type, packet, size) */
static void stir(const uint8_t *p, int n)     /* event bytes and their timing into the random pool */
{
	uint32_t t = SYSTEM_Ms() ^ R.events * 2654435761u;
	for (int i = 0; i < n; i++)
		R.pool[i & 15] = (uint8_t)((R.pool[i & 15] << 1 | R.pool[i & 15] >> 7) ^ p[i]);
	for (int i = 0; i < 4; i++)
		R.pool[(R.events + i) & 15] ^= (uint8_t)(t >> (8 * i));
}

/* random bytes for pairing: AES under the radio's secret of a counter, the time and the pool */
static void random_bytes(uint8_t *out, int n)
{
	uint8_t in[16], o[16];
	while (n > 0) {
		uint32_t t = SYSTEM_Ms();
		R.rnd_n++;
		for (int i = 0; i < 16; i++)
			in[i] = R.pool[i];
		for (int i = 0; i < 4; i++) {
			in[i] ^= (uint8_t)(R.rnd_n >> (8 * i));
			in[4 + i] ^= (uint8_t)(t >> (8 * i));
		}
		SMP_Aes(s_er, in, o);
		for (int i = 0; i < 16; i++)
			R.pool[i] ^= o[(i + 5) & 15];
		for (int i = 0; i < 16 && n > 0; i++, n--)
			*out++ = o[i];
	}
}

/* whether an event is about this connection */
static bool event_of(const uint8_t *p, uint16_t size, uint16_t handle)
{
	unsigned at = p[0] == 0x3E ? (size >= 3 && p[2] == 0x05 ? 3 : 4) : 3;   /* LE: after the subevent, and the status if there is one */

	if (p[0] == 0x3E ? size < 3 || (p[2] != 0x03 && p[2] != 0x05) : p[0] != 0x05 && p[0] != 0x08 && p[0] != 0x30)
		return false;
	return at + 2u <= size && ((p[at] | p[at + 1u] << 8) & 0x0FFF) == handle;
}

#if BT_CLASSIC_ENABLE && DEBUGGING
/* what went between the controller and an app, newest last (read with the cable monitor: gBtTrace, 16 bytes each: the kind (1 command out,
 * 2 ACL out, 3 ACL in, 4 event in), the length, and the first 14 bytes) */
volatile uint8_t gBtTrace[16][16] __attribute__((used));
volatile uint32_t gBtTraceN __attribute__((used));
void bt_trace(uint8_t kind, const uint8_t *p, uint16_t n)
{
	volatile uint8_t *t = gBtTrace[gBtTraceN++ % 16u];

	t[0] = kind;
	t[1] = (uint8_t)n;
	for (unsigned i = 0; i < 14u; i++)
		t[2 + i] = i < n ? p[i] : 0;
}
#define BT_TRACE(k, p, n) bt_trace(k, p, n)
#else
#define BT_TRACE(k, p, n) ((void)0)
#endif

int hci_packet_handler(uint8_t type, const uint8_t *packet, uint16_t size)
{
	R.events++;
	gBtLe.events++;
	stir(packet, size > 16 ? 16 : size);
	if (type == 2 || (type == 4 && size > 1 && packet[0] != 0x3E && packet[0] != 0x13))
		BT_TRACE(type == 2 ? 3 : 4, packet, size);
	if (type == 2) {                     /* ACL data from the phone */
		if (size >= 2 && s_conn && ((packet[0] | packet[1] << 8) & 0x0FFF) == s_handle)
			acl_in(packet, size);
		else if (gBtRaw.acl)
			(void)gBtRaw.acl(packet, size);
		ll_hci_private_free_dma_rx(packet);  /* config_btctler_hci_standard 0: the host gives the buffer back. Without it the
		                                      * controller is out of buffers after 8 packets and every link dies */
		return 0;
	}
	if (type != 4 || size < 2)
		return 0;
	gBtLe.last_event = packet[0];
	if (packet[0] != 0x13 && !(packet[0] == 0x3E && size >= 3 && packet[2] == 0x02)) {
		uint8_t *l = gBtLe.log[gBtLe.log_n++ & 7u];
		l[0] = (uint8_t)size;
		for (int i = 0; i < 11; i++)
			l[1 + i] = i < size ? packet[i] : 0;
	}
	if (packet[0] == 0x3E && size >= 14 && packet[2] == 0x01 && !packet[3] && packet[6]) {   /* somebody connected to what was advertised */
		uint8_t k = s_kind;
		s_kind = 0;
		if (k == 2)
			s_raw = 1;                   /* until the app asks again */
		if (gBtRaw.evt && k != 1) {
			(void)gBtRaw.evt(packet, size);
			return 0;
		}
	} else if (gBtRaw.evt && (packet[0] == 0x13 || !s_conn || !event_of(packet, size, s_handle)) && gBtRaw.evt(packet, size)
	           && packet[0] != 0x13)
		return 0;                        /* an app's own links */
	switch (packet[0]) {
	case 0x3E:                           /* LE Meta */
		if (size < 3)
			break;
		gBtLe.last_sub = packet[2];
		if (packet[2] == 0x02)               /* LE Advertising Report */
			report(packet + 3, size - 3);
		else if (packet[2] == 0x03 && size >= 8 && packet[3] == 0 && !s_fast && (unsigned)(packet[6] | packet[7] << 8) < CONN_MIN)
			s_upd_due = 1;                   /* LE Connection Update Complete, faster than we asked: again */
		else if (packet[2] == 0x01 && size >= 6 && packet[3] == 0) {   /* LE Connection Complete, success */
			s_handle = (uint16_t)((packet[4] | packet[5] << 8) & 0x0FFFu);
			s_credits = CREDITS;
			R.ir = R.iw = R.in_n = 0;
			R.frag_want = 0;
			GATT_Reset(gRadioName, s_rx);
			GATT_Secure(BT_PAIRED_ONLY || s_private, false);
			if (size >= 14) {
				R.peer_type = packet[7] & 1u;
				for (int i = 0; i < 6; i++)
					R.peer[i] = packet[8 + i];
			}
			{
				uint8_t id[6];
				for (int i = 0; i < 6; i++)
					id[i] = R.addr[5 - i];
				SMP_Reset(R.peer, R.peer_type, s_ra, 1, s_er, random_bytes);
				SMP_Identity(s_irk, id);
				SMP_NeedKey(s_private);
			}
			s_ltk_due = s_enc_due = 0;
			s_sec_due = s_guard = s_private;
			s_conn_ms = SYSTEM_Ms();
			s_upd_due = 1;
			s_upd_n = 0;
			s_fast = false;
			s_rate_ms = s_conn_ms;
			s_rate_n = gBtLe.acl_in + gBtLe.acl_out;
			s_conn = 1;
			gBtLe.conns++;
		} else if (packet[2] == 0x05 && size >= 15) {   /* LE Long Term Key Request: answered in BTLE_Tick */
			for (int i = 0; i < 8; i++)
				R.ltk_rand[i] = packet[5 + i];
			R.ltk_ediv = (uint16_t)(packet[13] | packet[14] << 8);
			s_ltk_due = 1;
		}
		break;
	case 0x08:                           /* Encryption Change */
		if (size >= 6 && packet[2] == 0 && packet[5])
			s_enc_due = 1;
		break;
	case 0x30:                           /* Encryption Key Refresh Complete */
		if (size >= 5 && packet[2] == 0)
			s_enc_due = 1;
		break;
	case 0x05:                           /* Disconnection Complete */
		if (size >= 6)
			gBtMic.reason = packet[5];
		if (size >= 6 && packet[2] == 0 && s_conn) {
			s_conn = 0;
		}
		break;
	case 0x13:                           /* Number Of Completed Packets: credits back */
		for (int i = 0, n = size >= 3 ? packet[2] : 0; i < n && 3 + 4 * i + 4 <= size; i++) {
			const uint8_t *e = packet + 3 + 4 * i;
			if (((e[0] | e[1] << 8) & 0x0FFFu) == s_handle) {
				int c = s_credits + (e[2] | e[3] << 8);
				s_credits = (uint8_t)(c > CREDITS ? CREDITS : c);
			}
		}
		break;
	}
	return 0;
}

/* one L2CAP frame to the phone; false: no room in the controller now */
static bool l2cap_send(uint16_t cid, const uint8_t *data, int len)
{
	uint8_t pkt[4 + GATT_MTU + 4];

	if (len > GATT_MTU + 4)
		return false;
	pkt[0] = (uint8_t)len;
	pkt[1] = (uint8_t)(len >> 8);
	pkt[2] = (uint8_t)cid;
	pkt[3] = (uint8_t)(cid >> 8);
	for (int i = 0; i < len; i++)
		pkt[4 + i] = data[i];
	return BT_AclSend(pkt, (uint16_t)(4 + len), true) > 0;
}

int BT_AclSend(const uint8_t *data, uint16_t len, bool first)
{
	static uint8_t pkt[4 + 4 + GATT_MTU + 4];

	if (!s_conn || len > GATT_MTU + 8u)
		return -1;
	if (!len)
		return 1;
	if (!s_credits) {
		/* credits come back with Number Of Completed Packets; if they stop coming, don't hang for ever */
		if ((uint32_t)(SYSTEM_Ms() - s_credit_ms) < 1000u)
			return 0;
		s_credits = 1;
	}
	pkt[0] = (uint8_t)s_handle;
	pkt[1] = (uint8_t)(s_handle >> 8 | (first ? 0 : 0x10u));   /* flags 00: first packet, not flushable; 01: goes on */
	pkt[2] = (uint8_t)len;
	pkt[3] = 0;
	for (unsigned i = 0; i < len; i++)
		pkt[4 + i] = data[i];
	s_credits--;
	s_credit_ms = SYSTEM_Ms();
	le_hci_send_acl_packet(pkt, (uint16_t)(4 + len));
	gBtLe.acl_out++;
	return 1;
}

static void serve(void)                  /* the frames received: through the GATT server, answers back */
{
	uint8_t out[GATT_MTU + 4];
	static bool busy;                    /* a receive handler that sends runs this again: its own frame is still first */
	uint16_t cid;

	while (R.in_n && !busy) {
		const uint8_t *f = R.in[R.ir];
		int len = R.in_len[R.ir] - 4, n;

		if (!s_credits && (uint32_t)(SYSTEM_Ms() - s_credit_ms) < 1000u)
			return;                      /* keep it until the answer can go */
		cid = (uint16_t)(f[2] | f[3] << 8);
		busy = true;
		if (cid == L2CAP_CID_SMP)
			n = SMP_Input(f + 4, len, out);  /* pairing (bt/smp.c) */
		else
			n = GATT_Input(cid, f + 4, len, out, &cid);
		busy = false;
		if (!R.in_n)                         /* a new link in the meantime */
			return;
		R.ir = (uint8_t)((R.ir + 1u) & (IN_N - 1u));
		R.in_n--;
		if (n > 0)
			l2cap_send(cid, out, n);
	}
}

/* ------------------------------------------------------------------ start and stop */
/* A resident app's RAM is the top of the Bluetooth heap, only while such an app is loaded (module/loader.c): the rest of
 * the time the heap has all of it. */
static bool s_res;
#if BT_CLASSIC_ENABLE
static bool s_bredr;                     /* the classic part has been started in this run of the controller */
#endif

static void ram_setup(void)
{
	for (uint8_t *p = __btram_bss_start; p < __btram_bss_end; p++)
		*p = 0;
#if BT_CLASSIC_ENABLE
	BTCTL_Reset();
#endif
	for (uint8_t *d = __btram_data_start, *s = __btram_data_load; d < __btram_data_end; )
		*d++ = *s++;
}


/* The pairing secret ER: AES-CBC-MAC of this radio's own BTIF block and calibration bytes under a fixed key. They
 * differ between radios and can't be read over the air; nothing is written. The same every start, so a paired
 * phone's key is made again (bt/smp.h). */
static void make_er(void)
{
	static const uint8_t K[16] = { 'O', 'P', 'E', 'N', '-', 'U', 'V', '5', 'R', '-', 'P', 'A', 'I', 'R', 0, 1 };
	uint8_t blk[16];

	for (int i = 0; i < 16; i++)
		s_er[i] = 0;
	for (uint32_t a = 0; a < 512u; a += 16u) {   /* BTIF (0xFE000), 512 bytes */
		FLASH_Read(0xFE000u + a, blk, 16);
		for (int i = 0; i < 16; i++)
			blk[i] ^= s_er[i];
		SMP_Aes(K, blk, s_er);
	}
	for (uint16_t a = 0; a < 256u; a += 16u) {    /* calibration */
		for (int i = 0; i < 16; i++)
			blk[i] = (uint8_t)(CALIB_Byte((uint16_t)(a + i)) ^ s_er[i]);
		SMP_Aes(K, blk, s_er);
	}
	{
		static const uint8_t I[16] = { 'O', 'P', 'E', 'N', '-', 'U', 'V', '5', 'R', '-', 'I', 'R', 'K', 0, 0, 1 };
		SMP_Aes(s_er, I, s_irk);
	}
	s_er_ok = true;
}

/* A random static address (top two bits 11), the same every start and this radio's own: from the pairing secret, so
 * from its BTIF block and calibration. Before 1.0.15 it came from a register that is the same on every radio, so two
 * radios had one address and a phone showed the first one's name for the second (Sean, 2026-12-03). */
static void make_address(void)
{
	static const uint8_t A[16] = { 'O', 'P', 'E', 'N', '-', 'U', 'V', '5', 'R', '-', 'A', 'D', 'D', 'R', 0, 1 };
	uint8_t o[16];

	SMP_Aes(s_er, A, o);
	for (int i = 0; i < 6; i++)
		R.addr[i] = o[i];
	R.addr[0] |= 0xC0u;
}

static bool start(void)
{
	static const uint8_t ALL[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F };
	static const uint8_t LE_ALL[8] = { 0x1F, 0, 0, 0, 0, 0, 0, 0 };
	uint8_t lsb[6];

	if (s_on)
		return true;
	gBtLe.step = 1;
	ram_setup();
	{
		uint32_t end = (uint32_t)(uintptr_t)__btram_heap_end;
		if (s_res)
			end = MAP_RES_RAM;
#if BT_CLASSIC_ENABLE
		s_bredr = false;
#endif
		FMGLUE_BtHeap(true, __btram_heap_start, end - (uint32_t)(uintptr_t)__btram_heap_start);
	}
	BTGLUE_QueueReset();
	BTGLUE_TimersReset(SYSTEM_Ms());
	if (!s_er_ok)
		make_er();
	make_address();                      /* from the secret: after it */

	/* the radio block's clocks and supply, as stock's Bluetooth start-up (sub_01E0173E) and our FM start set them:
	 * CLK_CON1 bits 14-15 (Bluetooth clock: PLL 48 MHz), 18-19 (radio ADC: PLL 96 MHz), 20-21 clear; VDC13 1.40 V */
	REG32(0x001E0010u) &= ~(3u << 14 | 3u << 18 | 3u << 20);
	P33_Write(6, (uint8_t)((P33_Read(6) & ~7u) | 7u));

	gBtLe.step = 2;
#if APP_FM_ENABLE
	(void)FMRX_BeepPrepare();            /* it starts at 48 MHz only; asleep it was closed */
	/* The fast clock, as for the FM radio. At 48 MHz (code fetched from the flash at the same rate) a phone's connection
	 * never got going: the controller took it (LE Connection Complete) and dropped it as "failed to be established"
	 * (0x3E), and no scan response was seen, both answers the radio must send 150 us after a phone's packet (Sean's
	 * radio, 2026-11-27). Test build: whether the fast clock lets the controller's interrupt make that. */
	FMRX_ClockFast();
	bt_pll_para(OSC_HZ, FMRX_SysMHz() * 1000000u, 0, 0);
#else
	bt_pll_para(OSC_HZ, SYS_HZ, 0, 0);
#endif
	bt_max_pwr_set(7, 5, 8, BLE_PWR);
	/* an app with links of its own connects to others too (LE_INIT, LE_MASTER), and may come at any time */
	config_btctler_le_roles = 0x1F;
	config_btctler_le_hw_nums = 4;
	gBtLe.step = 3;
	btctrler_task_init(hci_transport_h4_controller_instance(), 0);  /* records the transport; no task is made */
	gBtLe.step = 4;
	IRQ_Init();                          /* a clean table: the controller asks for its own (38 receive, 39 events) */
	hci_controller_init();               /* RF, analog, link layer: what the SDK's controller task does first */
	IRQ_GlobalOn();
	gBtLe.step = 5;
	dev_hci_set_event_mask(ALL);
	ll_hci_set_event_mask(LE_ALL);
	random_bytes(lsb, 6);                /* BEACON's, the scanner's, and an app's that connects to others: another one each time */
	lsb[5] |= 0xC0u;
	le_controller_set_mac(lsb);
	s_air_ms = SYSTEM_Ms() - AIR_MS;
	s_kind = 0;
	s_on = 1;
	gBtLe.step = 6;
	gBtLe.starts++;
	return true;
}

static void stop(void)
{
	if (!s_on)
		return;
	gBtLe.step = 20;
	ll_hci_scan_enable(0, 0);
	ll_hci_adv_enable(0);
	if (s_conn)
		ll_hci_disconnect(s_handle, 0x13);
	s_conn = 0;
	BTLE_Tick();                         /* let the controller take the commands */
	hci_controller_destory();
	IRQ_Free(38);
	IRQ_Free(39);
#if APP_FM_ENABLE
	FMRX_ClockBack();
#endif
	s_on = s_kind = 0;
	FMGLUE_BtHeap(false, 0, 0);
	gBtLe.step = 0;
}

static void stop_if_idle(void)
{
	if (!s_scan && !s_adv && !s_ser && !s_raw)
		stop();
}

#if BT_CLASSIC_ENABLE
#endif
/* the controller's messages and what it has to say */
static void pump(void)
{
	int msg[14];

	for (int n = 0; n < 16 && os_taskq_pend(0, msg, 14) == 13; n++) {
		gBtLe.msgs++;
		switch (msg[0]) {
		case MSG_LL_EVENT:      ll_event_handler(msg + 1); break;
		case MSG_HCI_CMD_TO_LL: ll_hci_cmd_handler(msg + 1); break;
#if BT_CLASSIC_ENABLE
#endif
		default:                gBtLe.msgs_other++; break;
		}
		hci_controller_run_loop();
	}
	hci_controller_run_loop();
#if BT_CLASSIC_ENABLE
#endif
}

/* Connectable advertising: 1 for the serial link, 2 an app's own. Addresses are random and change every 15 minutes. The serial link's
 * can be resolved by paired phones (they got the identity key); without that it says nothing about which radio this is, nor the
 * name. Except in pairing mode and in BT SERIAL and BT CHIRP: there the radio has its name and its own address. With both wanted they take turns, so who connects is known by what was advertised. */
static void air_new(void)
{
	uint8_t in[16] = { 0 }, k[16], o[16];

	random_bytes(s_air[0], 6);
	random_bytes(s_air[1], 6);
	s_air[1][5] &= 0x3F;                     /* non-resolvable */
	s_air[0][5] = (uint8_t)((s_air[0][5] & 0x3Fu) | 0x40u);
	for (int i = 0; i < 3; i++)              /* hash = e(IRK, prand) mod 2^24; both the other way round (smp.c e_le) */
		in[13 + i] = s_air[0][5 - i];
	for (int i = 0; i < 16; i++)
		k[i] = s_irk[15 - i];
	SMP_Aes(k, in, o);
	for (int i = 0; i < 3; i++)
		s_air[0][i] = o[15 - i];
}

static void adv_set(uint8_t kind)
{
	static uint8_t ADV[5u + NAME_LEN];
	static const uint8_t RSP[] = { 17, 0x07, 0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5,
	                               0x01, 0x00, 0x40, 0x6E };
	uint8_t n = 3;
	bool named = !s_private || SMP_Pairable();

	ADV[0] = 2;
	ADV[1] = 0x01;
	ADV[2] = 0x06;
	if (named) {                             /* the name only where it is meant to be found */
		for (n = 5; n < 5u + NAME_LEN && gRadioName[n - 5u]; n++)
			ADV[n] = (uint8_t)gRadioName[n - 5u];
		ADV[3] = (uint8_t)(n - 4u);
		ADV[4] = 0x09;
	}
	uint32_t own_type = 1u;                  /* random */

	for (int i = 0; i < 6; i++)              /* to be found: the radio's own, which is what the phone keeps */
		s_own[i] = kind == 2 ? s_air[1][i] : named ? R.addr[5 - i] : s_air[0][i];
	/* An app's advertising (gBtRaw.addr, bt.h): 0 keeps the non-resolvable private address above, which some
	 * centrals never report (Garmin Connect IQ watches, SA0RUN 2026-12-17: only BT_LeAdvStart's public-type
	 * beacon was listed). 1: a static random address of this radio's own, different from the serial link's
	 * (top bits 11 from R.addr). 2: the controller's own address as public, as BEACON uses (new each start). */
	if (kind == 2 && gBtRaw.addr == 1u) {
		for (int i = 0; i < 6; i++)
			s_own[i] = R.addr[5 - i];
		s_own[0] ^= 0x5Au;
	} else if (kind == 2 && gBtRaw.addr == 2u)
		own_type = 0u;                       /* public */
	le_controller_set_random_mac(s_own);
	if (kind == 1)
		for (int i = 0; i < 6; i++)
			s_ra[i] = s_own[i];
	/* ADV_IND (0): connectable and scannable, all three channels; every 100 ms: at 500 ms a PC's reconnects got stuck.
	 * The type argument is the advertising type plus the own address type << 8 (0x100: random, as before). */
	ll_hci_adv_set_params(160, 160, own_type << 8, 0, (const uint8_t *)"\0\0\0\0\0\0", 7, 0);
	ll_hci_adv_set_data(kind == 2 ? gBtRaw.adv_len : n, kind == 2 ? gBtRaw.adv : ADV);
	ll_hci_adv_scan_response_set_data(kind == 2 ? 0 : sizeof RSP, RSP);
	ll_hci_adv_enable(1);
}

static void adv_tick(void)
{
	uint32_t now = SYSTEM_Ms();
	uint8_t want = (uint8_t)((s_ser && !s_conn ? 1u : 0) | (s_raw == 2 && gBtRaw.adv ? 2u : 0));
	static bool named;

	if (s_adv)                               /* a beacon has it */
		return;
	if (s_quiet && !s_conn)
		want = 0;                            /* the advertising bursts are heard in the transmitted audio (Sean, 2026-12-09) */
	if (want == 3)
		want = (uint8_t)(1u + (now >> 11 & 1u));
	if (now - s_air_ms >= AIR_MS) {
		s_air_ms = now;
		air_new();
		named = !named;                      /* set again */
	}
	if (want == s_kind && named == SMP_Pairable())
		return;
	if (s_kind) {
		ll_hci_adv_enable(0);
		for (int i = 0; i < 4; i++)          /* somebody who connected just now is told of first, with what was advertised */
			pump();
		if (!s_kind)
			return;
	}
	s_kind = 0;
	named = SMP_Pairable();
	if (want) {
		adv_set(want);
		s_kind = want;
	}
}

/* a fast connection while much goes over the link, a slow one again after it */
static void rate(void)
{
	uint32_t now = SYSTEM_Ms(), n = gBtLe.acl_in + gBtLe.acl_out;
	bool fast = s_fast;

	if (now - s_rate_ms < 500u)
		return;
	s_rate_ms = now;
	if (n - s_rate_n >= FAST_FRAMES) {
		s_busy_ms = now;
		fast = true;
	} else if (now - s_busy_ms > FAST_MS)
		fast = false;
	s_rate_n = n;
	if (fast != s_fast) {
		s_fast = fast;
		s_upd_n = 0;
		s_upd_due = 1;
	}
}

/* ------------------------------------------------------------------ the main loop's part */
static int  (*s_cl_send)(const uint8_t *, uint16_t) __attribute__((section(".btram.bss")));
static void (*s_cl_tick)(void) __attribute__((section(".btram.bss")));

void BTLE_Tick(void)
{
	if (!s_on)
		return;
	BTGLUE_TimersRun(SYSTEM_Ms());
#if BT_CLASSIC_ENABLE
	BTCTL_Tick(SYSTEM_Ms());
#endif
	pump();
	if (s_cl_tick)
		s_cl_tick();
	if (s_conn && s_ltk_due) {           /* the key for this link: the pairing's, or a paired phone's */
		uint8_t ltk[16];
		s_ltk_due = 0;
		if (SMP_LongTermKey(R.ltk_rand, R.ltk_ediv, ltk))
			ll_hci_long_term_key_request_reply(s_handle, ltk);
		else
			ll_hci_long_term_key_request_nagative_reply(s_handle);
	}
	if (s_conn && s_sec_due) {           /* asks the phone to encrypt: with the key it has, or it pairs */
		static const uint8_t REQ[2] = { 0x0B, 0x05 };
		if (l2cap_send(L2CAP_CID_SMP, REQ, sizeof REQ))
			s_sec_due = 0;
	}
	if (s_conn && s_guard && SMP_IsEncrypted())
		s_guard = 0;
	if (s_conn && s_guard && SYSTEM_Ms() - s_conn_ms > (SMP_Pairable() ? 120000u : 20000u)) {
		s_guard = 0;
		ll_hci_disconnect(s_handle, 0x13);
	}
	if (s_conn && s_enc_due) {           /* encrypted: hand out our keys if a pairing asked for them */
		s_enc_due = 0;
		s_sec_due = 0;
		SMP_Encrypted();
		GATT_Secure(BT_PAIRED_ONLY || s_private, true);
		s_key_at = 0;
	}
	if (s_conn && SMP_IsEncrypted() && s_key_at < 4) {
		uint8_t k[SMP_MAX];
		int n = SMP_Key(s_key_at, k);
		if (!n || l2cap_send(L2CAP_CID_SMP, k, n))
			s_key_at++;
	}
	if (s_conn && s_mic_row >= 4u) {     /* out of step for good: a new link, as the standard says */
		s_mic_row = 0;
		ll_hci_disconnect(s_handle, 0x13);
	}
	if (s_conn)
		rate();
	if (s_conn && s_upd_due && s_upd_n < 3u) {
		uint8_t r[12] = { 0x12, 0, 8, 0, CONN_MIN, 0, CONN_MAX, 0, 0, 0, (uint8_t)CONN_TIMEOUT, CONN_TIMEOUT >> 8 };
		if (s_fast)
			r[4] = r[6] = CONN_FAST;
		s_upd_id = (uint8_t)((s_upd_id + 1u) & 0x3Fu);
		r[1] = (uint8_t)(0x40u + s_upd_id);  /* identifier */
		if (l2cap_send(L2CAP_CID_SIG, r, sizeof r)) {
			s_upd_due = 0;
			s_upd_n++;
		}
	}
	if (s_conn)
		serve();
	adv_tick();
}

/* ------------------------------------------------------------------ pairing (bt/bt.h) */
void BT_SetPairable(bool on) { SMP_SetPairable(on); }
void BT_Quiet(bool on) { s_quiet = on; }
bool BT_Pairable(void) { return SMP_Pairable(); }

BT_PairState_t BT_PairState(void)
{
	if (!s_conn)
		return BT_PAIR_NONE;
	switch (SMP_State()) {
	case SMP_PAIRING: return BT_PAIR_PAIRING;
	case SMP_PAIRED:  return SMP_IsEncrypted() ? BT_PAIR_PAIRED : BT_PAIR_PAIRING;
	case SMP_FAILED:  return BT_PAIR_FAILED;
	default:          return BT_PAIR_NONE;
	}
}

int32_t BT_Passkey(void) { return s_conn ? SMP_Passkey() : -1; }

/* ------------------------------------------------------------------ bt/bt.h */
uint8_t     BT_Caps(void) { return BT_CAP_LE_SCAN | BT_CAP_LE_ADV | BT_CAP_LE_DATA | (BT_CLASSIC_ENABLE ? BT_CAP_CLASSIC : 0); }
const char *BT_Backend(void) { return "JL BLE"; }

/* Classic Bluetooth for apps (BT_CAP_CLASSIC). The link layer and the link manager are our own (bt_ctl.c, docs/BT-BASEBAND.md) on the
 * hardware layer of JieLi's controller library. BT_HciSend takes the standard HCI packet an app builds and makes the matching call; events and
 * ACL data go to the app through gBtRaw. This controller does not answer a command with a Command Complete, so one is made up here for the
 * app's state machine (and one Number of Completed Packets for each ACL packet it took).
 * Tried on a radio with a PC (docs/BLUETOOTH-CLASSIC.md). */
#if BT_CLASSIC_ENABLE
static uint32_t s_cod;
#define CLASSIC_ACL_MTU  339u            /* what the app is told a buffer takes (the biggest DH5 payload) and how many buffers: made up */
#define CLASSIC_ACL_NUM  4u

/* what our own classic controller (bt_ctl.c) gives the app's host */
void BTCTL_HostEvent(const uint8_t *evt, uint16_t n)
{
	if (gBtRaw.evt)
		(void)gBtRaw.evt(evt, n);
}

void BTCTL_Random(uint8_t *out, int n);
void BTCTL_Random(uint8_t *out, int n) { random_bytes(out, n); }

void BTCTL_HostAcl(const uint8_t *pkt, uint16_t n)
{
	if (gBtRaw.acl)
		(void)gBtRaw.acl(pkt, n);
}

static void synth_event(uint8_t code, const uint8_t *p, uint8_t n)
{
	uint8_t b[16];

	if (!gBtRaw.evt || n > sizeof b - 2u)
		return;
	b[0] = code;
	b[1] = n;
	for (uint8_t i = 0; i < n; i++)
		b[2 + i] = p[i];
	(void)gBtRaw.evt(b, (uint16_t)(2u + n));
}

static void synth_complete(uint16_t op, const uint8_t *ret, uint8_t n)
{
	uint8_t b[12] = { 1, (uint8_t)op, (uint8_t)(op >> 8), 0 };

	for (uint8_t i = 0; i < n && 4u + i < sizeof b; i++)
		b[3 + i] = ret[i];
	synth_event(0x0E, b, (uint8_t)(n ? 3u + n : 4u));
}

static int classic_cmd(const uint8_t *p, uint16_t len)
{
	uint16_t op;
	uint8_t a[6], plen;
	const uint8_t *v = p + 3;

	if (len < 3u)
		return -1;
	op = (uint16_t)(p[0] | p[1] << 8);
	plen = p[2];
	BTCTL_CmdTrace(op);
	if (!s_bredr) {                      /* only when an app asks for classic: the SDK's start of that part */
		extern void btctrler_task_init_bredr(void);

		s_bredr = true;
		btctrler_task_init_bredr();
	}
	if ((uint16_t)(3u + plen) > len)
		return -1;
	for (uint8_t i = 0; i < 6u && i < plen; i++)
		a[i] = v[i];                     /* the address, for the commands that start with one */
	switch (op) {
	case 0x0C03:                         /* reset: the controller stays as it is (it carries BLE too) */
	case 0x0C01:                         /* event mask: all events come */
		break;
	case 0x1005: {                       /* read buffer size */
		const uint8_t r[8] = { 0, (uint8_t)CLASSIC_ACL_MTU, (uint8_t)(CLASSIC_ACL_MTU >> 8), 0, CLASSIC_ACL_NUM, 0, 0, 0 };
		synth_complete(op, r, 8);
		return 0;
	}
	case 0x0C1A:  if (plen < 1u) return -1;
	              {
	              	uint8_t ba[6];

	              	for (int i = 0; i < 6; i++)
	              		ba[i] = R.addr[5 - i];          /* this radio's own address, the same every start (least significant byte first) */
	              	BTCTL_Start(ba, s_cod);
	              }
	              BTCTL_ScanEnable(v[0]);
	              break;
	case 0x0C24:  if (plen < 3u) return -1; s_cod = (uint32_t)v[0] | (uint32_t)v[1] << 8 | (uint32_t)v[2] << 16; break;
	case 0x0C13:  if (plen < 248u) return -1; BTCTL_SetName((const char *)v); break;   /* 248 bytes, ends with a zero */
	case 0x0C56:  if (plen < 1u) return -1; BTCTL_SspMode(v[0]); break;   /* secure simple pairing on or off */
	case 0x042B:  if (plen < 9u) return -1; BTCTL_IoCapReply(v[6], v[7], v[8]); break;
	case 0x0434:  if (plen < 7u) return -1; BTCTL_IoCapNeg(v[6]); break;
	case 0x042C:  if (plen < 6u) return -1; BTCTL_Confirm(true); break;
	case 0x042D:  if (plen < 6u) return -1; BTCTL_Confirm(false); break;
	case 0x0409:  if (plen < 7u) return -1; BTCTL_Accept(); break;
	case 0x040A:  if (plen < 7u) return -1; BTCTL_Reject(v[6]); break;
	case 0x040C:  if (plen < 6u) return -1; BTCTL_KeyNeg(); break;
	case 0x0401:  if (plen < 5u) return -1; if (BTCTL_Inquiry(v[3], v[4]) < 0) return -3; break;   /* Inquiry: the general code only */
	case 0x0402:  BTCTL_InquiryCancel(); break;
	case 0x0405:  if (plen < 13u) return -1; if (BTCTL_Page(v, 0) < 0) return -3; break;   /* Create Connection: address, packet types, scan modes, clock offset */
	case 0x040B:  if (plen < 22u) return -1; BTCTL_KeyReply(v + 6); break;
	case 0x040E:  if (plen < 6u) return -1; BTCTL_PinNeg(); break;
	case 0x040D:  if (plen < 23u || v[6] > 16u) return -1; BTCTL_PinReply(v[6], v + 7); break;
	case 0x0411:  if (plen < 2u) return -1; BTCTL_AuthRequested(); break;
	case 0x0413:  if (plen < 3u) return -1; BTCTL_SetEncryption(v[2]); break;
	case 0x0406:  if (plen < 3u) return -1; BTCTL_Disconnect(v[2]); break;
	default:
		return -1;                       /* e.g. the IO capability negative reply (0x0434): this controller has no call for it */
	}
	synth_complete(op, 0, 0);
	return 0;
}

int BT_HciSend(uint8_t type, const uint8_t *packet, uint16_t len)
{
	if (!s_on || !packet || !len)
		return -1;
	BT_TRACE(type == 2u ? 2 : 1, packet, len);
	if (type == 1u)
		return classic_cmd(packet, len);
	if (type == 2u && len >= 4u) {
		uint8_t n[5];

		if (BTCTL_AclOut(packet, len) < 0)
			return -1;
		n[0] = 1;                        /* one packet taken: its buffer is the controller's, and it says no when it has none */
		n[1] = packet[0]; n[2] = (uint8_t)(packet[1] & 0x0Fu);
		n[3] = 1; n[4] = 0;
		synth_event(0x13, n, 5);
		return 0;
	}
	return -1;
}
#else
int BT_HciSend(uint8_t type, const uint8_t *packet, uint16_t len)
{
	(void)type; (void)packet; (void)len;
	return -1;
}
#endif

bool BT_GetAddress(uint8_t addr[6])
{
	if (!s_on)
		return false;
	for (int i = 0; i < 6; i++)
		addr[i] = R.addr[i];
	return true;
}

/* ------------------------------------------------------------------ the serial link (Nordic UART Service) */
bool BT_IsAvailable(void) { return true; }

void BT_Init(BT_ReceiveHandler_t on_receive)
{
	if (gBtRaw.adv && !gBtRaw.ver) {     /* BITCHAT before 2.5 */
		BT_Raw(on_receive != 0);
		return;
	}
	s_rx = on_receive;
	if (on_receive) {
		if (s_ser || !start())
			return;
		s_ser = 1;
		s_conn = 0;
		BTLE_Tick();
		return;
	}
	if (!s_ser)
		return;
	s_ser = 0;
	if (s_on) {
		if (s_conn) {
			ll_hci_disconnect(s_handle, 0x13);   /* remote user terminated connection */
			BTLE_Tick();
		}
		s_conn = 0;
		BTLE_Tick();
	}
	stop_if_idle();
}

/* an app's own links (gBtRaw): to be found by others, until one connects; off: all done, gBtRaw.evt is 0 already */
/* before a resident app's variables are set up: the controller, if running with them in its heap, starts anew */
void BTLE_Reserve(void)
{
	if (s_res)
		return;
	s_res = true;
	if (s_on) {
		stop();
		BTLE_Tick();
	}
}

bool BT_Raw(bool on)
{
	if (on && !start())
		return false;
	s_raw = on ? 2 : 0;
#if BT_CLASSIC_ENABLE
	if (!on && s_on)
		BTCTL_Stop();                /* Bluetooth itself may stay on (the serial link): the app's classic link must not */
#endif
	BTLE_Tick();
	if (!on)
		stop_if_idle();
	return true;
}

/* the serial link for paired phones only: who isn't can't use it, and the radio doesn't say who it is */
void BT_Private(bool on)
{
	if (s_private != on && s_kind == 1)
		s_air_ms = SYSTEM_Ms() - AIR_MS;     /* advertise anew */
	s_private = on;
}

bool BT_IsConnected(void) { return s_conn && GATT_NotifyOn(); }

void BT_ClassicLink(int (*send)(const uint8_t *, uint16_t), void (*tick)(void))
{
#if BT_CLASSIC_ENABLE
	if (!send && !tick)
		s_res = false;                   /* the app is done: the heap has its top back at the next start */
#endif
	s_cl_send = send;
	s_cl_tick = tick;
}

/* Sends in notifications of up to 20 bytes. Waits (running the controller) while its buffers are full, up to 2 s. */
int BT_Send(const uint8_t *data, uint16_t len)
{
	uint8_t att[GATT_MTU];
	uint32_t t0 = SYSTEM_Ms();

	if (s_cl_send)
		return s_cl_send(data, len);
	while (len) {
		int k = len > GATT_CHUNK ? GATT_CHUNK : len;
		if (!s_conn || !GATT_NotifyOn())
			return -1;
		int n = GATT_Notify(data, k, att);
		while (!l2cap_send(L2CAP_CID_ATT, att, n)) {
			if (!s_conn || (uint32_t)(SYSTEM_Ms() - t0) > 2000u)
				return -1;
			BTLE_Tick();
		}
		data += k;
		len = (uint16_t)(len - k);
		BTLE_Tick();
	}
	return 0;
}

/* one notification, if the controller has room for it now */
int BT_SendStart(const uint8_t *data, uint16_t len)
{
	uint8_t att[GATT_MTU];
	int k = len > GATT_CHUNK ? GATT_CHUNK : len;

	if (!s_conn || !GATT_NotifyOn())
		return -1;
	return k && l2cap_send(L2CAP_CID_ATT, att, GATT_Notify(data, k, att)) ? k : 0;
}

bool BT_LeScanStart(bool active)
{
	if (!start())
		return false;
	R.rr = R.rw = R.rn = 0;
	/* interval 100 ms, window 50 ms (0.625 ms units); active: scan requests for the scan responses (names) */
	ll_hci_scan_set_params(active ? 1u : 0u, 160u, 80u);
	ll_hci_scan_enable(1, 0);
	s_scan = 1;
	BTLE_Tick();
	return true;
}

void BT_LeScanStop(void)
{
	if (!s_scan)
		return;
	s_scan = 0;
	if (s_on) {
		ll_hci_scan_enable(0, 0);
		BTLE_Tick();
	}
	stop_if_idle();
}

bool BT_LePoll(BT_LeReport_t *out)
{
	uint32_t w;

	BTLE_Tick();
	if (!s_on)
		return false;
	w = BTGLUE_IrqSave();
	if (!R.rn) {
		BTGLUE_IrqRestore(w);
		return false;
	}
	*out = R.rep[R.rr];
	R.rr = (uint8_t)((R.rr + 1u) % REP_N);
	R.rn--;
	BTGLUE_IrqRestore(w);
	return true;
}

bool BT_LeAdvStart(const uint8_t *data, uint8_t len, uint16_t interval_ms)
{
	uint16_t ivl;

	if (len > BT_ADV_MAX || interval_ms < 20u || interval_ms > 10240u)
		return false;
	if (!start())
		return false;
	ivl = (uint16_t)((uint32_t)interval_ms * 8u / 5u);   /* 0.625 ms units */
	ll_hci_adv_enable(0);
	s_kind = 0;
	/* ADV_NONCONN_IND (3), own address public, all three channels, no filter */
	ll_hci_adv_set_params(ivl, ivl, 3, 0, (const uint8_t *)"\0\0\0\0\0\0", 7, 0);
	ll_hci_adv_set_data(len, data);
	ll_hci_adv_enable(1);
	s_adv = 1;
	BTLE_Tick();
	return true;
}

void BT_LeAdvStop(void)
{
	if (!s_adv)
		return;
	s_adv = 0;
	if (s_on) {
		ll_hci_adv_enable(0);
		BTLE_Tick();
	}
	stop_if_idle();
}

bool BTLE_IsOn(void) { return s_on; }
uint32_t BTLE_Reports(void) { return R.reports; }
