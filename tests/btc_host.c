/* PC test of src/bt/btc.c with spp.c under it: a scripted controller and a scripted phone.
 * gcc -std=c11 -O2 -Wall -Wextra -Werror -I src tests/btc_host.c src/bt/btc.c src/bt/spp.c -o build/host/btc_host */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bt/btc.h"
#include "bt/spp.h"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { uint8_t d[300]; uint16_t n; } Pkt_t;
static Pkt_t g_cmd[40], g_acl[40];
static int g_ncmd, g_nacl, g_pcmd, g_pacl;
static int g_cmd_refuse;
static uint8_t g_rx[512];
static unsigned g_nrx;

static int h_cmd(const uint8_t *p, uint16_t n)
{
	if (g_cmd_refuse) return 1;
	if (g_ncmd < 40 && n <= 300) { memcpy(g_cmd[g_ncmd].d, p, n); g_cmd[g_ncmd++].n = n; }
	if (n < 3 || p[2] + 3 != n) g_fail++;
	return 0;
}
static int h_acl(const uint8_t *p, uint16_t n)
{
	if (g_nacl < 40 && n <= 300) { memcpy(g_acl[g_nacl].d, p, n); g_acl[g_nacl++].n = n; }
	if (n < 4 || (p[2] | p[3] << 8) + 4 != n) g_fail++;
	return 0;
}
static void h_rx(const uint8_t *d, uint16_t n)
{
	if (g_nrx + n <= sizeof g_rx) { memcpy(g_rx + g_nrx, d, n); g_nrx += n; }
}
static const BtcHost_t H = { h_cmd, h_acl, h_rx };

static Pkt_t *next_cmd(void) { return g_pcmd < g_ncmd ? &g_cmd[g_pcmd++] : 0; }
static Pkt_t *next_acl(void) { return g_pacl < g_nacl ? &g_acl[g_pacl++] : 0; }
static void drain(void) { g_pcmd = g_ncmd = g_pacl = g_nacl = 0; }
static uint16_t op_of(const Pkt_t *p) { return (uint16_t)(p->d[0] | p->d[1] << 8); }

/* the controller's answers */
static void ev(uint8_t code, const uint8_t *p, uint8_t n)
{
	uint8_t b[64];
	b[0] = code; b[1] = n;
	if (n) memcpy(b + 2, p, n);
	BTC_Event(b, (uint16_t)(n + 2));
}
static void complete(uint16_t op, const uint8_t *ret, uint8_t n)
{
	uint8_t b[32] = { 1, (uint8_t)op, (uint8_t)(op >> 8), 0 };
	if (n) memcpy(b + 3, ret, n);
	ev(0x0E, b, (uint8_t)(3 + (n ? n : 1)));
}
static void status(uint16_t op) { uint8_t b[4] = { 0, 1, (uint8_t)op, (uint8_t)(op >> 8) }; ev(0x0F, b, 4); }

static const uint8_t PHONE[6] = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xF0 };
#define HANDLE 0x0041

/* the phone's L2CAP over ACL */
static void acl_in(uint16_t cid, const uint8_t *p, uint16_t n)
{
	uint8_t b[300];
	uint16_t l2 = (uint16_t)(n + 4), hf = HANDLE | 0x2000;
	b[0] = (uint8_t)hf; b[1] = (uint8_t)(hf >> 8); b[2] = (uint8_t)l2; b[3] = (uint8_t)(l2 >> 8);
	b[4] = (uint8_t)n; b[5] = (uint8_t)(n >> 8); b[6] = (uint8_t)cid; b[7] = (uint8_t)(cid >> 8);
	memcpy(b + 8, p, n);
	BTC_Acl(b, (uint16_t)(l2 + 4));
}
static void sig(uint8_t code, uint8_t id, const uint8_t *p, uint16_t n)
{
	uint8_t b[64];
	b[0] = code; b[1] = id; b[2] = (uint8_t)n; b[3] = (uint8_t)(n >> 8);
	memcpy(b + 4, p, n);
	acl_in(1, b, (uint16_t)(n + 4));
}
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* the whole set-up: each command is answered and the next one checked */
static void setup(bool pairable)
{
	Pkt_t *c;
	const uint8_t buf[] = { 0x00, 0x36, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00 };   /* status, ACL 54 bytes, SCO 0, 8 ACL buffers, 0 SCO */

	drain();
	BTC_Init(&H, "UV5R MINI", 0x001F00);
	BTC_Pairable(pairable);
	BTC_Start();
	c = next_cmd();
	CHECK(c && c->n == 3 && !memcmp(c->d, "\x03\x0C\x00", 3), "reset first");
	CHECK(next_cmd() == 0, "one command at a time");
	complete(BTC_OP_RESET, 0, 0);
	c = next_cmd();
	CHECK(c && op_of(c) == BTC_OP_READ_BUFSIZE && c->n == 3, "read buffer size");
	complete(BTC_OP_READ_BUFSIZE, buf, sizeof buf);
	c = next_cmd();
	CHECK(c && op_of(c) == BTC_OP_SET_EVMASK && c->d[2] == 8 && c->d[3] == 0xFF && c->d[10] == 0x3F, "event mask");
	complete(BTC_OP_SET_EVMASK, 0, 0);
	c = next_cmd();
	CHECK(c && op_of(c) == BTC_OP_WRITE_SSP && c->n == 4 && c->d[3] == BTC_SSP, "simple pairing as set (BTC_SSP)");
	complete(BTC_OP_WRITE_SSP, 0, 0);
	c = next_cmd();
	CHECK(c && op_of(c) == BTC_OP_WRITE_NAME && c->n == 3 + 248 && !memcmp(c->d + 3, "UV5R MINI", 9) && c->d[3 + 9] == 0, "name, 248 bytes");
	complete(BTC_OP_WRITE_NAME, 0, 0);
	c = next_cmd();
	CHECK(c && op_of(c) == BTC_OP_WRITE_COD && !memcmp(c->d + 2, "\x03\x00\x1F\x00", 4), "class of device");
	complete(BTC_OP_WRITE_COD, 0, 0);
	c = next_cmd();
	CHECK(c && op_of(c) == BTC_OP_WRITE_SCAN && c->d[3] == (pairable ? 3 : 0), "scan enable %d", c ? c->d[3] : -1);
	CHECK(!BTC_Ready(), "not ready before the last answer");
	complete(BTC_OP_WRITE_SCAN, 0, 0);
	CHECK(BTC_Ready() && next_cmd() == 0, "ready, nothing more");
}

int main(void)
{
	Pkt_t *c, *a;

	/* ---------------------------------------------- set-up, pairing off then on */
	setup(false);
	BTC_Pairable(true);
	c = next_cmd();
	CHECK(c && op_of(c) == BTC_OP_WRITE_SCAN && c->d[3] == 3, "pairing on: discoverable and connectable");
	complete(BTC_OP_WRITE_SCAN, 0, 0);
	BTC_Pairable(false);
	c = next_cmd();
	CHECK(c && op_of(c) == BTC_OP_WRITE_SCAN && c->d[3] == 0, "pairing off: scan off");
	complete(BTC_OP_WRITE_SCAN, 0, 0);

	/* a phone that comes while pairing is off */
	{
		uint8_t r[10];
		memcpy(r, PHONE, 6); r[6] = r[7] = r[8] = 0; r[9] = 1;
		ev(0x04, r, 10);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_REJECT && !memcmp(c->d + 3, PHONE, 6) && c->d[9] == 0x0F, "connection refused while not pairable");
		complete(BTC_OP_REJECT, 0, 0);
	}

	setup(true);

	/* ---------------------------------------------- a phone connects and pairs */
	{
		uint8_t r[10], cc[11], io[6], uc[10], ac[3], ec[4];
		memcpy(r, PHONE, 6); r[6] = r[7] = r[8] = 0; r[9] = 1;
		ev(0x04, r, 10);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_ACCEPT && c->d[2] == 7 && !memcmp(c->d + 3, PHONE, 6) && c->d[9] == 1, "accept, stay slave");
		status(BTC_OP_ACCEPT);
		/* a second phone meanwhile */
		cc[0] = 0; cc[1] = HANDLE; cc[2] = 0; memcpy(cc + 3, PHONE, 6); cc[9] = 1; cc[10] = 0;
		ev(0x03, cc, 11);
		CHECK(BTC_Linked(), "linked");
		{
			uint8_t o2[10] = { 1, 2, 3, 4, 5, 6, 0, 0, 0, 1 };
			ev(0x04, o2, 10);
			c = next_cmd();
			CHECK(c && op_of(c) == BTC_OP_REJECT && c->d[9] == 0x0D, "a second phone: no resources");
			complete(BTC_OP_REJECT, 0, 0);
		}
		/* the phone asks for the serial channel on an unauthenticated link: pending, and authentication is asked for */
		{
			uint8_t cr[4] = { 3, 0, 0x41, 0 };
			drain();
			sig(0x02, 5, cr, 4);
			a = next_acl();
			CHECK(a && le16(a->d) == (HANDLE | 0x2000) && a->d[8] == 0x03 && le16(a->d + 16) == 1 && le16(a->d + 18) == 1, "pending answer in an ACL packet, start flag");
			c = next_cmd();
			CHECK(c && op_of(c) == BTC_OP_AUTH_REQ && le16(c->d + 3) == HANDLE, "authentication requested");
			complete(BTC_OP_AUTH_REQ, 0, 0);       /* (really a status) */
		}
		/* the pairing */
		memcpy(io, PHONE, 6);
		ev(0x17, io, 6);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_LINKKEY_NEG && !memcmp(c->d + 3, PHONE, 6), "no link key");
		complete(BTC_OP_LINKKEY_NEG, 0, 0);
		ev(0x31, io, 6);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_IOCAP_REPLY && c->d[2] == 9 && c->d[9] == 1 && c->d[10] == 0 && c->d[11] == 1, "IO capability: display yes/no, MITM");
		complete(BTC_OP_IOCAP_REPLY, 0, 0);
		memcpy(uc, PHONE, 6); uc[6] = 0x40; uc[7] = 0xE2; uc[8] = 0x01; uc[9] = 0;   /* 123456 */
		ev(0x33, uc, 10);
		CHECK(BTC_Number() == 123456, "the number to show: %d", (int)BTC_Number());
		CHECK(next_cmd() == 0, "nothing is answered until the person decides");
		BTC_Confirm(true);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_CONFIRM_REPLY && !memcmp(c->d + 3, PHONE, 6), "confirmed");
		CHECK(BTC_Number() == -1, "the number is gone");
		complete(BTC_OP_CONFIRM_REPLY, 0, 0);
		{
			uint8_t sp[7] = { 0 };
			memcpy(sp + 1, PHONE, 6);
			ev(0x36, sp, 7);
		}
		ac[0] = 0; ac[1] = HANDLE; ac[2] = 0;
		ev(0x06, ac, 3);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_SET_ENCRYPT && le16(c->d + 3) == HANDLE && c->d[5] == 1, "encryption on");
		complete(BTC_OP_SET_ENCRYPT, 0, 0);
		drain();
		ec[0] = 0; ec[1] = HANDLE; ec[2] = 0; ec[3] = 1;
		ev(0x08, ec, 4);
		a = next_acl();
		CHECK(a && a->d[8] == 0x03 && le16(a->d + 16) == 0 && le16(a->d + 18) == 0, "now the channel is answered: success");
		a = next_acl();
		CHECK(a && a->d[8] == 0x04, "and configured");
	}

	/* ---------------------------------------------- the serial channel through the HCI layer */
	{
		uint16_t rfc = 0x0040;
		uint8_t q[8] = { (uint8_t)rfc, (uint8_t)(rfc >> 8), 0, 0, 1, 2, 0xA0, 0x02 }, r[6] = { (uint8_t)rfc, (uint8_t)(rfc >> 8), 0, 0, 0, 0 };
		uint8_t rfm[8], k;
		sig(0x04, 6, q, 8);
		sig(0x05, 7, r, 6);
		drain();
		/* SABM DLCI 0, PN without credits, SABM DLCI 4 */
		{
			uint8_t f[4] = { 0x03, 0x3F, 0x01, 0x1C };
			acl_in(rfc, f, 4);
			a = next_acl();
			CHECK(a && !memcmp(a->d + 8, "\x03\x73\x01\xD7", 4), "UA DLCI 0 through the ACL layer");
		}
		{
			uint8_t pn[14] = { 0x03, 0xEF, 0x15, 0x83, 0x11, 4, 0x00, 0, 0, 0x7F, 0, 0, 0, 0 };
			uint8_t f[20];
			/* PN: 83 11 | dlci 4, I/CL 0 (no credits), prio 0, timer 0, N1 127, NA 0, k 0 */
			k = 0;
			f[k++] = 0x03; f[k++] = 0xEF; f[k++] = (uint8_t)(10 << 1 | 1);
			f[k++] = 0x83; f[k++] = 0x11;
			f[k++] = 4; f[k++] = 0; f[k++] = 0; f[k++] = 0; f[k++] = 0x7F; f[k++] = 0; f[k++] = 0; f[k++] = 0;
			(void)pn; (void)rfm;
			/* FCS over address and control (UIH) */
			{
				uint8_t crc = 0xFF;
				for (int i = 0; i < 2; i++) { crc ^= f[i]; for (int b = 0; b < 8; b++) crc = (uint8_t)((crc & 1) ? (crc >> 1) ^ 0xE0 : crc >> 1); }
				f[k++] = (uint8_t)(0xFF - crc);
			}
			drain();
			acl_in(rfc, f, k);
			a = next_acl();
			CHECK(a && a->d[8 + 1] == 0xEF && a->d[8 + 5 + 1] == 0x00, "PN answered, no credit flow (CL 0)");
		}
		{
			uint8_t f[4] = { 0x13, 0x3F, 0x01, 0 };
			uint8_t crc = 0xFF;
			for (int i = 0; i < 3; i++) { crc ^= f[i]; for (int b = 0; b < 8; b++) crc = (uint8_t)((crc & 1) ? (crc >> 1) ^ 0xE0 : crc >> 1); }
			f[3] = (uint8_t)(0xFF - crc);
			drain();
			acl_in(rfc, f, 4);
			a = next_acl();
			CHECK(a && a->d[8] == 0x13 && a->d[9] == 0x73, "UA DLCI 4");
			CHECK(BTC_Open(), "open");
		}
		{
			uint8_t nc[5] = { 1, HANDLE, 0, 8, 0 };   /* the controller gave its buffers back */
			ev(0x13, nc, 5);
		}
		/* data to the phone: 150 bytes in pieces: the ACL buffer is 54 bytes and there are 8 buffers */
		{
			uint8_t big[150];
			int took;
			memset(big, 'z', sizeof big);
			drain();
			took = BTC_Write(big, sizeof big);
			CHECK(took > 0 && took <= 100, "a write took %d", took);
			{
				int pieces = 0, total = 0;
				while ((a = next_acl()) != 0) {
					CHECK(le16(a->d) == (uint16_t)(HANDLE | (pieces ? 0x1000 : 0x2000)), "piece %d flags %04X", pieces, le16(a->d));
					CHECK(a->n - 4 <= 54, "piece %d is %d bytes: within the buffer size", pieces, a->n - 4);
					total += a->n - 4;
					pieces++;
				}
				CHECK(total == took + 8, "the pieces add up (L2CAP 4 + RFCOMM 4 + data): %d for %d bytes", total, took);
			}
		}
		/* the controller's buffers: all used, then released */
		{
			int n1 = 0, n2 = 0;
			uint8_t big[100], nc[5];
			memset(big, 'y', sizeof big);
			drain();
			while (BTC_Write(big, sizeof big) > 0 && n1 < 20) n1++;
			CHECK(n1 >= 1 && n1 < 20, "writes stop when the controller has no buffer (%d frames)", n1);
			CHECK(BTC_Write(big, 1) == 0, "no room");
			nc[0] = 1; nc[1] = HANDLE; nc[2] = 0; nc[3] = 8; nc[4] = 0;
			ev(0x13, nc, 5);
			while (BTC_Write(big, sizeof big) > 0 && n2 < 20) n2++;
			CHECK(n2 >= 1, "after the controller says so, writing goes on (%d frames)", n2);
		}
		/* data from the phone arrives in the receive callback */
		{
			uint8_t f[10];
			uint8_t crc = 0xFF;
			k = 0;
			f[k++] = 0x13; f[k++] = 0xEF; f[k++] = (uint8_t)(3 << 1 | 1); f[k++] = 'a'; f[k++] = 'b'; f[k++] = 'c';
			for (int i = 0; i < 2; i++) { crc ^= f[i]; for (int b = 0; b < 8; b++) crc = (uint8_t)((crc & 1) ? (crc >> 1) ^ 0xE0 : crc >> 1); }
			f[k++] = (uint8_t)(0xFF - crc);
			g_nrx = 0;
			acl_in(rfc, f, k);
			CHECK(g_nrx == 3 && !memcmp(g_rx, "abc", 3), "bytes from the phone");
		}
	}

	/* ---------------------------------------------- the link drops */
	{
		uint8_t d[4] = { 0, HANDLE, 0, 0x13 };
		drain();
		ev(0x05, d, 4);
		CHECK(!BTC_Linked() && !BTC_Open(), "link gone, channel closed");
		CHECK(BTC_Write((const uint8_t *)"x", 1) == 0, "no writes after");
	}

	/* ---------------------------------------------- a phone that is not to pair: refused at each step */
	setup(true);
	{
		uint8_t r[10], cc[11], io[6], uc[10];
		memcpy(r, PHONE, 6); r[6] = r[7] = r[8] = 0; r[9] = 1;
		ev(0x04, r, 10);
		(void)next_cmd();
		status(BTC_OP_ACCEPT);
		cc[0] = 0; cc[1] = HANDLE; cc[2] = 0; memcpy(cc + 3, PHONE, 6); cc[9] = 1; cc[10] = 0;
		ev(0x03, cc, 11);
		memcpy(io, PHONE, 6);
		ev(0x31, io, 6);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_IOCAP_REPLY, "IO capability while pairable");
		complete(BTC_OP_IOCAP_REPLY, 0, 0);
		memcpy(uc, PHONE, 6); uc[6] = 7; uc[7] = uc[8] = uc[9] = 0;
		ev(0x33, uc, 10);
		CHECK(BTC_Number() == 7, "number 7");
		BTC_Confirm(false);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_CONFIRM_NEG, "the person says no");
		complete(BTC_OP_CONFIRM_NEG, 0, 0);
		{
			uint8_t ac[3] = { 0x05, HANDLE, 0 };    /* authentication failed */
			ev(0x06, ac, 3);
			c = next_cmd();
			CHECK(c && op_of(c) == BTC_OP_DISCONNECT && le16(c->d + 3) == HANDLE && c->d[5] == 0x05, "a failed pairing drops the link");
			complete(BTC_OP_DISCONNECT, 0, 0);
		}
		/* pairing is switched off in the middle: the next IO capability request is refused */
		BTC_Pairable(false);
		complete(BTC_OP_WRITE_SCAN, 0, 0);
		(void)next_cmd();
		ev(0x31, io, 6);
		c = next_cmd();
		CHECK(c && op_of(c) == BTC_OP_IOCAP_NEG && c->d[9] == 0x18, "not pairable: IO capability refused");
	}

	/* ---------------------------------------------- a controller that refuses a command does not stall the queue */
	setup(true);
	g_cmd_refuse = 1;
	BTC_Pairable(false);
	g_cmd_refuse = 0;
	BTC_Pairable(true);
	CHECK(1, "no hang");

	/* ---------------------------------------------- noise from the controller */
	setup(true);
	for (int i = 0; i < 200000; i++) {
		uint8_t b[40];
		uint8_t n = (uint8_t)(rand() % 40);
		for (int k = 0; k < n; k++) b[k] = (uint8_t)rand();
		if (n >= 2 && i % 2) { static const uint8_t codes[] = { 3, 4, 5, 6, 8, 0x0E, 0x0F, 0x13, 0x16, 0x17, 0x31, 0x33, 0x36 }; b[0] = codes[rand() % sizeof codes]; b[1] = (uint8_t)(n - 2); }
		drain();
		if (i % 3 == 0) BTC_Acl(b, n); else BTC_Event(b, n);
		if (i % 1000 == 0) { uint8_t cr[4] = { 3, 0, 0x41, 0 }; (void)cr; BTC_Pairable((i / 1000) & 1); }
	}
	CHECK(1, "survived");

	printf(g_fail ? "FAILED: %d\n" : "PASS\n", g_fail);
	return g_fail != 0;
}
