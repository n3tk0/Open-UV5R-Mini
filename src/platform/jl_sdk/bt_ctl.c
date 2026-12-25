/* Open-UV5R-Mini: our own small classic Bluetooth controller on the AC695N baseband (docs/BT-BASEBAND.md).
 *
 * Goal: replace JieLi's link manager and link layer (about 60 KB) and keep only the hardware layer of btctrler.a (bredr_frame: frames,
 * RF tables, the receive interrupt). The hardware does hopping, access codes, FEC, CRC and encryption on its own; software arms frame
 * descriptors in RAM (bd_base) and reacts to the receive interrupt. What each register and field does was read from the library's
 * readable form and from frames of a running radio, then written here from scratch.
 *
 * This first part: inquiry scan only (the radio is found by a PC). */

#if BT_CLASSIC_ENABLE

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "platform/jl_sdk/bt_ctl.h"
#include "bt/ssp.h"

#if BT_CLASSIC_ENABLE

/* the hardware layer's functions that stay (bredr_frame.c.o) */
extern void *bredr_bd_get_frame(void);
extern void  bredr_bd_put_frame(void *frame);
extern void  bredr_bd_frame_enable(void *frame, uint8_t flag, uint8_t set_en);
extern void  bredr_bd_frame_disable(void *frame);
extern void  __write_reg_bdaddr(void *frame, const uint8_t *addr6);
extern void  __write_reg_bch(void *frame, const uint8_t *bch5);
extern void  __write_reg_clkoffset(void *frame, int32_t offset);
extern void  __write_reg_format(void *frame, uint8_t train, uint8_t format);
extern void  __write_reg_linkcntl(void *frame, int index, int val);
extern void  __write_reg_txptr(void *frame, int index, const void *buf);
extern void  __write_reg_txphdr(void *frame, int index, uint16_t val);
extern void  __write_reg_txericntl(int len, int type, const void *buf);
extern void  __get_access_addr(uint8_t *out5, const uint8_t *addr6);   /* lmp_utils.c.o: the 34 parity bits of a sync word */
extern void  __write_reg_lmprxptr(void *frame, int index, const void *buf);
extern void  __write_reg_rxptr(void *frame, int index, const void *buf);
extern void  __clean_reg_rxfull(void *frame, int index);
extern uint32_t __read_reg_clkn(void *frame);
extern void  __write_reg_txinfo(void *frame, int index, const void *data, int len, int llid, int flow, int packet);
extern void  __clean_reg_txempty(void *frame, int index);
extern void  __write_reg_rxint(void *frame, int index, uint8_t enable);
extern int32_t __read_reg_clkoffset(void *frame);
extern void  __write_reg_lt_addr(void *frame, uint8_t lt);
extern void  __write_reg_encry(void *frame, uint8_t rx_enc, uint8_t tx_enc);
extern void  function_E1(const uint8_t *addr, const uint8_t *rand, const uint8_t *k, uint8_t *result);     /* authentication.c.o: SAFER+ based, pure */
extern void  function_E21(const uint8_t *addr, const uint8_t *rand, uint8_t *result);
extern void  function_E22(const uint8_t *pin, const uint8_t *rand, uint8_t len, const uint8_t *addr, uint8_t *result);
extern void  function_E3(const uint8_t *k, const uint8_t *rand, const uint8_t *cof, uint8_t len, uint8_t *result);
extern void  BTCTL_Random(uint8_t *out, int n);                  /* bt_le.c */
extern void  local_irq_disable(void);
extern void  local_irq_enable(void);
extern void  bd_frame_odd_even(void *frame, uint8_t flag);
extern uint32_t READ_SLOT_CLK(void);

/* frame descriptor fields, byte offsets in ctrl_frame (180 bytes) */
#define F8(f, o)   (*(volatile uint8_t *)((uint8_t *)(f) + (o)))
#define F32(f, o)  (*(volatile uint32_t *)((uint8_t *)(f) + (o)))
#define F16(f, o)  (*(volatile uint16_t *)((uint8_t *)(f) + (o)))
#define FR_MISCNTL 12
#define FR_WINCNTL 16
#define FR_BITOFF  56

#define REG_CTL     (*(volatile uint32_t *)0x1C0000u)
#define REG_IRQEN   (*(volatile uint32_t *)0x1C000Cu)    /* bit 9: the timeout interrupt */
#define REG_ACK     (*(volatile uint32_t *)0x1C0018u)    /* write a status bit to acknowledge it */
#define REG_LATCH   (*(volatile uint32_t *)0x1C001Cu)    /* write 1: latch the clock; reads 0 when done */
#define REG_CLOCK   (*(volatile uint32_t *)0x1C0020u)
#define REG_WINDOW  (*(volatile uint32_t *)0x1C0028u)
#define REG_TIMER   (*(volatile uint32_t *)0x1C00E4u)    /* the timeout fires when the clock reaches this */

#define FR_RXTOG   14
#define FR_TXTOG   15
#define FR_RXSTAT  40                    /* two u16, by buffer index */
#define FR_RXPHDR  44
#define FR_RXBIT   58
#define FR_BUFCNTL 88
#define FR_TXBUF   90                    /* txbuf0cntl, txbuf1cntl, rxbuf0cntl, rxbuf1cntl (bytes) */
#define FR_RXBUF   92
#define FR_CLKOFF  48

/* general inquiry access code: LAP 0x9E8B33 and its 34 parity bits (the library keeps the same constants) */
static const uint8_t GIAC_LAP[6] = { 0x33, 0x8B, 0x9E, 0, 0, 0 };
static const uint8_t GIAC_BCH[6] = { 0xE2, 0x3A, 0x1A, 0x33, 0x02, 0 };

static uint8_t  s_addr[6];               /* our BD_ADDR, least significant byte first */
static uint32_t s_cod;
static uint8_t  s_fhs[20 + 36] __attribute__((aligned(4), section(".bredr_ctl_bulk")));   /* (after bd_base in the link: .bredr_*bulk, src/firmware.ld) FHS, then the extended inquiry response; must be within reach of bd_base (15 bit offsets) */
#define EIR_LEN  33u
#define EIR_TYPE 10u                     /* DM3: what the library's own response uses */
static void    *s_inq;                   /* the inquiry scan frame */
static bool     s_inq_on;

/* the FHS packet an inquiry is answered with: 18 bytes, the clock (bytes 16 and 17 and the low bits of 15) is filled in by the hardware */
static void fhs_fill(void)
{
	uint8_t acc[5];
	const uint8_t *a = s_addr;

	__get_access_addr(acc, a);
	s_fhs[0] = acc[0];
	s_fhs[1] = acc[1];
	s_fhs[2] = acc[2];
	s_fhs[3] = acc[3];
	s_fhs[4] = (uint8_t)((acc[4] & 3u) | a[0] << 2);
	s_fhs[5] = (uint8_t)(a[0] >> 6 | a[1] << 2);
	s_fhs[6] = (uint8_t)(a[1] >> 6 | a[2] << 2);
	s_fhs[7] = (uint8_t)(a[2] >> 6 | 1u << 2 | 1u << 4 | 0x80u);   /* the extended response follows (bit 2), SR 1 (bit 4); bit 7 is set in the library's packet */
	s_fhs[8] = a[3];
	s_fhs[9] = a[4];
	s_fhs[10] = a[5];
	s_fhs[11] = (uint8_t)s_cod;
	s_fhs[12] = (uint8_t)(s_cod >> 8);
	s_fhs[13] = (uint8_t)(s_cod >> 16);
	s_fhs[14] = 0;                       /* LT_ADDR 0 in an inquiry response */
	s_fhs[15] = 0;
	s_fhs[16] = 0;
	s_fhs[17] = 0;
}

/* the name as an extended inquiry response: one data element, the complete local name (type 9) */
void BTCTL_SetEir(const char *name)
{
	unsigned n = 0;

	while (name[n] && n < EIR_LEN - 2u)
		n++;
	for (unsigned i = 0; i < EIR_LEN; i++)
		s_fhs[20 + i] = 0;
	s_fhs[20] = (uint8_t)(n + 1u);
	s_fhs[21] = 9;
	for (unsigned i = 0; i < n; i++)
		s_fhs[22 + i] = (uint8_t)name[i];
}

/* The library's slot timer (hardware layer) walks a list of its own classic links, kept in this structure (104 bytes). There are none: the list is empty. */
uint32_t bredr_link_v[26] __attribute__((aligned(4), section(".btram.bss")));
void link_conn_super_timeout(void) { }

/* the pairing math (authentication.c.o) takes its work memory from these */
extern void *malloc(unsigned n);
extern void  free(void *p);
void *lmp_malloc(unsigned n) { return malloc(n); }
void  lmp_free(void *p) { free(p); }

void BTCTL_Init(const uint8_t addr[6], uint32_t cod)
{
	bredr_link_v[0] = bredr_link_v[1] = (uint32_t)(uintptr_t)bredr_link_v;   /* an empty list points at itself */
	for (int i = 0; i < 6; i++)
		s_addr[i] = addr[i];
	s_cod = cod;
	fhs_fill();
}

/* arm the inquiry scan frame (once); the window is opened and closed by BTCTL_InquiryWindow */
static bool inq_arm(void)
{
	void *f;

	if (s_inq)
		return true;
	f = bredr_bd_get_frame();
	if (!f)
		return false;
	F8(f, FR_MISCNTL) = 0;
	F16(f, FR_WINCNTL) = 0x8022;
	F16(f, FR_BITOFF) = 0;
	__write_reg_clkoffset(f, 0);
	__write_reg_bdaddr(f, GIAC_LAP);
	__write_reg_bch(f, GIAC_BCH);
	__write_reg_txericntl(EIR_LEN, EIR_TYPE, s_fhs + 20);
	__write_reg_txphdr(f, 0, (uint16_t)(EIR_LEN << 3 | 3u));
	__write_reg_txphdr(f, 1, (uint16_t)(EIR_LEN << 3 | 3u));
	__write_reg_txptr(f, 0, s_fhs);
	__write_reg_txptr(f, 1, s_fhs);
	__write_reg_format(f, 0, 11);
	__write_reg_linkcntl(f, 0, 0x4102);                  /* 0x4002, and bit 8: the extended response is on */
	__write_reg_linkcntl(f, 1, 0x4112);
	s_inq = f;
	return true;
}

static uint32_t s_phase;                 /* the hop phase moves by 32768 at each window, as the library does */

void BTCTL_InquiryWindow(bool open)
{
	if (open) {
		if (s_inq_on || !inq_arm())
			return;
		s_phase += 32768u;
		__write_reg_clkoffset(s_inq, (int32_t)s_phase);
		bredr_bd_frame_enable(s_inq, 0, 1);
		s_inq_on = true;
	} else if (s_inq_on) {
		bredr_bd_frame_disable(s_inq);
		REG_CTL |= 0x80000000u;
		s_inq_on = false;
	}
}

uint32_t BTCTL_Clock(void) { return READ_SLOT_CLK(); }

/* ------------------------------------------------------------------------------------------------- trace (debug builds: read with rb) */
#if DEBUGGING                            /* what the controller did last, read with the cable monitor */
volatile uint8_t  gCtlTrace[40][8] __attribute__((used));
volatile uint32_t gCtlTraceN __attribute__((used));
static void trace(uint8_t what, uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e, uint8_t f)
{
	volatile uint8_t *t = gCtlTrace[gCtlTraceN++ % 40u];

	t[0] = what; t[1] = a; t[2] = b; t[3] = c; t[4] = d; t[5] = e; t[6] = f; t[7] = 0;
}
#else
static void trace(uint8_t what, uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e, uint8_t f)
{
	(void)what; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
}
#endif

/* ------------------------------------------------------------------------------------------------- the timeout (in slots) */
static void timer_remove(void)
{
	REG_ACK |= 0x200u;
	REG_IRQEN &= ~0x200u;
}

static void timer_set(uint32_t slots)
{
	REG_ACK |= 0x200u;
	REG_LATCH = 1;
	while (REG_LATCH)
		;
	REG_TIMER = REG_CLOCK + slots;
	REG_IRQEN |= 0x200u;
}

/* the receive window of the frame: where the packet began, as the hardware measured it (frame_bitoff_adjust of the library) */
static uint16_t bitoff_adjust(void *f)
{
	uint16_t raw = F16(f, FR_RXBIT), rx = raw & 1023u, v;

	if (rx < 88u)
		v = (uint16_t)(rx + 224u);
	else if (rx > 399u)
		v = (uint16_t)(raw + 624u);
	else
		v = (uint16_t)(rx - 88u);
	F16(f, FR_BITOFF) = v & 1023u;
	return rx;
}

/* ------------------------------------------------------------------------------------------------- page scan */
typedef struct {
	uint8_t  sr, eir, lt_addr, rssi;
	uint8_t  addr[6];
	uint8_t  acc[5];
	uint32_t clkn;
	int32_t  clk_offset;
	uint32_t cod;
} Remote_t;

enum { PG_OFF, PG_ARMED, PG_SCANNING, PG_PAUSED, PG_DONE };
static struct {
	uint8_t  state, sub, train;
	void    *f;
	uint8_t  acc[5];
	uint16_t last_rxbit;
	int16_t  last_signed;
	Remote_t r;
} pg;
static uint8_t  s_fhsrx[20] __attribute__((aligned(4), section(".bredr_ctl_bulk")));
static uint32_t s_pg_clkn;

static void remote_parse(Remote_t *r, const uint8_t *p)
{
	r->acc[0] = p[0]; r->acc[1] = p[1]; r->acc[2] = p[2]; r->acc[3] = p[3];
	r->acc[4] = p[4] & 3u;
	r->addr[0] = (uint8_t)(p[4] >> 2 | p[5] << 6);
	r->addr[1] = (uint8_t)(p[5] >> 2 | p[6] << 6);
	r->addr[2] = (uint8_t)(p[6] >> 2 | p[7] << 6);
	r->eir = (p[7] >> 2) & 1u;
	r->sr = (p[7] >> 4) & 3u;
	r->addr[3] = p[8]; r->addr[4] = p[9]; r->addr[5] = p[10];
	r->cod = (uint32_t)p[11] | (uint32_t)p[12] << 8 | (uint32_t)p[13] << 16;
	r->lt_addr = p[14] & 7u;
	r->clkn = (((uint32_t)(p[14] >> 3) | (uint32_t)p[15] << 5 | (uint32_t)p[16] << 13 | (uint32_t)(p[17] & 31u) << 21)) << 1;
}

static bool page_arm(void)
{
	void *f;
	uint8_t acc[5];

	if (pg.state != PG_OFF)
		return true;
	f = bredr_bd_get_frame();
	if (!f)
		return false;
	__get_access_addr(acc, s_addr);
	for (int i = 0; i < 5; i++)
		pg.acc[i] = acc[i];
	__write_reg_lmprxptr(f, 0, s_fhsrx);
	__write_reg_lmprxptr(f, 1, s_fhsrx);
	__write_reg_rxptr(f, 0, s_fhsrx);
	__write_reg_rxptr(f, 1, s_fhsrx);
	pg.f = f;
	pg.train = 0;
	pg.state = PG_ARMED;
	return true;
}

static void page_resume(void)
{
	void *f = pg.f;
	unsigned t = F8(f, FR_TXTOG) & 1u;

	REG_CTL &= ~0x100u;
	REG_CTL |= 0x100u;
	for (unsigned i = 0; i < sizeof pg.r; i++)
		((uint8_t *)&pg.r)[i] = 0;
	F8(f, FR_MISCNTL) = 0;
	F16(f, FR_WINCNTL) = 0x8022;
	F16(f, FR_BITOFF) = 0;
	s_pg_clkn += 32768u;
	__write_reg_clkoffset(f, (int32_t)s_pg_clkn);
	__write_reg_bdaddr(f, s_addr);
	__write_reg_bch(f, pg.acc);
	__write_reg_format(f, pg.train, 5);
	__write_reg_linkcntl(f, (int)t, 0x4000);
	__write_reg_txphdr(f, (int)t, 2);
	__write_reg_txphdr(f, (int)(t ^ 1u), 2);
	bredr_bd_frame_enable(f, 0, 1);
	pg.sub = 0;
	pg.state = PG_SCANNING;
	timer_set(18);
}

static void page_suspend(void)
{
	bredr_bd_frame_disable(pg.f);
	REG_CTL |= 0x80000000u;
	timer_remove();
	REG_CTL |= 0x400u;
	pg.state = PG_PAUSED;
}

/* the third packet of the page (the master's POLL, or nothing): we answer with an ID and the link is up */
static void page_step2(void)
{
	void *f = pg.f;
	unsigned t = F8(f, FR_TXTOG) & 1u;
	int16_t sub;
	uint16_t v;

	F8(f, FR_RXTOG) = 0;
	F16(f, FR_RXSTAT) |= 128u;
	F16(f, FR_RXSTAT + 2) |= 128u;
	REG_WINDOW = 46;
	F16(f, FR_WINCNTL) = (uint16_t)(REG_WINDOW + 20u);
	sub = (int16_t)((F16(f, FR_RXBIT) & 1023u) - 68u - ((F16(f, FR_WINCNTL) >> 1) & 2047u));
	v = (uint16_t)(sub < 0 ? sub + 625 : sub);
	F16(f, FR_BITOFF) = v & 1023u;
	if (sub < 0 && pg.last_rxbit > 87u) {
		pg.r.clk_offset++;
		__write_reg_clkoffset(f, pg.r.clk_offset);
	}
	pg.last_signed = sub;
	pg.sub++;
	__write_reg_format(f, pg.train, 3);
	__write_reg_linkcntl(f, (int)t, 0x4010);
	__write_reg_txphdr(f, (int)t, 2);
	timer_set(50);
}

/* ------------------------------------------------------------------------------------------------- the connection (we are the slave) */
static struct {
	uint8_t  state;                      /* L_* */
	uint8_t  host_tid;
	bool     setup_tx, setup_rx, up, m_req;
	uint32_t last_rx;
	uint32_t close_at;                   /* a local disconnect: when to close */
	uint8_t  close_reason;
	uint32_t rx_seen;
} lk;
enum { L_NONE, L_LMP, L_HOSTREQ, L_ACCEPTED };

#define HANDLE   0x0030u
#define PKT_MAX  28u

typedef struct { uint8_t len, llid; uint8_t d[PKT_MAX]; } Pkt_t;

static struct {
	bool     up;
	void    *f;
	Remote_t r;
	int16_t  signed_bitoff;
	bool     master;                     /* we paged: no clock following, the LMP requests are ours */
	uint32_t rx_count;                   /* packets seen by the interrupt */
} cn;
static uint8_t s_err_n;                   /* receive errors traced on this link */
static uint8_t s_rxb[2][96] __attribute__((aligned(4), section(".bredr_ctl_bulk")));   /* a received packet, by buffer index (1 slot packets only) */
static uint8_t s_txb[2][32] __attribute__((aligned(4), section(".bredr_ctl_bulk")));   /* a packet to send, by buffer index */

/* queues between the interrupt and the main loop: the interrupt puts (rx) and takes (tx); the main loop does the opposite with the
 * interrupt off for the other side's index */
#define QN 8u
static Pkt_t s_qrx[QN] __attribute__((section(".btram.bss")));
static volatile uint8_t s_rx_h, s_rx_t;
static Pkt_t s_qlmp[QN] __attribute__((section(".btram.bss")));
#define AQN 64u                          /* the host's data to the link, in pieces of 27 bytes: five of BT AUDIO's packets, 115 ms of sound */
static Pkt_t s_qacl[AQN] __attribute__((section(".btram.bss")));
static volatile uint8_t s_lmp_h, s_lmp_t, s_acl_h, s_acl_t;

static void tx_fill(void *f)
{
	unsigned first = F8(f, FR_TXTOG) & 1u;

	for (unsigned k = 0; k < 2; k++) {
		unsigned i = first ^ k;
		Pkt_t *p;
		int type;

		if (!(F8(f, FR_TXBUF + i) & 1u))
			return;                      /* that one is still to be sent */
		if (s_lmp_h != s_lmp_t) {
			p = &s_qlmp[s_lmp_t % QN];
			type = 3;                    /* DM1 */
		} else if (s_acl_h != s_acl_t) {
			p = &s_qacl[s_acl_t % AQN];
			type = 4;                    /* DH1 */
		} else
			return;
		for (unsigned j = 0; j < p->len; j++)
			s_txb[i][j] = p->d[j];
		__write_reg_txinfo(f, (int)i, s_txb[i], p->len, p->llid, 1, type);
		__clean_reg_txempty(f, (int)i);
		if (type == 3)
			s_lmp_t++;
		else
			s_acl_t++;
	}
}

/* After each packet from the master: put the receive window where it came in, and follow the master's clock when it moved by a slot
 * (the library's __rx_adjust_clkoffset). Without it the link is lost after a few seconds. */
static void rx_adjust(void *f)
{
	int32_t off = __read_reg_clkoffset(f);
	uint16_t win = (uint16_t)(REG_WINDOW + 20u), rxbit = F16(f, FR_RXBIT), bo;
	int16_t sub6, last;
	unsigned slot = rxbit >> 13;

	F16(f, FR_WINCNTL) = win;
	sub6 = (int16_t)((rxbit & 1023u) - 68 - ((win >> 1) & 2047u));
	bo = (uint16_t)((sub6 < 0 ? sub6 + 625 : sub6) & 1023);
	F16(f, FR_BITOFF) = bo;
	last = cn.signed_bitoff;
	if (last < 0)
		last = (int16_t)(last + 625);
	last &= 1023;
	if (slot) {
		off = off - (int32_t)slot + ((sub6 >> 10) & 1);
		__write_reg_clkoffset(f, off);
	} else if (last < 300) {
		if (bo > (uint16_t)(last + 324)) {
			off++;
			__write_reg_clkoffset(f, off);
		}
	} else if (last > 324) {
		if ((int)bo < last - 324) {
			off--;
			__write_reg_clkoffset(f, off);
		}
	}
	cn.signed_bitoff = sub6;
	bd_frame_odd_even(f, (uint8_t)(off & 1));
}

/* the receive interrupt of the connection: every full buffer is a packet from the master */
static void conn_rx(void *f)
{
	unsigned first = F8(f, FR_RXTOG) & 1u;

	for (unsigned k = 0; k < 2; k++) {
		unsigned i = first ^ k;
		uint16_t st, ph;

		if (!(F8(f, FR_RXBUF + i) & 1u))
			continue;
		__write_reg_rxint(f, (int)i, 0);
		st = F16(f, FR_RXSTAT + 2u * i);
		ph = F16(f, FR_RXPHDR + 2u * i);
		cn.rx_count++;
		if ((st & 0xFF00u) == 0x8F00u && !cn.master)
			rx_adjust(f);
		if ((st & 0xFF00u) == 0x8F00u && (st & 15u) > 2u) {
			unsigned len = (ph >> 3) & 0x3FFu, llid = ph & 3u;

			if (llid && len && len <= PKT_MAX && (uint8_t)(s_rx_h - s_rx_t) < QN) {
				Pkt_t *p = &s_qrx[s_rx_h % QN];

				p->len = (uint8_t)len;
				p->llid = (uint8_t)llid;
				for (unsigned j = 0; j < len; j++)
					p->d[j] = s_rxb[i][j];
				s_rx_h++;
			}
		} else if ((st & 0xFF00u) != 0x8F00u && (st & 0xFF00u) != 0x9F00u && (st & 0xFF00u) != 0xB100u) {
			if (s_err_n++ < 6u)          /* the first few receive errors of a link: more only flood the trace */
				trace(0x52, (uint8_t)st, (uint8_t)(st >> 8), 0, 0, 0, 0);
		}
		__clean_reg_rxfull(f, (int)i);
	}
	tx_fill(f);
}

static void conn_start(void *f)
{
	cn.f = f;
	cn.r = pg.r;
	cn.signed_bitoff = pg.last_signed;
	cn.rx_count = 0;
	s_rx_h = s_rx_t = s_lmp_h = s_lmp_t = s_acl_h = s_acl_t = 0;
	for (int i = 0; i < 2; i++) {
		__write_reg_lmprxptr(f, i, s_rxb[i]);
		__write_reg_rxptr(f, i, s_rxb[i]);
		__clean_reg_rxfull(f, i);
	}
	lk.rx_seen = 0xFFFFFFFFu;            /* the tick starts the supervision clock */
	cn.up = true;
	bredr_bd_frame_enable(f, (uint8_t)(((F16(f, FR_CLKOFF)) & 1u) ? 1 : 0), 1);
	trace(0x40, cn.r.addr[0], cn.r.addr[1], cn.r.addr[2], cn.r.lt_addr, (uint8_t)cn.r.cod, (uint8_t)(cn.r.clkn >> 1));
}

static void page_done(void *f)
{
	timer_remove();
	F16(f, FR_BUFCNTL) &= 0xF0FFu;
	F16(f, FR_BUFCNTL) &= (uint16_t)~0x20u;
	F16(f, FR_BUFCNTL) |= 3u;
	F8(f, FR_TXBUF) |= 1u;
	F8(f, FR_TXBUF + 1) |= 1u;
	pg.state = PG_DONE;
	conn_start(f);
}

static void page_rx(void *f)
{
	unsigned t = F8(f, FR_TXTOG) & 1u, ri = (F8(f, FR_RXTOG) & 1u) ^ 1u;
	uint16_t st = F16(f, FR_RXSTAT + 2u * ri);
	uint8_t fmt = 3;

	if ((st & 0xFF00u) != 0x8F00u)
		return;
	switch (pg.sub) {
	case 0:                              /* our page scan access code was heard: the master's ID */
		bd_frame_odd_even(f, 2);
		F16(f, FR_WINCNTL) = 440;
		bitoff_adjust(f);
		timer_set(16);
		fmt = 7;
		break;
	case 1: {                            /* the master's FHS */
		int32_t off;

		if ((st & 15u) != 2u)
			return;
		remote_parse(&pg.r, s_fhsrx);
		pg.r.clk_offset = (int32_t)(pg.r.clkn - __read_reg_clkn(f));
		F16(f, FR_WINCNTL) = (uint16_t)REG_WINDOW;
		pg.last_rxbit = bitoff_adjust(f);
		off = pg.r.clk_offset;
		if (pg.last_rxbit < 88u)
			off++;
		pg.r.clk_offset = off;
		__write_reg_clkoffset(f, off);
		__write_reg_bdaddr(f, pg.r.addr);
		__write_reg_bch(f, pg.r.acc);
		timer_set(6);
		break;
	}
	case 2:
		page_step2();
		break;
	case 3:
		F8(f, FR_RXTOG) = 0;
		break;
	default:
		return;
	}
	pg.sub++;
	F8(f, FR_MISCNTL) = pg.r.lt_addr;
	__write_reg_format(f, pg.train, fmt);
	__write_reg_linkcntl(f, (int)t, 0x4010);
	__write_reg_linkcntl(f, (int)(t ^ 1u), 0x4000);
	__write_reg_txphdr(f, (int)t, 2);
	trace(0x30, pg.sub, (uint8_t)st, (uint8_t)(st >> 8), 0, 0, 0);
	if (pg.sub > 2)
		page_done(f);
}

static void page_timeout(void)
{
	if (pg.state != PG_SCANNING)
		return;
	if (pg.sub == 1) {
		s_pg_clkn += 2048u;
		__write_reg_clkoffset(pg.f, (int32_t)s_pg_clkn);
	}
	if (pg.sub == 2)
		page_step2();
	else if (pg.sub != 0)
		page_resume();
	else
		timer_set(20);
}

/* ------------------------------------------------------------------------------------------------- the link manager (slave side) and the host's view */
extern void BTCTL_HostEvent(const uint8_t *evt, uint16_t n);     /* bt_le.c: an HCI event for the app's host */
extern void BTCTL_HostAcl(const uint8_t *pkt, uint16_t n);       /* bt_le.c: an HCI ACL packet for the app's host */

static uint8_t  s_win;                   /* which scan window is open: 0 none, 1 inquiry, 2 page */
static char s_name[40] = "UV5R MINI";



static void host_event(uint8_t code, const uint8_t *p, uint8_t n)
{
	uint8_t b[40];

	b[0] = code;
	b[1] = n;
	for (uint8_t i = 0; i < n; i++)
		b[2 + i] = p[i];
	trace(0x70, code, n, n ? p[0] : 0, 0, 0, 0);
	BTCTL_HostEvent(b, (uint16_t)(2u + n));
}

static bool pkt_push(Pkt_t *q, unsigned qn, volatile uint8_t *h, volatile uint8_t *t, uint8_t llid, const uint8_t *d, uint8_t n)
{
	Pkt_t *p;

	local_irq_disable();
	if ((uint8_t)(*h - *t) >= qn || n > PKT_MAX) {
		local_irq_enable();
		return false;
	}
	p = &q[*h % qn];
	p->len = n;
	p->llid = llid;
	for (uint8_t i = 0; i < n; i++)
		p->d[i] = d[i];
	(*h)++;
	if (cn.up)
		tx_fill(cn.f);
	local_irq_enable();
	return true;
}

static void lmp_send(uint8_t op, uint8_t tid, const uint8_t *p, uint8_t n)
{
	uint8_t b[18];

	trace(0x61, op, tid, n, n ? p[0] : 0, 0, 0);

	if (n > 16u)
		return;
	b[0] = (uint8_t)(op << 1 | tid);
	for (uint8_t i = 0; i < n; i++)
		b[1 + i] = p[i];
	(void)pkt_push(s_qlmp, QN, &s_lmp_h, &s_lmp_t, 3, b, (uint8_t)(1u + n));
}

static void lmp_accepted(uint8_t tid, uint8_t op) { lmp_send(3, tid, &op, 1); }

static void lmp_not_accepted(uint8_t tid, uint8_t op, uint8_t reason)
{
	uint8_t b[2] = { op, reason };

	lmp_send(4, tid, b, 2);
}

/* the features we tell: encryption only (no 3 or 5 slot packets, no AFH, no EDR, no secure simple pairing) */
static const uint8_t FEATURES[8] = { 0x04, 0, 0, 0, 0, 0, 0, 0 };
static bool s_ssp_host;                  /* the host switched secure simple pairing on (HCI Write Simple Pairing Mode) */
static void features_get(uint8_t f[8])
{
	for (int i = 0; i < 8; i++)
		f[i] = FEATURES[i];
	if (s_ssp_host) {
		f[6] |= 0x18;                    /* bit 51: secure simple pairing (controller), bit 52: encapsulated PDUs */
		f[7] |= 0x80;                    /* bit 63: extended features */
	}
}

static bool s_auth_pending;                  /* we are the master and will start the authentication in a moment */
static void sec_reset(void);
static void ss_reset(void);

static void conn_close(uint8_t reason, bool tell_host)
{
	uint8_t e[4];

	if (tell_host && lk.up) {
		e[0] = 0; e[1] = (uint8_t)HANDLE; e[2] = (uint8_t)(HANDLE >> 8); e[3] = reason;
		host_event(0x05, e, 4);
	}
	local_irq_disable();
	cn.up = false;
	local_irq_enable();
	if (cn.f) {
		bredr_bd_put_frame(cn.f);
		REG_CTL |= 0x80000000u;
	}
	if (pg.f && pg.f != cn.f) {             /* a link we called for: the page scan may hold a frame of its own */
		if (pg.state == PG_SCANNING)
			page_suspend();
		bredr_bd_put_frame(pg.f);
	}
	cn.f = 0;
	pg.state = PG_OFF;
	pg.f = 0;
	lk.state = L_NONE;
	lk.up = lk.setup_tx = lk.setup_rx = lk.m_req = false;
	s_auth_pending = false;
	lk.close_at = 0;
	sec_reset();
	ss_reset();
	s_win = 0;
	trace(0x41, reason, 0, 0, 0, 0, 0);
	s_err_n = 0;
}

static void check_up(void)
{
	uint8_t e[11];

	if (lk.up || !lk.setup_tx || !lk.setup_rx)
		return;
	lk.up = true;
	e[0] = 0; e[1] = (uint8_t)HANDLE; e[2] = (uint8_t)(HANDLE >> 8);
	for (int i = 0; i < 6; i++)
		e[3 + i] = cn.r.addr[i];
	e[9] = 1;                            /* ACL */
	e[10] = 0;                           /* not encrypted */
	host_event(0x03, e, 11);
}

/* ------------------------------------------------------------------------------------------------- legacy pairing, authentication, encryption */
enum { S_IDLE, S_PIN_WAIT, S_COMB_WAIT, S_IPIN, S_IIN, S_ICOMB };   /* the last three: we start the pairing (master) */
static void ssi_begin(void);

static struct {
	uint8_t  st;
	uint8_t  in_rand[16], in_tid, kinit[16];
	uint8_t  key[16];
	bool     have_key;
	uint8_t  aco[12];
	uint8_t  au_rand[16], au_tid;
	bool     au_wait_key;                /* the master's authentication waits for the host's link key */
	uint8_t  out_rand[16];
	bool     out_wait_key, out;          /* ours: waiting for the key, waiting for the master's answer */
	bool     enc_on, enc_ask;
	uint32_t enc_at;                     /* when encryption goes on after we accepted it (0: no) */
	bool     enc_ev;                     /* the host asked for encryption: tell it when it is on */
	uint8_t  enc_rand[16];
	uint8_t  rb[16];                     /* our half of the combination key (we started the pairing) */
	uint8_t  menc;                       /* we are the master and start encryption: 1 mode sent, 2 key size sent, 3 start sent */
	bool     aco_m;                      /* the ACO comes from our check of the master (it is the claimant there) */
	bool     mutual;                     /* secure simple pairing finished: after the master's authentication we authenticate it too */
} sec;

static void sec_reset(void)
{
	uint8_t *p = (uint8_t *)&sec;

	for (unsigned i = 0; i < sizeof sec; i++)
		p[i] = 0;
}

static void send_auth_complete(uint8_t status)
{
	uint8_t e[3] = { status, (uint8_t)HANDLE, (uint8_t)(HANDLE >> 8) };

	host_event(0x06, e, 3);
}

static void send_enc_change(uint8_t status, uint8_t on)
{
	uint8_t e[4] = { status, (uint8_t)HANDLE, (uint8_t)(HANDLE >> 8), on };

	host_event(0x08, e, 4);
}

static void start_our_auth(void);

static void answer_au_rand(void)
{
	uint8_t res[16];

	function_E1(s_addr, sec.au_rand, sec.key, res);
	lmp_send(12, sec.au_tid, res, 4);
	for (int i = 0; i < 12; i++)
		if (!sec.aco_m)                  /* keep the ACO of our own check of the master: a phone checks us after that */
			sec.aco[i] = res[4 + i];
	sec.au_wait_key = false;
	if (sec.mutual) {
		sec.mutual = false;
		start_our_auth();                /* the initiator was authenticated by us after pairing too (mutual authentication) */
	}
}

static void start_our_auth(void)
{
	BTCTL_Random(sec.out_rand, 16);
	sec.out = true;
	sec.out_wait_key = false;
	lmp_send(11, cn.master ? 0 : 1, sec.out_rand, 16);
}

void BTCTL_CmdTrace(uint16_t op) { trace(0x73, (uint8_t)op, (uint8_t)(op >> 8), 0, 0, 0, 0); }

void BTCTL_PinReply(uint8_t len, const uint8_t *pin)
{
	trace(0x71, len, sec.st, 0, 0, 0, 0);
	if (sec.st == S_IPIN && len <= 16u) {             /* we start: IN_RAND in the clear, the initialization key from the PIN and the peer's address */
		BTCTL_Random(sec.in_rand, 16);
		function_E22(pin, sec.in_rand, len, cn.r.addr, sec.kinit);
		lmp_send(8, 0, sec.in_rand, 16);
		sec.st = S_IIN;
		return;
	}
	if (sec.st != S_PIN_WAIT || len > 16u)
		return;
	lmp_accepted(sec.in_tid, 8);
	function_E22(pin, sec.in_rand, len, s_addr, sec.kinit);
	sec.st = S_COMB_WAIT;
}

void BTCTL_PinNeg(void)
{
	trace(0x72, sec.st, 0, 0, 0, 0, 0);
	if (sec.st == S_IPIN) {
		sec.st = S_IDLE;
		send_auth_complete(0x06);
		return;
	}
	if (sec.st != S_PIN_WAIT)
		return;
	lmp_not_accepted(sec.in_tid, 8, 0x05);
	sec.st = S_IDLE;
}

void BTCTL_KeyReply(const uint8_t *key)
{
	for (int i = 0; i < 16; i++)
		sec.key[i] = key[i];
	sec.have_key = true;
	if (sec.au_wait_key)
		answer_au_rand();
	if (sec.out_wait_key)
		start_our_auth();
}

void BTCTL_KeyNeg(void)
{
	if (sec.au_wait_key) {
		lmp_not_accepted(sec.au_tid, 11, 0x06);   /* the key is missing */
		sec.au_wait_key = false;
	}
	if (sec.out_wait_key) {
		sec.out_wait_key = false;
		if (cn.master && s_ssp_host)
			ssi_begin();
		else if (cn.master) {
			sec.st = S_IPIN;
			host_event(0x16, cn.r.addr, 6);              /* PIN Code Request: the host gives the PIN */
		} else
			send_auth_complete(0x06);
	}
}

static uint32_t s_auth_at;
static uint32_t s_enc_t;                      /* when we enable encryption if the slave's answer never came */

static void auth_run(void)
{
	if (!cn.up)
		return;
	if (sec.have_key)
		start_our_auth();
	else {
		sec.out_wait_key = true;
		host_event(0x17, cn.r.addr, 6);
	}
}

/* as the master we wait a moment first: the other side's host asks for our name and features as soon as the link is up (a Bluedroid host
 * waits for the name before it confirms a pairing, and its controller does not send the name request in the middle of one) */
void BTCTL_AuthRequested(void)
{
	if (!cn.up)
		return;
	if (!cn.master) {
		auth_run();
		return;
	}
	s_auth_pending = true;
	s_auth_at = 0;
}

void BTCTL_SetEncryption(uint8_t on)
{
	if (on && cn.master && !sec.enc_on && sec.have_key) {
		uint8_t m = 1;

		sec.enc_ev = true;
		sec.menc = 1;
		lmp_send(15, 0, &m, 1);          /* encryption_mode_req: point to point */
		return;
	}
	if (on && sec.enc_on)
		send_enc_change(0, 1);
	else if (on) {
		sec.enc_ev = true;
		sec.enc_ask = true;              /* if the master does not begin, the tick asks it to */
	}
}

static void enc_enable(bool on)
{
	local_irq_disable();
	__write_reg_encry(cn.f, on, on);
	local_irq_enable();
	sec.enc_on = on;
	if (sec.enc_ev || !on) {
		send_enc_change(0, on);
		sec.enc_ev = false;
	}
}

static void sec_rx(uint8_t op, uint8_t tid, const uint8_t *d, uint8_t n)
{
	switch (op) {
	case 8:                              /* in_rand: legacy pairing starts, the host gives the PIN */
		if (n < 17u)
			break;
		for (int i = 0; i < 16; i++)
			sec.in_rand[i] = d[1 + i];
		sec.in_tid = tid;
		sec.st = S_PIN_WAIT;
		host_event(0x16, cn.r.addr, 6);
		break;
	case 9: {                            /* combination key: ours back, then the link key */
		uint8_t rb[16], mine[16], ra[16], kr[16], kl[16], e[23];

		if (n >= 17u && sec.st == S_ICOMB) {             /* we started: our half is out, this is theirs */
			for (int i = 0; i < 16; i++)
				ra[i] = (uint8_t)(d[1 + i] ^ sec.kinit[i]);
			function_E21(cn.r.addr, ra, kr);
			function_E21(s_addr, sec.rb, kl);
			for (int i = 0; i < 16; i++)
				sec.key[i] = (uint8_t)(kl[i] ^ kr[i]);
			sec.have_key = true;
			sec.st = S_IDLE;
			for (int i = 0; i < 6; i++)
				e[i] = cn.r.addr[i];
			for (int i = 0; i < 16; i++)
				e[6 + i] = sec.key[i];
			e[22] = 0;
			host_event(0x18, e, 23);
			start_our_auth();            /* and now we authenticate the peer */
			break;
		}
		if (n < 17u || sec.st != S_COMB_WAIT)
			break;
		BTCTL_Random(rb, 16);
		for (int i = 0; i < 16; i++) {
			mine[i] = (uint8_t)(rb[i] ^ sec.kinit[i]);
			ra[i] = (uint8_t)(d[1 + i] ^ sec.kinit[i]);
		}
		lmp_send(9, tid, mine, 16);
		function_E21(cn.r.addr, ra, kr);
		function_E21(s_addr, rb, kl);
		for (int i = 0; i < 16; i++)
			sec.key[i] = (uint8_t)(kl[i] ^ kr[i]);
		sec.have_key = true;
		sec.st = S_IDLE;
		for (int i = 0; i < 6; i++)
			e[i] = cn.r.addr[i];
		for (int i = 0; i < 16; i++)
			e[6 + i] = sec.key[i];
		e[22] = 0;                       /* a combination key */
		host_event(0x18, e, 23);
		break;
	}
	case 11:                             /* the master authenticates us */
		if (n < 17u)
			break;
		for (int i = 0; i < 16; i++)
			sec.au_rand[i] = d[1 + i];
		sec.au_tid = tid;
		if (sec.have_key)
			answer_au_rand();
		else {
			sec.au_wait_key = true;
			host_event(0x17, cn.r.addr, 6);
		}
		break;
	case 12:                             /* the master's answer to ours */
		if (sec.out && n >= 5u) {
			uint8_t res[16];
			bool ok = true;

			function_E1(cn.r.addr, sec.out_rand, sec.key, res);
			for (int i = 0; i < 4; i++)
				if (res[i] != d[1 + i])
					ok = false;
			sec.out = false;
			if (ok)
				for (int i = 0; i < 12; i++)
					sec.aco[i] = res[4 + i];
			if (ok && !cn.master)             /* as the slave: the master is the claimant of this check, and its ACO is the one that counts */
				sec.aco_m = true;
			send_auth_complete(ok ? 0 : 0x05);
			if (!ok)
				BTCTL_Disconnect(0x05);
		}
		break;
	case 15: case 16:                    /* encryption mode, key size: we take what the master asks (16 bytes of key) */
		lmp_accepted(tid, op);
		break;
	case 17: {                           /* start encryption: the key from the link key, EN_RAND and the ACO */
		uint8_t kc[16];
		uint16_t *w = (uint16_t *)(void *)((uint8_t *)cn.f + 60);

		if (n < 17u || !sec.have_key) {
			lmp_not_accepted(tid, 17, 0x06);
			break;
		}
		function_E3(sec.key, d + 1, sec.aco, 12, kc);
		for (int i = 0; i < 8; i++)
			w[i] = (uint16_t)(kc[2 * i] | kc[2 * i + 1] << 8);
		lmp_accepted(tid, 17);
		sec.enc_at = 1;
		break;
	}
	case 18:                             /* stop encryption */
		lmp_accepted(tid, 18);
		enc_enable(false);
		break;
	case 4:                              /* not accepted: op, reason */
		if (n >= 3u && (d[1] == 8 || d[1] == 9) && (sec.st == S_IIN || sec.st == S_ICOMB)) {
			sec.st = S_IDLE;
			send_auth_complete(0x05);
		}
		if (n >= 3u && d[1] == 11 && sec.out) {
			sec.out = false;
			send_auth_complete(0x06);
		}
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------------------------------------------- secure simple pairing (we are the responder) */
/* LMP: io_capability_req/res (ext 25, 26), encapsulated header and payload (61, 62) for the 48 byte public key, simple_pairing_confirm (63),
 * simple_pairing_number (64), DHkey_check (65). Just Works and numeric comparison share the exchange. The values go over the air least
 * significant byte first (ssp.h). Numbers for the PDUs are from the Core Specification, Vol 2 Part C. */
static struct {
	uint8_t  st;                         /* 0 idle, 1 io caps, 2 keys, 3 confirm sent, 4 numbers, 5 waiting for the user, 6 done */
	uint8_t  tid;
	uint8_t  io[3], rio[3];
	uint8_t  priv[24], pub[48], rpub[48];
	uint8_t  rx_n, tx_n, acc_n;
	bool     keys_due, confirmed, dh_have, init, dh_due;
	uint8_t  cb[16];
	uint8_t  n[16], rn[16], dh[24], ea[16];
} ss __attribute__((section(".btram.bss")));

static void ss_reset(void)
{
	uint8_t *b = (uint8_t *)&ss;

	for (unsigned i = 0; i < sizeof ss; i++)
		b[i] = 0;
}

static void ss_complete(uint8_t status)
{
	uint8_t e[7];

	e[0] = status;
	for (int i = 0; i < 6; i++)
		e[1 + i] = cn.r.addr[i];
	host_event(0x36, e, 7);
	ss.st = status ? 0 : 6;
}

/* the key goes out one PDU at a time, each after the other side accepted the one before (the way the library does it), then the commitment */
static void ss_next(void)
{
	uint8_t cb[16];

	if (ss.init) {                       /* we started: our key goes out PDU by PDU, then the peer's comes */
		if (ss.st != 13)
			return;
		if (ss.acc_n < 3u)
			lmp_send(62, 0, ss.pub + 16 * ss.acc_n, 16);
		if (++ss.acc_n == 4u)
			ss.st = 14;
		return;
	}
	if (ss.st != 3)
		return;
	if (ss.acc_n == 0u) {
		uint8_t h[3] = { 1, 1, 48 };

		lmp_send(61, ss.tid, h, 3);
	} else if (ss.acc_n <= 3u)
		lmp_send(62, ss.tid, ss.pub + 16 * (ss.acc_n - 1u), 16);
	else if (ss.acc_n == 4u) {
		SSP_F1(ss.pub, ss.rpub, ss.n, 0, cb);     /* Cb = f1(PKb, PKa, Nb, 0) */
		lmp_send(63, ss.tid, cb, 16);
	}
	ss.acc_n++;
}

/* both public keys are here: our pair if not made, the DH key (slow: some tens of milliseconds), then the commitment */
static void ss_keys_done(void)
{
	if (!SSP_PublicKeyValid(ss.rpub)) {
		lmp_not_accepted(ss.tid, 62, 0x05);
		ss_complete(0x05);
		return;
	}
	do {
		BTCTL_Random(ss.priv, 24);
		ss.priv[23] &= 0x7F;
	} while (!SSP_PublicKey(ss.priv, ss.pub));
	BTCTL_Random(ss.n, 16);
	ss.dh_have = SSP_DhKey(ss.priv, ss.rpub, ss.dh);
	ss.st = 3;
	ss.acc_n = 0;
	ss_next();
}

static void ss_check_dh(void)
{
	uint8_t e[16], lk[16], ev[23];
	const uint8_t *a1 = cn.r.addr, *a2 = s_addr;   /* initiator, responder */

	if (!ss.confirmed || ss.st != 5 || !ss.dh_have || (!ss.ea[0] && !ss.ea[1] && !ss.ea[2] && !ss.ea[3]))
		return;
	SSP_F3(ss.dh, ss.rn, ss.n, (const uint8_t *)"\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", ss.rio, a1, a2, e);   /* Ea = f3(DHKey, Na, Nb, 0, IOcapA, A, B) */
	for (int i = 0; i < 16; i++)
		if (e[i] != ss.ea[i]) {
			lmp_not_accepted(ss.tid, 65, 0x05);
			ss_complete(0x05);
			return;
		}
	SSP_F3(ss.dh, ss.n, ss.rn, (const uint8_t *)"\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", ss.io, a2, a1, e);     /* Eb */
	lmp_accepted(ss.tid, 65);
	lmp_send(65, ss.tid, e, 16);
	SSP_F2(ss.dh, ss.rn, ss.n, a1, a2, lk);
	for (int i = 0; i < 16; i++)
		sec.key[i] = lk[i];
	sec.have_key = true;
	sec.mutual = true;
	for (int i = 0; i < 6; i++)
		ev[i] = cn.r.addr[i];
	for (int i = 0; i < 16; i++)
		ev[6 + i] = lk[i];
	ev[22] = 4;                          /* unauthenticated combination key (P-192) */
	ss_complete(0);
	host_event(0x18, ev, 23);
}

void BTCTL_IoCapReply(uint8_t io, uint8_t oob, uint8_t auth)
{
	uint8_t b[4];

	if (ss.init && ss.st == 11) {        /* we start: our capabilities go first */
		ss.io[0] = io; ss.io[1] = oob; ss.io[2] = auth;
		b[0] = 25; b[1] = io; b[2] = oob; b[3] = auth;
		lmp_send(127, 0, b, 4);
		ss.st = 12;
		return;
	}
	if (ss.st != 1)
		return;
	ss.io[0] = io; ss.io[1] = oob; ss.io[2] = auth;
	b[0] = 26; b[1] = io; b[2] = oob; b[3] = auth;
	lmp_send(127, ss.tid, b, 4);
	ss.st = 2;
}

void BTCTL_IoCapNeg(uint8_t reason)
{
	uint8_t b[4] = { 2, 127, 25, reason };

	if (ss.st != 1)
		return;
	b[0] = 2;
	lmp_send(127, ss.tid, b, 4);          /* LMP_not_accepted_ext */
	ss_complete(reason);
}

void BTCTL_Confirm(bool yes)
{
	if (ss.init && ss.st == 17) {
		uint8_t e[16];

		if (!yes) {
			uint8_t b[1] = { 27 };

			lmp_send(127, 0, b, 1);
			ss_complete(0x05);
			return;
		}
		SSP_F3(ss.dh, ss.n, ss.rn, (const uint8_t *)"\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", ss.io, s_addr, cn.r.addr, e);   /* Ea = f3(DHKey, Na, Nb, 0, IOcapA, A, B) */
		lmp_send(65, 0, e, 16);
		ss.st = 18;
		return;
	}
	if (ss.st != 5)
		return;
	if (!yes) {
		uint8_t b[1] = { 27 };           /* numeric_comparison_failed */

		lmp_send(127, 1, b, 1);
		ss_complete(0x05);
		return;
	}
	ss.confirmed = true;
	ss_check_dh();
}

static void ss_rx(uint8_t op, uint8_t tid, const uint8_t *d, uint8_t n)
{
	switch (op) {
	case 61:                             /* encapsulated header: major, minor, length */
		if ((ss.st != 2 && !(ss.init && ss.st == 14)) || n < 4u || d[1] != 1u || d[3] != 48u) {
			lmp_not_accepted(tid, 61, 0x05);
			break;
		}
		ss.rx_n = 0;
		lmp_accepted(tid, 61);
		break;
	case 62:                             /* 16 bytes of the key */
		if ((ss.st != 2 && !(ss.init && ss.st == 14)) || n < 17u || ss.rx_n > 2u)
			break;
		for (int i = 0; i < 16; i++)
			ss.rpub[16 * ss.rx_n + i] = d[1 + i];
		ss.rx_n++;
		lmp_accepted(tid, 62);
		if (ss.rx_n == 3u) {
			if (ss.init)
				ss.dh_due = true;
			else
				ss.keys_due = true;      /* done from the tick: the key math takes a while */
		}
		break;
	case 63:                             /* the commitment (we started): now our nonce */
		if (!ss.init || ss.st != 15 || n < 17u)
			break;
		for (int i = 0; i < 16; i++)
			ss.cb[i] = d[1 + i];
		BTCTL_Random(ss.n, 16);
		lmp_send(64, 0, ss.n, 16);
		ss.st = 16;
		break;
	case 64:                             /* Na */
		if (ss.init) {                   /* we started: this is Nb; check the commitment */
			uint8_t c[16];
			uint32_t v;
			uint8_t e[10];

			if (ss.st != 16 || n < 17u)
				break;
			for (int i = 0; i < 16; i++)
				ss.rn[i] = d[1 + i];
			SSP_F1(ss.rpub, ss.pub, ss.rn, 0, c);
			for (int i = 0; i < 16; i++)
				if (c[i] != ss.cb[i]) {
					lmp_not_accepted(tid, 64, 0x05);
					ss_complete(0x05);
					return;
				}
			lmp_accepted(tid, 64);
			v = SSP_G(ss.pub, ss.rpub, ss.n, ss.rn) % 1000000u;   /* g(PKa, PKb, Na, Nb) */
			for (int i = 0; i < 6; i++)
				e[i] = cn.r.addr[i];
			e[6] = (uint8_t)v; e[7] = (uint8_t)(v >> 8); e[8] = (uint8_t)(v >> 16); e[9] = (uint8_t)(v >> 24);
			ss.st = 17;
			host_event(0x33, e, 10);
			break;
		}
		if (ss.st != 3 || n < 17u)
			break;
		for (int i = 0; i < 16; i++)
			ss.rn[i] = d[1 + i];
		lmp_accepted(tid, 64);
		lmp_send(64, tid, ss.n, 16);     /* Nb */
		ss.st = 5;
		{
			uint8_t e[10];
			uint32_t v = SSP_G(ss.rpub, ss.pub, ss.rn, ss.n) % 1000000u;   /* g(PKa, PKb, Na, Nb) */

			for (int i = 0; i < 6; i++)
				e[i] = cn.r.addr[i];
			e[6] = (uint8_t)v; e[7] = (uint8_t)(v >> 8); e[8] = (uint8_t)(v >> 16); e[9] = (uint8_t)(v >> 24);
			host_event(0x33, e, 10);     /* User Confirmation Request: the host says yes (BTCTL_Confirm) */
		}
		break;
	case 65:                             /* DHkey check from the initiator */
		if (ss.init) {                   /* we started: this is Eb */
			uint8_t e[16], lk[16], ev[23];

			if (ss.st != 18 || n < 17u)
				break;
			SSP_F3(ss.dh, ss.rn, ss.n, (const uint8_t *)"\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", ss.rio, cn.r.addr, s_addr, e);   /* Eb */
			for (int i = 0; i < 16; i++)
				if (e[i] != d[1 + i]) {
					lmp_not_accepted(tid, 65, 0x05);
					ss_complete(0x05);
					return;
				}
			lmp_accepted(tid, 65);
			SSP_F2(ss.dh, ss.n, ss.rn, s_addr, cn.r.addr, lk);
			for (int i = 0; i < 16; i++)
				sec.key[i] = lk[i];
			sec.have_key = true;
			for (int i = 0; i < 6; i++)
				ev[i] = cn.r.addr[i];
			for (int i = 0; i < 16; i++)
				ev[6 + i] = lk[i];
			ev[22] = 4;
			ss_complete(0);
			host_event(0x18, ev, 23);
			start_our_auth();            /* then we authenticate the peer */
			break;
		}
		if (n < 17u)
			break;
		for (int i = 0; i < 16; i++)
			ss.ea[i] = d[1 + i];
		ss_check_dh();
		break;
	default:
		break;
	}
}

static void ss_ext(uint8_t tid, const uint8_t *d, uint8_t n)
{
	switch (n > 1u ? d[1] : 0) {
	case 25:                             /* io_capability_req: io, oob, auth */
		if (n < 5u || !s_ssp_host) {
			uint8_t b[4] = { 2, 127, 25, 0x19 };

			lmp_send(127, tid, b, 4);
			break;
		}
		if (ss.init && cn.master && ss.st >= 11u && ss.st != 1u) {   /* both sides started: the master's exchange goes on, the slave's is refused */
			uint8_t b[4] = { 2, 127, 25, 0x2A };

			lmp_send(127, tid, b, 4);            /* LMP_not_accepted_ext: different transaction collision */
			break;
		}
		ss_reset();
		ss.tid = tid;
		ss.rio[0] = d[2]; ss.rio[1] = d[3]; ss.rio[2] = d[4];
		ss.st = 1;
		{
			uint8_t e[9];

			for (int i = 0; i < 6; i++)
				e[i] = cn.r.addr[i];
			e[6] = d[2]; e[7] = d[3]; e[8] = d[4];
			host_event(0x32, e, 9);      /* IO Capability Response: what the other side has */
			host_event(0x31, cn.r.addr, 6);   /* IO Capability Request: the host answers with BTCTL_IoCapReply */
		}
		break;
	case 3: {                            /* features_req_ext: page, max page, 8 bytes */
		uint8_t b[11] = { 4, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0 };

		if (n > 2u && d[2] == 1u) {
			b[1] = 1;
			b[3] = s_ssp_host ? 1 : 0;   /* page 1: host supports secure simple pairing */
		} else
			features_get(b + 3);
		trace(0x63, b[1], b[2], b[3], s_ssp_host, 0, 0);
		lmp_send(127, tid, b, 11);
		break;
	}
	case 26:                             /* io_capability_res (we started): io, oob, auth */
		if (!ss.init || ss.st != 12 || n < 5u)
			break;
		ss.rio[0] = d[2]; ss.rio[1] = d[3]; ss.rio[2] = d[4];
		{
			uint8_t e[9];

			for (int i = 0; i < 6; i++)
				e[i] = cn.r.addr[i];
			e[6] = d[2]; e[7] = d[3]; e[8] = d[4];
			host_event(0x32, e, 9);
		}
		ss.keys_due = true;              /* our key is made from the tick */
		ss.st = 13;
		break;
	case 2:                              /* not_accepted_ext: the peer has no secure simple pairing, so the PIN way */
		if (ss.init && n >= 4u && d[2] == 25u) {
			ss_reset();
			sec.st = S_IPIN;
			host_event(0x16, cn.r.addr, 6);
		}
		break;
	case 1:                              /* accepted_ext: nothing waits */
		break;
	case 27:                             /* numeric comparison failed */
		ss_complete(0x05);
		break;
	default:
		{
			uint8_t b[4] = { 2, 127, (uint8_t)(n > 1u ? d[1] : 0), 0x19 };

			lmp_send(127, tid, b, 4);
		}
		break;
	}
}

static void ssi_begin(void)
{
	ss_reset();
	ss.init = true;
	ss.tid = 0;
	ss.st = 11;
	host_event(0x31, cn.r.addr, 6);      /* IO Capability Request: the host answers with BTCTL_IoCapReply */
}

static void ss_tick(void)
{
	if (ss.keys_due && ss.init) {
		uint8_t h[3] = { 1, 1, 48 };

		ss.keys_due = false;
		do {
			BTCTL_Random(ss.priv, 24);
			ss.priv[23] &= 0x7F;
		} while (!SSP_PublicKey(ss.priv, ss.pub));
		ss.acc_n = 0;
		lmp_send(61, 0, h, 3);
	}
	if (ss.dh_due) {
		ss.dh_due = false;
		if (!SSP_PublicKeyValid(ss.rpub)) {
			ss_complete(0x05);
			return;
		}
		ss.dh_have = SSP_DhKey(ss.priv, ss.rpub, ss.dh);
		ss.st = 15;
	}
	if (ss.keys_due) {
		ss.keys_due = false;
		ss_keys_done();
	}
}

void BTCTL_SspMode(uint8_t on) { s_ssp_host = on != 0; }

static void lmp_rx(const uint8_t *d, uint8_t n)
{
	uint8_t op = d[0] >> 1, tid = d[0] & 1u;

	trace(0x60, op, tid, n > 1 ? d[1] : 0, n > 2 ? d[2] : 0, n, 0);
	switch (op) {
	case 37: {                           /* version request */
		uint8_t v[5] = { 4, 0xFF, 0xFF, 0, 0 };

		lmp_send(38, tid, v, 5);
		break;
	}
	case 38:                             /* version response: nothing to do */
	case 40:                             /* features response */
	case 3:                              /* accepted: the master's host connection request, then setup complete */
		if (n >= 2u && (d[1] == 61u || d[1] == 62u))
			ss_next();
		if (n >= 2u && d[1] == 8u && sec.st == S_IIN) {          /* we started the PIN pairing: our half of the combination key */
			uint8_t mine[16];

			BTCTL_Random(sec.rb, 16);
			for (int i = 0; i < 16; i++)
				mine[i] = (uint8_t)(sec.rb[i] ^ sec.kinit[i]);
			lmp_send(9, 0, mine, 16);
			sec.st = S_ICOMB;
		}
		if (n >= 2u && sec.menc && d[1] == 15u) {
			uint8_t sz = 16;

			sec.menc = 2;
			lmp_send(16, 0, &sz, 1);
		} else if (n >= 2u && sec.menc && d[1] == 16u) {
			uint8_t kc[16];
			uint16_t *w = (uint16_t *)(void *)((uint8_t *)cn.f + 60);

			BTCTL_Random(sec.enc_rand, 16);
			function_E3(sec.key, sec.enc_rand, sec.aco, 12, kc);
			for (int i = 0; i < 8; i++)
				w[i] = (uint16_t)(kc[2 * i] | kc[2 * i + 1] << 8);
			sec.menc = 3;
			lmp_send(17, 0, sec.enc_rand, 16);
		} else if (n >= 2u && sec.menc && d[1] == 17u) {
			sec.menc = 0;
			enc_enable(true);
		}
		if (n >= 2u && d[1] == 51u && cn.master && !lk.setup_tx) {
			lmp_send(49, 0, 0, 0);
			lk.setup_tx = true;
			check_up();
		}
		break;
	case 4:
		sec_rx(op, tid, d, n);
		break;
	case 39:                             /* features request */
		{
			uint8_t f[8];

			features_get(f);
			trace(0x62, f[0], f[6], f[7], s_ssp_host, 0, 0);
			lmp_send(40, tid, f, 8);
		}
		break;
	case 1: {                            /* name request: offset */
		uint8_t b[16] = { 0 }, off = n > 1 ? d[1] : 0, nl = 0;

		while (s_name[nl])
			nl++;
		b[0] = off;
		b[1] = nl;
		for (uint8_t i = 0; i < 14u && (unsigned)off + i < nl; i++)
			b[2 + i] = (uint8_t)s_name[off + i];
		lmp_send(2, tid, b, 16);
		break;
	}
	case 31:                             /* incr_power_req: we are at our one power (the peer asks again and again otherwise) */
		lmp_send(33, tid, 0, 0);             /* LMP_max_power */
		break;
	case 32:                             /* decr_power_req */
		lmp_send(34, tid, 0, 0);             /* LMP_min_power */
		break;
	case 33: case 34:                    /* max_power, min_power: the peer is at its limit */
		break;
	case 5: {                            /* clock offset request */
		uint8_t b[2] = { 0, 0 };

		lmp_send(6, tid, b, 2);
		break;
	}
	case 51:                             /* host connection request: the host decides */
		if (lk.state == L_HOSTREQ || lk.state == L_ACCEPTED)
			break;
		lk.host_tid = tid;
		lk.state = L_HOSTREQ;
		{
			uint8_t e[10];

			for (int i = 0; i < 6; i++)
				e[i] = cn.r.addr[i];
			e[6] = (uint8_t)cn.r.cod; e[7] = (uint8_t)(cn.r.cod >> 8); e[8] = (uint8_t)(cn.r.cod >> 16);
			e[9] = 1;
			host_event(0x04, e, 10);
		}
		break;
	case 49:                             /* setup complete */
		lk.setup_rx = true;
		check_up();
		break;
	case 7: {                            /* detach */
		conn_close(n > 1 ? d[1] : 0x13, true);
		break;
	}
	case 45: case 46: case 55:           /* max slot, max slot request, supervision timeout: accepted as they are */
		lmp_accepted(tid, op);
		break;
	case 8: case 9: case 11: case 12: case 15: case 16: case 17: case 18:
		sec_rx(op, tid, d, n);
		break;
	case 61: case 62: case 63: case 64: case 65:
		ss_rx(op, tid, d, n);
		break;
	case 127:
		ss_ext(tid, d, n);
		break;
	default:
		lmp_not_accepted(tid, op, 0x19);   /* unknown LMP PDU */
		break;
	}
}

static void acl_rx(uint8_t llid, const uint8_t *d, uint8_t n)
{
	uint8_t b[4 + PKT_MAX];
	unsigned pb = llid == 2 ? 2u : 1u;

	if (!lk.up)
		return;
	b[0] = (uint8_t)HANDLE;
	b[1] = (uint8_t)(HANDLE >> 8 | pb << 4);
	b[2] = n;
	b[3] = 0;
	for (uint8_t i = 0; i < n; i++)
		b[4 + i] = d[i];
	BTCTL_HostAcl(b, (uint16_t)(4u + n));
}

/* the host's side */
void BTCTL_Accept(void)
{
	if (lk.state != L_HOSTREQ)
		return;
	lk.state = L_ACCEPTED;
	lmp_accepted(lk.host_tid, 51);
	lmp_send(49, 1, 0, 0);
	lk.setup_tx = true;
	check_up();
}

void BTCTL_Reject(uint8_t reason)
{
	if (lk.state != L_HOSTREQ)
		return;
	lmp_not_accepted(lk.host_tid, 51, reason);
	lk.close_at = 1;
	lk.close_reason = 0x16;
}

void BTCTL_Disconnect(uint8_t reason)
{
	uint8_t r = reason;

	if (!cn.up)
		return;
	lmp_send(7, 1, &r, 1);
	lk.close_at = 1;                     /* closed by the tick, soon */
	lk.close_reason = 0x16;
}

/* an HCI ACL packet from the host: handle and flags, length, data. 1: taken */
int BTCTL_AclOut(const uint8_t *pk, uint16_t len)
{
	unsigned pb = (pk[1] >> 4) & 3u;
	uint16_t dl = (uint16_t)(pk[2] | pk[3] << 8), off = 0;
	unsigned need;

	if (!lk.up || (uint16_t)(4u + dl) > len || (pk[0] | (pk[1] & 0x0Fu) << 8) != (int)HANDLE)
		return -1;
	need = (dl + 26u) / 27u;
	local_irq_disable();
	{
		unsigned room = AQN - (uint8_t)(s_acl_h - s_acl_t);

		local_irq_enable();
		if (need > room)
			return -1;
	}
	while (off < dl) {
		uint8_t n = (uint8_t)(dl - off > 27u ? 27u : dl - off);

		if (!pkt_push(s_qacl, AQN, &s_acl_h, &s_acl_t, (uint8_t)(off ? 1 : (pb == 1u ? 1 : 2)), pk + 4 + off, n))
			return -1;
		off = (uint16_t)(off + n);
	}
	return 0;
}

void BTCTL_SetName(const char *name)
{
	unsigned n = 0;

	while (name[n] && n < sizeof s_name - 1u) {
		s_name[n] = name[n];
		n++;
	}
	s_name[n] = 0;
	BTCTL_SetEir(name);
}

/* ------------------------------------------------------------------------------------------------- page (we are the master of a new link) */
/* From the library's __page_enable, page_resume, its timeout and receive code (read, not copied): the page frame sends the slave's access code
 * (an ID packet) in train A and B, the slave answers with an ID, we send our FHS (our address and clock, the LT_ADDR we give it), the slave
 * answers with an ID again, we send a POLL and it answers: the link is up with the master's access code and a clock offset of 0. */
static bool     s_started;
static void windows_close(void);
static void zero(void *p, unsigned n);
enum { MP_OFF, MP_PAGING, MP_DONE };
static struct {
	uint8_t  state, train, sub, lt;
	void    *f;
	uint8_t  addr[6], acc[5], lacc[5];
	uint32_t ab_clkn, deadline;
	uint32_t ticked;                 /* the slot clock at the timer's last interrupt */
	int32_t  clk_offset;
} mp;
static uint8_t s_mfhs[20] __attribute__((aligned(4), section(".bredr_ctl_bulk")));

static void mfhs_fill(void)
{
	const uint8_t *a = s_addr;

	for (int i = 0; i < 4; i++)
		s_mfhs[i] = mp.lacc[i];
	s_mfhs[4] = (uint8_t)((mp.lacc[4] & 3u) | a[0] << 2);
	s_mfhs[5] = (uint8_t)(a[0] >> 6 | a[1] << 2);
	s_mfhs[6] = (uint8_t)(a[1] >> 6 | a[2] << 2);
	s_mfhs[7] = (uint8_t)(a[2] >> 6 | 1u << 4 | 0x80u);
	s_mfhs[8] = a[3];
	s_mfhs[9] = a[4];
	s_mfhs[10] = a[5];
	s_mfhs[11] = (uint8_t)s_cod;
	s_mfhs[12] = (uint8_t)(s_cod >> 8);
	s_mfhs[13] = (uint8_t)(s_cod >> 16);
	s_mfhs[14] = mp.lt & 7u;
	s_mfhs[15] = s_mfhs[16] = s_mfhs[17] = 0;
}

static void mpage_resume(void)
{
	void *f = mp.f;
	unsigned t = F8(f, FR_TXTOG) & 1u;

	mp.sub = 0;
	__write_reg_clkoffset(f, mp.clk_offset);
	__write_reg_bdaddr(f, mp.addr);
	__write_reg_bch(f, mp.acc);
	F8(f, FR_MISCNTL) = 0;
	F16(f, FR_WINCNTL) = 80;
	__write_reg_txptr(f, (int)t, s_mfhs);
	__write_reg_format(f, mp.train, 4);
	__write_reg_linkcntl(f, (int)t, 0x4002);
	__write_reg_linkcntl(f, (int)(t ^ 1u), 0x4001);
	__clean_reg_txempty(f, (int)t);
	__clean_reg_txempty(f, (int)(t ^ 1u));
	__write_reg_txphdr(f, (int)t, 2);
	__write_reg_txphdr(f, (int)(t ^ 1u), 2);
	bredr_bd_frame_enable(f, 0, 1);
	timer_set(18);
}

static void mpage_end(uint8_t status)
{
	timer_remove();
	if (mp.f && status) {
		bredr_bd_frame_disable(mp.f);
		bredr_bd_put_frame(mp.f);
		mp.f = 0;
	}
	mp.state = MP_DONE;
	if (status) {
		uint8_t e[11] = { status, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0 };

		for (int i = 0; i < 6; i++)
			e[3 + i] = mp.addr[i];
		host_event(0x03, e, 11);
	}
}

/* the interrupt: the frame heard something */
static void mpage_rx(void *f)
{
	unsigned t = F8(f, FR_TXTOG) & 1u, ri = (F8(f, FR_RXTOG) & 1u) ^ 1u;
	uint16_t st = F16(f, FR_RXSTAT + 2u * ri);
	uint8_t pkt, fmt;

	if ((st & 15u) != 0u || (st & 0x8000u) == 0)
		return;
	switch (mp.sub) {
	case 0:                              /* the slave answered the page: it gets our FHS */
		timer_set(16);
		pkt = 2;
		fmt = 6;
		break;
	case 1:                              /* it answered the FHS: from here the master's access code and the clock offset 0 */
		__write_reg_clkoffset(f, 0);
		__write_reg_bdaddr(f, s_addr);
		__write_reg_bch(f, mp.lacc);
		F8(f, FR_RXTOG) = 0;
		F16(f, FR_RXSTAT) |= 144u;
		F16(f, FR_RXSTAT + 2) |= 144u;
		timer_set(32);
		pkt = 1;
		fmt = 2;
		break;
	default:
		pkt = 1;
		fmt = 2;
		break;
	}
	mp.sub++;
	__write_reg_lt_addr(f, mp.lt);
	__write_reg_format(f, mp.train, fmt);
	__write_reg_linkcntl(f, (int)t, (int)(pkt | 0x4010u));
	__write_reg_linkcntl(f, (int)(t ^ 1u), (int)(pkt | 0x4000u));
	__clean_reg_txempty(f, (int)t);
	if (mp.sub > 2u) {
		timer_remove();
		F16(f, FR_BUFCNTL) &= 0xF0FFu;
		F16(f, FR_BUFCNTL) |= 0x100u;
		F16(f, FR_BUFCNTL) &= (uint16_t)~0x20u;
		F16(f, FR_BUFCNTL) |= 3u;
		F8(f, FR_TXBUF) |= 1u;
		F8(f, FR_TXBUF + 1) |= 1u;
		mp.state = MP_DONE;
		cn.master = true;
		F16(f, FR_WINCNTL) = (uint16_t)(REG_WINDOW + 20u);
		for (unsigned i = 0; i < sizeof pg.r; i++)
			((uint8_t *)&pg.r)[i] = 0;
		for (int i = 0; i < 6; i++)
			pg.r.addr[i] = mp.addr[i];
		pg.r.lt_addr = mp.lt;
		pg.r.cod = 0x240404u;
		pg.last_signed = 0;
		conn_start(f);
	}
}

/* the timer: a new ID in the next slot pair, the train changes every 2048 slots, the page fails when the time is up */
static void mpage_timeout(void)
{
	void *f = mp.f;
	unsigned t = F8(f, FR_TXTOG) & 1u;
	uint32_t now = READ_SLOT_CLK();

	if ((uint32_t)(now - mp.ab_clkn) > 3072u && (uint32_t)(now - mp.ab_clkn) < 0x4000000u) {
		mp.ab_clkn = now;
		mp.train ^= 1u;
	}
	mp.sub = 0;
	mp.ticked = now;
	__write_reg_format(f, mp.train, 4);
	__write_reg_linkcntl(f, (int)t, 0x4002);
	__clean_reg_txempty(f, (int)t);
	__write_reg_txphdr(f, (int)t, 2);
	timer_set(18);
	if ((int32_t)(now - mp.deadline) > 0 && (int32_t)(now - mp.deadline) < 0x2000000)
		mpage_end(0x04);                 /* page timeout */
}

/* HCI Create Connection: addr least significant byte first, clk_offset as a clock offset (0 when unknown) */
int BTCTL_Page(const uint8_t addr[6], int32_t clk_offset)
{
	void *f;

	if (cn.up && !lk.up && mp.state != MP_PAGING)
		conn_close(0x16, false);         /* a link that came up at the radio level and never finished its set-up (the other side did not answer): drop it, the call is newer */
	if (mp.state == MP_PAGING || cn.up || !s_started) {
		trace(0x43, mp.state, cn.up, s_started, lk.up, 0, 0);
		return -1;
	}
	BTCTL_InquiryCancel();                /* a call ends a search */
	windows_close();
	f = bredr_bd_get_frame();
	if (!f && pg.f && !cn.up) {          /* the page scan holds the last frame: give it up for the call (the tick arms it again) */
		if (pg.state == PG_SCANNING)
			page_suspend();
		bredr_bd_put_frame(pg.f);
		pg.f = 0;
		pg.state = PG_OFF;
		f = bredr_bd_get_frame();
	}
	if (!f)
		return -2;
	for (unsigned i = 0; i < sizeof mp; i++)
		((uint8_t *)&mp)[i] = 0;
	mp.f = f;
	for (int i = 0; i < 6; i++)
		mp.addr[i] = addr[i];
	__get_access_addr(mp.acc, mp.addr);
	__get_access_addr(mp.lacc, s_addr);
	mp.lt = 1;
	mp.clk_offset = clk_offset;
	mp.ab_clkn = READ_SLOT_CLK();
	mp.deadline = mp.ab_clkn + 32000u;           /* 20 s in 0.625 ms slots: a device whose clock we do not know can need several scan windows */
	__write_reg_lmprxptr(f, 0, s_fhsrx);
	__write_reg_lmprxptr(f, 1, s_fhsrx);
	__write_reg_rxptr(f, 0, s_fhsrx);
	__write_reg_rxptr(f, 1, s_fhsrx);
	mfhs_fill();
	mp.ticked = mp.ab_clkn;
	mp.state = MP_PAGING;
	cn.master = true;
	mpage_resume();
	return 0;
}

/* ------------------------------------------------------------------------------------------------- inquiry (we look for devices) */
/* From the library's link_inquiry_enable, its timeout and receive code (read, not copied): one frame sends the general inquiry ID packet
 * over and over (format 8, the inquiry access code), the other train every 4096 slots. A device in inquiry scan answers with an FHS packet
 * (its address, class and clock) and, when the FHS says so, an extended response with its name. Results are queued by the interrupt and
 * given to the host from the main loop. */
#define IQ_SEEN  12u                     /* devices told once each in one search */
#define IQ_Q     4u
#define IQ_NAME  20u
#define IQ_EIR   260u                    /* an extended response is at most 240 bytes */
#define REG_BULKRX (*(volatile uint32_t *)0x1C00C4u)     /* where a long packet is received, from the base below; bit 31: on */
#define REG_BDBASE (*(volatile uint32_t *)0x1CFC44u)

typedef struct { uint8_t addr[6]; uint8_t sr, cod[3], name_n; uint16_t clk; char name[IQ_NAME]; } Found_t;

static struct {
	uint8_t  state, sub, train;         /* state: 0 off, 1 searching, 2 ended (the host is not told yet) */
	void    *f;
	uint32_t ab_clkn, deadline;
	uint8_t  seen_n, num_max;
	uint16_t named;                     /* a bit per device of seen[]: told with its name */
	uint8_t  seen[IQ_SEEN][6];
	Found_t  cur;                       /* an FHS waiting for its extended response */
	Found_t  q[IQ_Q];
	volatile uint8_t qh, qt;
} iq __attribute__((section(".btram.bss")));
static uint8_t s_eir[IQ_EIR] __attribute__((aligned(4), section(".bredr_ctl_bulk")));

static void iq_end(void)
{
	timer_remove();
	REG_BULKRX &= ~0x80000000u;
	if (iq.f) {
		bredr_bd_frame_disable(iq.f);
		REG_CTL |= 0x80000000u;
		bredr_bd_put_frame(iq.f);
		iq.f = 0;
	}
}

static void iq_listen(void)                /* one more round of IDs */
{
	for (unsigned i = 0; i < IQ_EIR; i++)
		s_eir[i] = 0;
	iq.sub = 0;
	REG_BULKRX = ((uint32_t)(uintptr_t)s_eir - REG_BDBASE) | 0x80000000u;
	timer_set(18);
}

static void iq_report(void)
{
	Found_t *c = &iq.cur;

	iq.sub = 2;
	for (unsigned k = 0; k < iq.seen_n; k++) {
		unsigned j = 0;

		while (j < 6u && iq.seen[k][j] == c->addr[j])
			j++;
		if (j == 6u) {
			if (!c->name_n || (iq.named & 1u << k) || (uint8_t)(iq.qh - iq.qt) >= IQ_Q)
				return;                  /* told already */
			iq.named |= (uint16_t)(1u << k);   /* told before without its name: once more, with it */
			iq.q[iq.qh % IQ_Q] = *c;
			iq.qh++;
			return;
		}
	}
	if (iq.seen_n >= iq.num_max || (uint8_t)(iq.qh - iq.qt) >= IQ_Q)
		return;
	for (unsigned j = 0; j < 6; j++)
		iq.seen[iq.seen_n][j] = c->addr[j];
	if (c->name_n)
		iq.named |= (uint16_t)(1u << iq.seen_n);
	iq.seen_n++;
	iq.q[iq.qh % IQ_Q] = *c;
	iq.qh++;
}

/* the name out of an extended response: length, type (8 short name, 9 whole name), data */
static void iq_name(const uint8_t *d, unsigned n)
{
	for (unsigned i = 0; i + 2u <= n && d[i]; i += d[i] + 1u) {
		unsigned len = d[i] - 1u;

		if (d[i + 1u] != 8u && d[i + 1u] != 9u)
			continue;
		if (i + 2u + len > n)
			len = n - i - 2u;
		if (len > IQ_NAME)
			len = IQ_NAME;
		for (unsigned k = 0; k < len; k++)
			iq.cur.name[k] = (char)d[i + 2u + k];
		iq.cur.name_n = (uint8_t)len;
		return;
	}
}

static void iq_rx(void *f)
{
	unsigned ri = (F8(f, FR_RXTOG) & 1u) ^ 1u;
	uint16_t st = F16(f, FR_RXSTAT + 2u * ri);
	unsigned type = st & 15u, len = (F16(f, FR_RXPHDR + 2u * ri) >> 3) & 0x3FFu;

	if ((st & 0x8000u) == 0 || iq.sub == 2u)
		return;
	if (iq.sub == 0u) {
		Remote_t r;

		if (type != 2u)
			return;
		remote_parse(&r, s_eir);         /* the reply lands with the long packets, not in the LMP buffer (seen on a radio) */
		if (!(r.addr[0] | r.addr[1] | r.addr[2] | r.addr[3] | r.addr[4] | r.addr[5]))
			return;                      /* an empty buffer, no reply */
		for (unsigned i = 0; i < 6; i++)
			iq.cur.addr[i] = r.addr[i];
		iq.cur.sr = r.sr;
		iq.cur.cod[0] = (uint8_t)r.cod;
		iq.cur.cod[1] = (uint8_t)(r.cod >> 8);
		iq.cur.cod[2] = (uint8_t)(r.cod >> 16);
		iq.cur.clk = (uint16_t)(r.clkn >> 2);
		iq.cur.name_n = 0;
		if (r.eir) {
			iq.sub = 1;
			timer_set(8);
			return;
		}
	} else if (type == 3u || type == 4u || type == 10u || type == 11u || type == 14u || type == 15u)
		iq_name(s_eir, len < IQ_EIR ? len : IQ_EIR);
	REG_BULKRX &= ~0x80000000u;
	iq_report();
	timer_set(512);                      /* the others that heard the same ID answer in a while */
}

static void iq_timeout(void)
{
	uint32_t now = READ_SLOT_CLK();

	if (iq.sub == 1u) {                  /* the extended response did not come: the device without a name */
		REG_BULKRX &= ~0x80000000u;
		iq_report();
		timer_set(512);
		return;
	}
	if ((uint32_t)(now - iq.ab_clkn) > 4096u && (uint32_t)(now - iq.ab_clkn) < 0x4000000u) {
		iq.ab_clkn = now;
		iq.train ^= 1u;
		__write_reg_format(iq.f, iq.train, 8);
	}
	if ((int32_t)(now - iq.deadline) > 0 && (int32_t)(now - iq.deadline) < 0x2000000) {
		iq.state = 2;
		iq_end();
		return;
	}
	iq_listen();
}

/* HCI Inquiry: len in units of 1.28 s, num the most devices to report (0: as many as fit) */
int BTCTL_Inquiry(uint8_t len, uint8_t num)
{
	void *f;

	if (iq.state == 1u || mp.state == MP_PAGING || cn.up || !s_started || !len)
		return -1;
	windows_close();
	f = bredr_bd_get_frame();
	if (!f && pg.f) {                    /* a scan holds the last frame: give it up (the tick arms it again) */
		bredr_bd_put_frame(pg.f);
		pg.f = 0;
		pg.state = PG_OFF;
		f = bredr_bd_get_frame();
	}
	if (!f && s_inq) {
		bredr_bd_put_frame(s_inq);
		s_inq = 0;
		f = bredr_bd_get_frame();
	}
	if (!f)
		return -2;
	zero(&iq, sizeof iq);
	iq.f = f;
	iq.state = 1;
	iq.num_max = num && num < IQ_SEEN ? num : IQ_SEEN;
	iq.ab_clkn = READ_SLOT_CLK();
	iq.deadline = iq.ab_clkn + (uint32_t)len * 2048u;
	F8(f, FR_MISCNTL) = 0;
	F16(f, FR_WINCNTL) = 70;
	F16(f, FR_BITOFF) = 0;
	__write_reg_lmprxptr(f, 0, s_fhsrx);
	__write_reg_lmprxptr(f, 1, s_fhsrx);
	__write_reg_rxptr(f, 0, s_eir);
	__write_reg_rxptr(f, 1, s_eir);
	__write_reg_clkoffset(f, 0);
	__write_reg_bdaddr(f, GIAC_LAP);
	__write_reg_bch(f, GIAC_BCH);
	__write_reg_format(f, iq.train, 8);
	__write_reg_linkcntl(f, (int)(F8(f, FR_TXTOG) & 1u), 0x4000);
	bredr_bd_frame_enable(f, 0, 1);
	iq_listen();
	return 0;
}

void BTCTL_InquiryCancel(void)
{
	if (iq.state != 1u)
		return;
	local_irq_disable();
	iq_end();
	iq.state = 0;
	local_irq_enable();
}

/* the host is gone (the app closed): nothing of it stays behind, or the next one finds a link it knows nothing of */
void BTCTL_Stop(void)
{
	uint8_t r = 0x13;                     /* the user ended the connection */

	BTCTL_InquiryCancel();
	BTCTL_ScanEnable(0);
	if (mp.state == MP_PAGING) {
		local_irq_disable();
		mpage_end(0x16);
		local_irq_enable();
	}
	if (cn.up) {
		uint32_t t = READ_SLOT_CLK();

		lmp_send(7, 1, &r, 1);            /* LMP_detach, and some slots for it to go out */
		while ((uint32_t)(READ_SLOT_CLK() - t) < 40u)
			;
		conn_close(0x16, false);
	}
}

/* from the main loop: the results as Extended Inquiry Result events (the name is the only element), then Inquiry Complete */
static void iq_tick(void)
{
	while (iq.qt != iq.qh) {
		const Found_t *d = &iq.q[iq.qt % IQ_Q];
		uint8_t e[17 + IQ_NAME];
		uint8_t n = 15;

		e[0] = 1;
		for (unsigned i = 0; i < 6; i++)
			e[1 + i] = d->addr[i];
		e[7] = d->sr;
		e[8] = 0;
		e[9] = d->cod[0];
		e[10] = d->cod[1];
		e[11] = d->cod[2];
		e[12] = (uint8_t)d->clk;
		e[13] = (uint8_t)(d->clk >> 8);
		e[14] = 0;                       /* signal strength: not measured */
		if (d->name_n) {
			e[15] = (uint8_t)(d->name_n + 1u);
			e[16] = 9;
			for (unsigned i = 0; i < d->name_n; i++)
				e[17 + i] = (uint8_t)d->name[i];
			n = (uint8_t)(17u + d->name_n);
		}
		iq.qt++;
		host_event(0x2F, e, n);
	}
	if (iq.state == 2u && iq.qt == iq.qh) {
		uint8_t ok = 0;

		iq.state = 0;
		host_event(0x01, &ok, 1);
	}
}

/* ------------------------------------------------------------------------------------------------- the interrupt: the hardware layer calls these two */
void bredr_link_rx_irq_handler(void *frame)
{
	if (iq.state == 1u && frame == iq.f)
		iq_rx(frame);
	else if (mp.state == MP_PAGING && frame == mp.f)
		mpage_rx(frame);
	else if (pg.f && frame == pg.f && pg.state == PG_SCANNING)
		page_rx(frame);
	else if (cn.up && frame == cn.f)
		conn_rx(frame);
}

void bredr_link_timeout_irq_handler(void)
{
	if (iq.state == 1u)
		iq_timeout();
	else if (mp.state == MP_PAGING)
		mpage_timeout();
	else if (pg.state == PG_SCANNING)
		page_timeout();
}

/* the library's RF code calls this after a PLL change; its only job was to reset the compensation of the library's own classic links */
void bredr_pll_comp_ext_reset(void) { }
void bredr_link_reset_power(void) { }

/* the library's RF code stops the classic frames while it retunes the radio (en 0) and starts them again (en 1) */
void bredr_frame_suspend_control(uint8_t en)
{
	if (!cn.up || !cn.f)
		return;
	if (!en)
		bredr_bd_frame_disable(cn.f);
	else
		bredr_bd_frame_enable(cn.f, (uint8_t)(__read_reg_clkoffset(cn.f) & 1), 1);
}
void bredr_link_check_frame_used(void) { }   /* the library's log of which frames its own links hold */

extern uint8_t  bt_get_pwr_max_level(void);
extern uint32_t bt_get_txpwr_tb(uint8_t step);
extern uint32_t bt_get_txset_tb(uint8_t step);
extern uint8_t  rf[];                    /* common_rf_param: byte 1 is the power step the application chose (0xFF: none) */

/* the transmit power words of a frame for a power step (the library's own does the same) */
void bredr_normal_pwr_set(void *frame, uint8_t step)
{
	uint8_t chosen = rf[1];

	if (chosen != 0xFFu)
		step = chosen;
	if (step > bt_get_pwr_max_level())
		step = bt_get_pwr_max_level();
	F32(frame, 108) = bt_get_txpwr_tb(step);     /* TXPWER */
	F32(frame, 116) = bt_get_txset_tb(step);     /* TXSET */
}   /* sets the library's own classic frames to full power: ours keep what the frame had */

/* ------------------------------------------------------------------------------------------------- scan windows */
static uint8_t  s_scan;                  /* the HCI scan enable bits: 1 inquiry scan, 2 page scan */
static uint32_t s_edge;                  /* when the window changes next (ms) */

static void zero(void *p, unsigned n)
{
	uint8_t *b = p;

	while (n--)
		*b++ = 0;
}

/* The Bluetooth RAM is cleared at every start of Bluetooth (bt_le.c), these variables are in the main RAM: clear them with it */

void BTCTL_Reset(void)
{
	s_inq = 0;
	s_inq_on = false;
	s_phase = 0;
	zero(&pg, sizeof pg);
	zero(&mp, sizeof mp);
	s_pg_clkn = 0;
	zero(&lk, sizeof lk);
	zero(&cn, sizeof cn);
	s_rx_h = s_rx_t = s_lmp_h = s_lmp_t = s_acl_h = s_acl_t = 0;
	s_win = 0;
	zero(&sec, sizeof sec);
	s_ssp_host = false;
	s_scan = 0;
	zero(&iq, sizeof iq);
	s_edge = 0;
	s_started = false;
}

void BTCTL_Start(const uint8_t addr[6], uint32_t cod)
{
	if (s_started)
		return;
	s_started = true;
	BTCTL_Init(addr, cod);
}

static void windows_close(void)
{
	if (s_win == 1)
		BTCTL_InquiryWindow(false);
	else if (s_win == 2 && pg.state == PG_SCANNING)
		page_suspend();
	s_win = 0;
}

void BTCTL_ScanEnable(uint8_t bits)
{
	s_scan = bits;
	if (!bits && iq.state != 1u)
		windows_close();
}

/* from the main loop: windows of 24 ms for each kind of scan that is on; a page in progress is left to finish */
static void conn_tick(uint32_t now)
{
	ss_tick();
	if (sec.menc == 3u && !sec.enc_on) {   /* we sent start_encryption_req: some controllers switch encryption on before they answer, and then the answer cannot be read */
		if (!s_enc_t)
			s_enc_t = (now + 250u) | 1u;
		else if ((int32_t)(now - s_enc_t) >= 0) {
			s_enc_t = 0;
			sec.menc = 0;
			enc_enable(true);
		}
	} else
		s_enc_t = 0;
	if (s_auth_pending) {
		if (!s_auth_at)
			s_auth_at = (now + 1500u) | 1u;
		else if ((int32_t)(now - s_auth_at) >= 0) {
			s_auth_pending = false;
			s_auth_at = 0;
			auth_run();
		}
	}
	if (cn.master && !lk.m_req) {
		lk.m_req = true;
		lmp_send(51, 0, 0, 0);         /* LMP_host_connection_req: the slave's host accepts, then both sides send setup complete */
	}
	while (s_rx_h != s_rx_t) {
		Pkt_t p;

		local_irq_disable();
		p = s_qrx[s_rx_t % QN];
		s_rx_t++;
		local_irq_enable();
		lk.last_rx = now;
		if (p.llid == 3)
			lmp_rx(p.d, p.len);
		else
			acl_rx(p.llid, p.d, p.len);
		if (!cn.up)
			return;
	}
	if (lk.state == L_NONE && cn.rx_count)
		lk.state = L_LMP;
	if (sec.enc_at) {
		if (sec.enc_at == 1)
			sec.enc_at = now + 30u;
		else if ((int32_t)(now - sec.enc_at) >= 0) {
			sec.enc_at = 0;
			enc_enable(true);
		}
	}
	if (sec.enc_ask && !sec.enc_on && lk.up) {
		static uint32_t asked;

		if (!asked)
			asked = now + 5000u;             /* a phone starts it itself: asking early collides with it (reason 0x2A) */
		else if ((int32_t)(now - asked) >= 0) {
			uint8_t one = 1;

			sec.enc_ask = false;
			asked = 0;
			lmp_send(15, 1, &one, 1);    /* the master has not started it: ask for it */
		}
	}
	if (lk.close_at) {
		if (lk.close_at == 1)
			lk.close_at = now + 150u;
		else if ((int32_t)(now - lk.close_at) >= 0)
			conn_close(lk.close_reason, true);
	}
	{
		static uint32_t prev;

		if (now - prev > 1000u)              /* the main loop was held (the key arithmetic of a pairing takes seconds): that is not silence from the other side */
			lk.last_rx = now;
		prev = now;
	}
	if (cn.rx_count != lk.rx_seen) {
		lk.rx_seen = cn.rx_count;
		lk.last_rx = now;
	} else if (now - lk.last_rx > 6000u)
		conn_close(0x08, true);          /* connection timeout */
}

/* The page runs on the radio block's one timer. Seen on a radio: its interrupt stopped coming part-way through a page, which
 * left the controller paging for ever, refusing every later call and search until a restart. */
static void page_watch(void)
{
	local_irq_disable();
	if (mp.state == MP_PAGING) {
		uint32_t now = READ_SLOT_CLK(), quiet = now - mp.ticked;

		if (quiet > 3200u && quiet < 0x4000000u)   /* 2 s without the timer: end it as a page that timed out, the host calls again */
			mpage_end(0x04);
	}
	local_irq_enable();
}

void BTCTL_Tick(uint32_t now)
{
	if (cn.up) {
		conn_tick(now);
		return;
	}
	iq_tick();
	page_watch();
	if (iq.state == 1u || mp.state == MP_PAGING || !s_started || !s_scan)
		return;
	if (pg.state == PG_SCANNING && pg.sub != 0)
		return;
	if ((int32_t)(now - s_edge) < 0)
		return;
	windows_close();
	s_edge = now + 24u;
	if ((s_scan & 2u) && (s_win == 0) && (!(s_scan & 1u) || (now >> 5 & 1u))) {
		if (page_arm()) {
			page_resume();
			s_win = 2;
			return;
		}
	}
	if (s_scan & 1u) {
		BTCTL_InquiryWindow(true);
		s_win = 1;
	}
}

#endif /* BT_CLASSIC_ENABLE */

#endif /* BT_CLASSIC_ENABLE */
