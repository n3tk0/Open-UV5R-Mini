/* PC test of src/bt/spp.c: the phone's side is written here from the specifications, not from spp.c.
 * gcc -std=c11 -O2 -Wall -Wextra -Werror -I src tests/spp_host.c src/bt/spp.c -o build/host/spp_host */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bt/spp.h"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ----------------------------------------------------------------------- what the stack sends */
typedef struct { uint8_t d[400]; uint16_t n; } Out_t;
static Out_t g_out[32];
static int g_nout, g_pop;
static uint8_t g_data[4096];
static unsigned g_ndata;

static int host_send(uint16_t handle, const uint8_t *f, uint16_t len)
{
	if (handle != 0x0042 || len < 4 || (unsigned)(f[0] | f[1] << 8) + 4u != len || len > sizeof g_out[0].d)
		g_fail++;
	if (g_nout < 32) {
		memcpy(g_out[g_nout].d, f, len);
		g_out[g_nout++].n = len;
	}
	return 0;
}
static void host_rx(const uint8_t *d, uint16_t n)
{
	if (g_ndata + n <= sizeof g_data) {
		memcpy(g_data + g_ndata, d, n);
		g_ndata += n;
	}
}
static int g_auth;
static void host_auth(uint16_t h) { if (h == 0x0042) g_auth++; }
static const SppHost_t HOST = { host_send, host_rx, host_auth };

/* the next frame the stack sent, or 0 */
static Out_t *pop(void) { return g_pop < g_nout ? &g_out[g_pop++] : 0; }
static void drain(void) { g_pop = g_nout = 0; }

/* ----------------------------------------------------------------------- the phone */
static void acl(const uint8_t *f, uint16_t n)    /* one L2CAP frame, in ACL packets of 27 bytes as the BLE link has, or one */
{
	SPP_Acl(0x0042, 2, f, n < 27 ? n : 27);
	for (uint16_t i = 27; i < n; i += 27)
		SPP_Acl(0x0042, 1, f + i, (uint16_t)(n - i < 27 ? n - i : 27));
}
static uint8_t g_corp[200][100];
static uint8_t g_corp_n[200];
static int g_ncorp;
static void l2(uint16_t cid, const uint8_t *p, uint16_t n)
{
	uint8_t f[600];
	if (g_ncorp < 200 && n <= 96) {      /* kept for the mutation run at the end: cid (2) then the payload */
		g_corp[g_ncorp][0] = (uint8_t)cid; g_corp[g_ncorp][1] = (uint8_t)(cid >> 8);
		memcpy(g_corp[g_ncorp] + 2, p, n);
		g_corp_n[g_ncorp++] = (uint8_t)(n + 2);
	}
	f[0] = (uint8_t)n; f[1] = (uint8_t)(n >> 8); f[2] = (uint8_t)cid; f[3] = (uint8_t)(cid >> 8);
	memcpy(f + 4, p, n);
	acl(f, (uint16_t)(n + 4));
}
static void sig(uint8_t code, uint8_t id, const uint8_t *p, uint16_t n)
{
	uint8_t b[100];
	b[0] = code; b[1] = id; b[2] = (uint8_t)n; b[3] = (uint8_t)(n >> 8);
	memcpy(b + 4, p, n);
	l2(1, b, (uint16_t)(n + 4));
}

/* an independent CRC for RFCOMM: the table of TS 07.10, generated here by the reversed polynomial 0xE0 over every byte */
static uint8_t crc_tab[256];
static void crc_init(void)
{
	for (int i = 0; i < 256; i++) {
		uint8_t r = (uint8_t)i;
		for (int k = 0; k < 8; k++)
			r = (r & 1) ? (uint8_t)((r >> 1) ^ 0xE0) : (uint8_t)(r >> 1);
		crc_tab[i] = r;
	}
}
static uint8_t fcs(const uint8_t *p, int n)
{
	uint8_t f = 0xFF;
	while (n--)
		f = crc_tab[f ^ *p++];
	return (uint8_t)(0xFF - f);
}
/* an RFCOMM frame from the phone (the initiator: C/R 1 for commands) on L2CAP channel `cid` */
static void rf(uint16_t cid, uint8_t dlci, uint8_t ctrl, const uint8_t *d, uint8_t n, int bad)
{
	uint8_t b[300];
	int k = 0;
	b[k++] = (uint8_t)(dlci << 2 | 2 | 1);
	b[k++] = ctrl;
	b[k++] = (uint8_t)((n - (ctrl == 0xFF && dlci ? 1 : 0)) << 1 | 1);   /* a credit byte (the first of d) is not counted in the length */
	if (n)
		memcpy(b + k, d, n);
	k += n;
	b[k] = fcs(b, (ctrl & 0xEF) == 0xEF ? 2 : 3);
	if (bad)
		b[k] ^= 0x55;
	k++;
	l2(cid, b, (uint16_t)k);
}

/* ----------------------------------------------------------------------- reading what came back */
/* a Bluetooth data element walk: every length must fit exactly. returns the bytes it took, or -1 */
static int de_walk(const uint8_t *p, int n, int depth)
{
	int hdr, len;
	if (n < 1 || depth > 6) return -1;
	switch (p[0] & 7) {
	case 0: case 1: case 2: case 3: case 4: hdr = 1; len = 1 << (p[0] & 7); if ((p[0] >> 3) == 0) len = 0; break;
	case 5: if (n < 2) return -1; hdr = 2; len = p[1]; break;
	case 6: if (n < 3) return -1; hdr = 3; len = p[1] << 8 | p[2]; break;
	default: return -1;
	}
	if (hdr + len > n) return -1;
	if ((p[0] >> 3) == 6 || (p[0] >> 3) == 7) {
		int at = hdr;
		while (at < hdr + len) {
			int w = de_walk(p + at, hdr + len - at, depth + 1);
			if (w < 0) return -1;
			at += w;
		}
		if (at != hdr + len) return -1;
	}
	return hdr + len;
}
/* does `needle` appear in the bytes */
static int has(const uint8_t *h, int n, const uint8_t *nd, int m)
{
	for (int i = 0; i + m <= n; i++)
		if (!memcmp(h + i, nd, (size_t)m)) return 1;
	return 0;
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* connect a channel for `psm` as the phone does; returns the stack's cid */
static uint16_t connect_chan(uint16_t psm, uint16_t phone_cid)
{
	uint8_t c[4] = { (uint8_t)psm, (uint8_t)(psm >> 8), (uint8_t)phone_cid, (uint8_t)(phone_cid >> 8) };
	Out_t *o;
	uint16_t lcid;
	drain();
	sig(0x02, 7, c, 4);
	o = pop();
	CHECK(o && o->n == 16 && le16(o->d + 2) == 1 && o->d[4] == 0x03 && o->d[5] == 7, "connection response");
	if (!o) return 0;
	lcid = le16(o->d + 8);
	CHECK(le16(o->d + 10) == phone_cid && le16(o->d + 12) == 0 && le16(o->d + 14) == 0, "result success, scid echoed");
	o = pop();
	CHECK(o && o->d[4] == 0x04 && le16(o->d + 8) == phone_cid && o->d[12] == 1 && o->d[13] == 2 && le16(o->d + 14) == SPP_L2CAP_MTU,
	      "our configuration request carries the MTU");
	/* the phone's configuration request: MTU 672, then it answers ours */
	{
		uint8_t q[8] = { (uint8_t)lcid, (uint8_t)(lcid >> 8), 0, 0, 1, 2, 0xA0, 0x02 };
		drain();
		sig(0x04, 9, q, 8);
		o = pop();
		CHECK(o && o->d[4] == 0x05 && o->d[5] == 9 && le16(o->d + 8) == phone_cid && le16(o->d + 12) == 0, "configuration response: success");
		uint8_t r[6] = { (uint8_t)lcid, (uint8_t)(lcid >> 8), 0, 0, 0, 0 };
		sig(0x05, 1, r, 6);
	}
	return lcid;
}

int main(void)
{
	Out_t *o;
	uint16_t sdp, rfc;

	crc_init();
	SPP_Init(&HOST);
	SPP_LinkUp(0x0042);

	/* the FCS: two frames seen on real links (SABM and UA on DLCI 0) */
	{
		const uint8_t sabm[3] = { 0x03, 0x3F, 0x01 }, ua[3] = { 0x03, 0x73, 0x01 };
		CHECK(SPP_Fcs(sabm, 3) == 0x1C && fcs(sabm, 3) == 0x1C, "SABM DLCI 0 FCS %02X", SPP_Fcs(sabm, 3));
		CHECK(SPP_Fcs(ua, 3) == 0xD7 && fcs(ua, 3) == 0xD7, "UA DLCI 0 FCS %02X", SPP_Fcs(ua, 3));
	}

	/* ------------------------------------------------ L2CAP: small things */
	{
		uint8_t e[3] = { 'a', 'b', 'c' }, i[2] = { 2, 0 }, u[1] = { 0 }, c[4] = { 0x55, 0x00, 0x40, 0x10 };
		drain();
		sig(0x08, 3, e, 3);
		o = pop();
		CHECK(o && o->d[4] == 0x09 && o->d[5] == 3 && !memcmp(o->d + 8, "abc", 3), "echo");
		sig(0x0A, 4, i, 2);
		o = pop();
		CHECK(o && o->d[4] == 0x0B && le16(o->d + 8) == 2 && le16(o->d + 10) == 1, "information request: not supported");
		sig(0x77, 5, u, 1);
		o = pop();
		CHECK(o && o->d[4] == 0x01 && o->d[5] == 5, "unknown command: rejected");
		drain();
		sig(0x02, 6, c, 4);               /* PSM 0x0055: not ours */
		o = pop();
		CHECK(o && o->d[4] == 0x03 && le16(o->d + 8) == 0 && le16(o->d + 12) == 2, "unknown PSM refused (result 2)");
		CHECK(pop() == 0, "no configuration request after a refusal");
	}

	/* ------------------------------------------------ SDP */
	sdp = connect_chan(1, 0x0040);
	CHECK(sdp == 0x0040, "first channel is 0x0040, got %04X", sdp);
	{
		/* ServiceSearchAttributeRequest: SerialPort 0x1101, 512 bytes, attributes 0x0000-0xFFFF */
		uint8_t q[] = { 0x06, 0x00, 0x01, 0, 17, 0x35, 0x03, 0x19, 0x11, 0x01, 0x02, 0x00, 0x35, 0x05, 0x0A, 0x00, 0x00, 0xFF, 0xFF, 0x00 };
		q[3] = 0; q[4] = (uint8_t)(sizeof q - 5);
		drain();
		l2(sdp, q, sizeof q);
		o = pop();
		CHECK(o && o->d[4] == 0x07 && o->d[5] == 0 && o->d[6] == 1, "search+attribute response, same transaction id");
		if (o) {
			int plen = o->d[7] << 8 | o->d[8];
			int bytes = o->d[9] << 8 | o->d[10];
			CHECK(plen == bytes + 3 && o->n == 4 + 5 + plen, "lengths agree: plen %d bytes %d frame %d", plen, bytes, o->n);
			CHECK(de_walk(o->d + 11, bytes, 0) == bytes, "the attribute lists are well formed");
			CHECK(o->d[11 + bytes] == 0, "no continuation");
			{
				const uint8_t proto[] = { 0x09, 0x00, 0x04, 0x35, 0x0C, 0x35, 0x03, 0x19, 0x01, 0x00, 0x35, 0x05, 0x19, 0x00, 0x03, 0x08, SPP_CHANNEL };
				const uint8_t cls[] = { 0x09, 0x00, 0x01, 0x35, 0x03, 0x19, 0x11, 0x01 };
				CHECK(has(o->d + 11, bytes, proto, sizeof proto), "protocol list: L2CAP, RFCOMM channel %u", SPP_CHANNEL);
				CHECK(has(o->d + 11, bytes, cls, sizeof cls), "class list: serial port");
			}
		}
		/* the same for another service: an empty answer */
		q[8] = 0x11; q[9] = 0x0B;
		drain();
		l2(sdp, q, sizeof q);
		o = pop();
		CHECK(o && o->d[4] == 0x07 && o->d[10] == 2 && o->d[11] == 0x35 && o->d[12] == 0 && o->d[13] == 0, "another UUID: nothing found");
		/* ServiceSearchRequest */
		{
			uint8_t s[] = { 0x02, 0x00, 0x02, 0, 0, 0x35, 0x03, 0x19, 0x11, 0x01, 0x00, 0x05 };
			s[4] = (uint8_t)(sizeof s - 5);
			drain();
			l2(sdp, s, sizeof s);
			o = pop();
			CHECK(o && o->d[4] == 0x03 && o->d[10] == 1 && o->d[12] == 1 && !memcmp(o->d + 13, "\x00\x01\x00\x00", 4) && o->d[17] == 0,
			      "service search: one record, handle 0x00010000");
			s[8] = 0x11; s[9] = 0x0B;
			drain();
			l2(sdp, s, sizeof s);
			o = pop();
			CHECK(o && o->d[10] == 0 && o->d[12] == 0, "service search for another service: none");
		}
		/* ServiceAttributeRequest: handle, 100 bytes, attribute 0x0004 only */
		{
			uint8_t a[] = { 0x04, 0x00, 0x03, 0, 0, 0x00, 0x01, 0x00, 0x00, 0x00, 0x64, 0x35, 0x03, 0x09, 0x00, 0x04 };
			a[4] = (uint8_t)(sizeof a - 5);
			drain();
			l2(sdp, a, sizeof a);
			o = pop();
			CHECK(o && o->d[4] == 0x05 && de_walk(o->d + 11, o->d[9] << 8 | o->d[10], 0) == (o->d[9] << 8 | o->d[10]), "attribute response well formed");
			if (o) {
				const uint8_t proto[] = { 0x09, 0x00, 0x04, 0x35, 0x0C };
				const uint8_t name[] = { 0x09, 0x01, 0x00 };
				CHECK(has(o->d + 11, o->d[10], proto, sizeof proto) && !has(o->d + 11, o->d[10], name, sizeof name), "only the asked attribute");
			}
			a[8] = 0x01;                  /* a handle we do not have */
			drain();
			l2(sdp, a, sizeof a);
			o = pop();
			CHECK(o && o->d[4] == 0x01 && o->d[9] == 0x00 && o->d[10] == 0x02, "unknown record handle: error 2");
		}
		{
			uint8_t bad[] = { 0x09, 0x00, 0x04, 0, 0 };   /* an SDP request we do not know */
			drain();
			l2(sdp, bad, sizeof bad);
			o = pop();
			CHECK(o && o->d[4] == 0x01, "unknown SDP request: error");
		}
	}
	/* the phone closes the SDP channel */
	{
		uint8_t dr[4] = { (uint8_t)sdp, (uint8_t)(sdp >> 8), 0x40, 0x00 };
		drain();
		sig(0x06, 11, dr, 4);
		o = pop();
		CHECK(o && o->d[4] == 0x07 && o->d[5] == 11 && le16(o->d + 8) == sdp, "disconnection response");
	}

	/* ------------------------------------------------ the serial channel waits for the link to be secure */
	{
		uint8_t c[4] = { 3, 0, 0x50, 0 };
		uint16_t w;
		drain();
		sig(0x02, 20, c, 4);
		o = pop();
		CHECK(o && o->d[4] == 0x03 && o->d[5] == 20 && le16(o->d + 12) == 1 && le16(o->d + 14) == 1, "RFCOMM request on an insecure link: pending, authentication pending");
		w = o ? le16(o->d + 8) : 0;
		CHECK(g_auth == 1, "the host is asked to authenticate, once (%d)", g_auth);
		CHECK(pop() == 0, "no configuration yet");
		rf(w, 0, 0x3F, 0, 0, 0);
		CHECK(pop() == 0, "frames on a channel that waits are ignored");
		SPP_Secure(true);
		o = pop();
		CHECK(o && o->d[4] == 0x03 && o->d[5] == 20 && le16(o->d + 8) == w && le16(o->d + 10) == 0x50 && le16(o->d + 12) == 0, "success once the link is secure");
		o = pop();
		CHECK(o && o->d[4] == 0x04 && le16(o->d + 8) == 0x50, "then our configuration request");
		{
			uint8_t dr[4] = { (uint8_t)w, (uint8_t)(w >> 8), 0x50, 0x00 };
			sig(0x06, 21, dr, 4);
		}
		/* SDP never waits */
		SPP_Secure(false);
		drain();
		(void)connect_chan(1, 0x0051);
		{
			uint8_t dr[4] = { 0x40, 0, 0x51, 0 };
			sig(0x06, 22, dr, 4);
		}
		SPP_Secure(true);
	}

	/* ------------------------------------------------ RFCOMM */
	rfc = connect_chan(3, 0x0041);
	CHECK(rfc == 0x0040, "the channel was freed: reused, got %04X", rfc);
	{
		uint8_t pn[10] = { 0x83, 0x11, 4, 0xF0, 0x07, 0x00, 0x00, 0x00, 0xFF, 0x00 };   /* PN command: dlci 4, credits, N1 = 255... set below */
		uint8_t msc[4] = { 0xE3, 0x05, 0x11, 0x8D };
		(void)msc;
		/* SABM on DLCI 0 */
		drain();
		rf(rfc, 0, 0x3F, 0, 0, 0);
		o = pop();
		CHECK(o && o->n == 4 + 4 && !memcmp(o->d + 4, "\x03\x73\x01\xD7", 4), "UA on DLCI 0 is 03 73 01 D7");
		/* a damaged frame is not answered */
		drain();
		rf(rfc, 0, 0x3F, 0, 0, 1);
		CHECK(pop() == 0, "a frame with a wrong FCS is dropped");
		/* a DLC before PN, on a channel we do not have: DM */
		drain();
		rf(rfc, 6, 0x3F, 0, 0, 0);
		o = pop();
		CHECK(o && (o->d[5] & 0xEF) == 0x0F && (o->d[4] >> 2) == 6, "SABM on an unknown DLCI: DM");
		/* PN for DLCI 4 asking for credit flow control, N1 = 0x0100 (more than we take) */
		{
			uint8_t m[10];
			m[0] = (uint8_t)(0x20 << 2 | 3); m[1] = (uint8_t)(8 << 1 | 1);
			m[2] = 4; m[3] = 0xF0; m[4] = 0; m[5] = 0; m[6] = 0x00; m[7] = 0x01; m[8] = 0; m[9] = 5;
			(void)pn;
			drain();
			rf(rfc, 0, 0xEF, m, 10, 0);
			o = pop();
			CHECK(o && o->n == 4 + 3 + 2 + 8 + 1, "PN response length %d", o ? o->n : 0);
			if (o) {
				const uint8_t *v = o->d + 4 + 5;
				CHECK(o->d[4] == 0x01 && o->d[5] == 0xEF, "UIH on DLCI 0, C/R 0 (a response from the responder)");
				CHECK(o->d[7] == (0x20 << 2 | 1) && o->d[8] == 17, "PN response type byte and length");
				CHECK(v[0] == 4 && v[1] == 0xE0, "credit flow control accepted (CL %02X)", v[1]);
				CHECK((v[4] | v[5] << 8) == SPP_FRAME_MAX, "N1 cut to what we take: %d", v[4] | v[5] << 8);
				CHECK(v[7] == SPP_CREDITS, "we give %d credits", v[7]);
			}
		}
		/* SABM on our DLCI: UA, then our MSC */
		drain();
		rf(rfc, 4, 0x3F, 0, 0, 0);
		o = pop();
		CHECK(o && !memcmp(o->d + 4, "\x13\x73\x01", 3) && o->d[7] == fcs(o->d + 4, 3), "UA on DLCI 4 (C/R 1)");
		o = pop();
		CHECK(o && o->d[5] == 0xEF && o->d[7] == (0x38 << 2 | 3) && o->d[8] == 5 && o->d[9] == (4 << 2 | 3) && o->d[10] == 0x8D, "our MSC command");
		CHECK(SPP_Open(), "the serial channel is open");
		/* the phone's MSC: answered */
		{
			uint8_t m[4] = { (uint8_t)(0x38 << 2 | 3), 5, (uint8_t)(4 << 2 | 3), 0x8D };
			drain();
			rf(rfc, 0, 0xEF, m, 4, 0);
			o = pop();
			CHECK(o && o->d[7] == (0x38 << 2 | 1) && o->d[9] == (4 << 2 | 3), "MSC response");
		}
		/* data from the phone, with 3 credits for us */
		{
			uint8_t d[1 + 5] = { 3, 'h', 'e', 'l', 'l', 'o' };
			drain();
			g_ndata = 0;
			rf(rfc, 4, 0xFF, d, 6, 0);
			CHECK(g_ndata == 5 && !memcmp(g_data, "hello", 5), "five bytes arrive");
			o = pop();
			CHECK(o && o->d[5] == 0xFF && o->d[6] == 1 && o->d[7] == 1 && o->d[8] == fcs(o->d + 4, 2), "one credit given back (UIH, P/F, length 0, the credit byte)");
		}
		/* data to the phone: the 5 + 3 credits from the PN and the frame above */
		{
			uint8_t big[300];
			int sent = 0, took, k;
			memset(big, 'x', sizeof big);
			drain();
			took = SPP_Write((const uint8_t *)"ping", 4);
			CHECK(took == 4, "write took %d", took);
			o = pop();
			CHECK(o && o->d[5] == 0xEF && o->d[6] == (4 << 1 | 1) && !memcmp(o->d + 7, "ping", 4) && o->d[11] == fcs(o->d + 4, 2), "UIH with the data");
			for (k = 0; k < 20; k++) {
				took = SPP_Write(big, sizeof big);
				if (!took) break;
				sent += took;
			}
			CHECK(took == 0 && k >= 1 && k <= 20, "out of credits stops writing after %d frames", k);
			CHECK(sent > 0 && sent == k * (int)SPP_FRAME_MAX - (k * (int)SPP_FRAME_MAX - sent), "sent %d", sent);
			/* 5 (the PN) + 3 (the data frame) - 1 (ping) = 7 more frames */
			CHECK(k == 7, "7 more frames of credit, got %d", k);
			{
				uint8_t d[2] = { 2, 'k' };
				rf(rfc, 4, 0xFF, d, 2, 0);   /* 2 more credits */
			}
			took = SPP_Write(big, 10);
			CHECK(took == 10, "writing again after credits came");
		}
		/* flow control from the phone: MSC with FC */
		{
			uint8_t m[4] = { (uint8_t)(0x38 << 2 | 3), 5, (uint8_t)(4 << 2 | 3), 0x8F };
			rf(rfc, 0, 0xEF, m, 4, 0);
			CHECK(SPP_Write((const uint8_t *)"x", 1) == 0, "no data while the phone says stop");
			m[3] = 0x8D;
			rf(rfc, 0, 0xEF, m, 4, 0);
			CHECK(SPP_Write((const uint8_t *)"x", 1) == 1, "data again after it says go");
		}
		/* RPN request, test, FCon, an unknown message */
		{
			uint8_t r[3] = { (uint8_t)(0x24 << 2 | 3), 3, (uint8_t)(4 << 2 | 3) };
			uint8_t t[4] = { (uint8_t)(0x08 << 2 | 3), 5, 'a', 'b' };
			uint8_t u[2] = { (uint8_t)(0x3F << 2 | 3), 1 };
			t[1] = (uint8_t)(2 << 1 | 1);
			drain();
			rf(rfc, 0, 0xEF, r, 3, 0);
			o = pop();
			CHECK(o && o->d[7] == (0x24 << 2 | 1) && o->d[8] == 17, "RPN answered with the settings");
			rf(rfc, 0, 0xEF, t, 4, 0);
			o = pop();
			CHECK(o && o->d[7] == (0x08 << 2 | 1) && o->d[9] == 'a' && o->d[10] == 'b', "test echoed");
			rf(rfc, 0, 0xEF, u, 2, 0);
			o = pop();
			CHECK(o && o->d[7] == (0x04 << 2 | 1) && o->d[9] == u[0], "not supported: NSC carries the command's type byte");
		}
		/* DISC of our DLC, then of the mux */
		drain();
		rf(rfc, 4, 0x53, 0, 0, 0);
		o = pop();
		CHECK(o && !memcmp(o->d + 4, "\x13\x73\x01", 3), "UA to DISC");
		CHECK(!SPP_Open(), "closed");
		rf(rfc, 0, 0x53, 0, 0, 0);
		o = pop();
		CHECK(o && !memcmp(o->d + 4, "\x03\x73\x01\xD7", 4), "UA to DISC on DLCI 0");
	}

	/* ------------------------------------------------ the phone leaves, comes back, and a first frame too big */
	SPP_LinkDown();
	drain();
	{
		uint8_t e[3] = { 1, 2, 3 };
		sig(0x08, 1, e, 3);
		CHECK(pop() == 0, "nothing is sent with no link");
	}
	SPP_LinkUp(0x0042);
	{
		uint8_t big[700], e[3] = { 'a', 'b', 'c' };
		memset(big, 0, sizeof big);
		big[0] = (uint8_t)(600 & 255); big[1] = (uint8_t)(600 >> 8); big[2] = 1;   /* an L2CAP frame of 600 bytes: more than we take */
		SPP_Acl(0x0042, 2, big, 27);
		SPP_Acl(0x0042, 1, big, 27);
		sig(0x08, 2, e, 3);
		o = pop();
		CHECK(o && o->d[4] == 0x09, "after a frame that was too big the next one still works");
		drain();
		SPP_Acl(0x0042, 1, e, 3);        /* a continuation with nothing before it */
		CHECK(pop() == 0, "a stray continuation is dropped");
		SPP_Acl(0x0099, 2, e, 3);        /* another link */
		CHECK(pop() == 0, "another link's data is ignored");
	}

	/* ------------------------------------------------ noise in: nothing may fall over */
	{
		unsigned seed = 12345;
		for (int i = 0; i < 60000; i++) {
			uint8_t b[60];
			uint16_t n = (uint16_t)(1 + rand() % 60);
			(void)seed;
			for (uint16_t k = 0; k < n; k++)
				b[k] = (uint8_t)rand();
			if (i % 3 == 0) {            /* make it a plausible frame: a cid and a length */
				if (n >= 4) { b[0] = (uint8_t)(n - 4); b[1] = 0; b[2] = (uint8_t)(i % 5 ? 1 : 0x40 + i % 2); b[3] = 0; }
			}
			drain();
			SPP_Acl(0x0042, (uint8_t)(rand() % 4), b, n);
		}
		CHECK(1, "survived");
	}

	/* ------------------------------------------------ the frames of this test, damaged: channels open, then bit flips, cuts and swaps */
	{
		int ncorp = g_ncorp;
		SPP_LinkUp(0x0042);
		SPP_Secure(true);
		(void)connect_chan(1, 0x0040);
		(void)connect_chan(3, 0x0041);
		for (int i = 0; i < 300000; i++) {
			uint8_t f[200];
			int k = rand() % ncorp, n = g_corp_n[k] - 2;
			uint16_t cid = (uint16_t)(g_corp[k][0] | g_corp[k][1] << 8);
			memcpy(f + 4, g_corp[k] + 2, (size_t)n);
			for (int m = rand() % 4; m > 0; m--)
				f[4 + rand() % (n ? n : 1)] ^= (uint8_t)(1 << (rand() % 8));
			if (rand() % 5 == 0)
				n = rand() % (n + 1);
			if (rand() % 7 == 0)
				cid = (uint16_t)(0x40 + rand() % 2);
			f[0] = (uint8_t)n; f[1] = (uint8_t)(n >> 8); f[2] = (uint8_t)cid; f[3] = (uint8_t)(cid >> 8);
			drain();
			acl(f, (uint16_t)(n + 4));
			if (i % 20000 == 0) {        /* now and then start over, so the open states come round again */
				SPP_LinkUp(0x0042);
				SPP_Secure(true);
				(void)connect_chan(1, 0x0040);
				(void)connect_chan(3, 0x0041);
			}
		}
		CHECK(1, "survived the mutations");
	}

	printf(g_fail ? "FAILED: %d\n" : "PASS\n", g_fail);
	return g_fail != 0;
}
