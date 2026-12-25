/* A pretend A2DP sink on the PC for the BT AUDIO app's a2dp.c and sbc.c: it answers L2CAP and AVDTP the way a headset does, collects
 * the media packets and writes the SBC frames to the file named in argv[1]. Exit 0 when the exchange ran as it should. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "a2dp.h"
#include "sbc.h"

#define HANDLE 0x30u
static FILE *g_out;
static uint8_t g_conf[4];
static int g_seid_ok, g_opened, g_started, g_pkts, g_seq_bad, g_frames, g_psm_bad;
static uint16_t g_seq_last = 0xFFFF;
static uint16_t cidn;
static struct { uint16_t sink_cid, our_cid; int kind; } g_ch[2];

static uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void p16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

/* what the sink says is queued and delivered after the call that caused it returns (a real controller is not re-entered) */
static uint8_t g_q[64][300];
static uint16_t g_qn[64];
static unsigned g_qh, g_qt;

static void deliver(uint16_t cid, const uint8_t *d, uint16_t n)
{
	uint8_t *f = g_q[g_qh % 64];

	p16(f, n);
	p16(f + 2, cid);
	memcpy(f + 4, d, n);
	g_qn[g_qh % 64] = (uint16_t)(n + 4u);
	g_qh++;
}

static void pump(void)
{
	while (g_qt != g_qh) {
		SPP_Acl(HANDLE, 2, g_q[g_qt % 64], g_qn[g_qt % 64]);
		g_qt++;
	}
}

static void sig_send(uint8_t code, uint8_t id, const uint8_t *d, uint16_t n)
{
	uint8_t b[64];

	b[0] = code; b[1] = id; p16(b + 2, n);
	memcpy(b + 4, d, n);
	deliver(1, b, (uint16_t)(n + 4u));
}

static void avdtp_reply(uint8_t label, uint8_t id, uint8_t type, const uint8_t *d, uint8_t n, int ch)
{
	uint8_t b[64];

	b[0] = (uint8_t)(label << 4 | type); b[1] = id;
	memcpy(b + 2, d, n);
	deliver(g_ch[ch].our_cid, b, (uint16_t)(n + 2u));
}

static void on_sig(const uint8_t *d, uint16_t n)
{
	while (n >= 4u) {
		uint8_t code = d[0], id = d[1];
		uint16_t len = g16(d + 2);
		const uint8_t *p = d + 4;

		if (code == 0x02) {              /* connection request: psm, scid */
			uint8_t b[8];
			int i = g_ch[0].sink_cid ? 1 : 0;

			if (g16(p) != 0x19)
				g_psm_bad++;
			g_ch[i].sink_cid = (uint16_t)(0x50 + i);
			g_ch[i].our_cid = g16(p + 2);
			p16(b, g_ch[i].sink_cid); p16(b + 2, g_ch[i].our_cid); p16(b + 4, 0); p16(b + 6, 0);
			sig_send(0x03, id, b, 8);
			{
				uint8_t c[8];

				p16(c, g_ch[i].our_cid); p16(c + 2, 0); c[4] = 1; c[5] = 2; p16(c + 6, 672);
				sig_send(0x04, (uint8_t)(0x80 + i), c, 8);
			}
		} else if (code == 0x04) {       /* configuration request from us */
			uint8_t b[6];
			int i = g16(p) == g_ch[0].sink_cid ? 0 : 1;

			p16(b, g_ch[i].our_cid); p16(b + 2, 0); p16(b + 4, 0);
			sig_send(0x05, id, b, 6);
		}
		n = (uint16_t)(n - 4u - len);
		d += 4u + len;
	}
}

static void on_avdtp(const uint8_t *d, uint16_t n, int ch)
{
	uint8_t label = d[0] >> 4, id = d[1] & 0x3F;

	if (id == 0x01) {
		uint8_t b[4] = { 1 << 2, 0x08, 2 << 2, 0x08 };   /* SEID 1 sink, SEID 2 sink: we take the first */
		b[2] = 2 << 2 | 2;                                /* the second is in use */
		avdtp_reply(label, id, 2, b, 4, ch);
	} else if (id == 0x02) {
		uint8_t b[10] = { 1, 0, 7, 6, 0, 0, 0x3F, 0xFF, 2, 53 };
		avdtp_reply(label, id, 2, b, 10, ch);
	} else if (id == 0x03) {
		if (n >= 14u && d[2] == (1 << 2) && d[4] == 1 && d[6] == 7 && d[7] == 6) {
			memcpy(g_conf, d + 10, 4);
			g_seid_ok = 1;
		}
		avdtp_reply(label, id, 2, 0, 0, ch);
	} else if (id == 0x06) {
		g_opened = 1;
		avdtp_reply(label, id, 2, 0, 0, ch);
	} else if (id == 0x07) {
		g_started = 1;
		avdtp_reply(label, id, 2, 0, 0, ch);
	}
}

static int send_cb(uint16_t handle, const uint8_t *f, uint16_t len)
{
	uint8_t copy[300];
	uint16_t n, cid;

	(void)handle;
	memcpy(copy, f, len);
	f = copy;
	n = g16(f); cid = g16(f + 2);
	if (cid == 1)
		on_sig(f + 4, n);
	else if (g_ch[0].sink_cid && cid == g_ch[0].sink_cid)
		on_avdtp(f + 4, n, 0);
	else if (g_ch[1].sink_cid && cid == g_ch[1].sink_cid) {     /* media */
		uint8_t count = f[4 + 12] & 0x0F;
		unsigned each = (unsigned)(4 + ((g_conf[0] & 3) ? 8 : 4) + ((g_conf[0] & 1) ? 1 : 0) + (16 * g_conf[2] + 7) / 8);
		uint16_t seq = (uint16_t)(f[6] << 8 | f[7]);

		if (g_seq_last != 0xFFFF && seq != (uint16_t)(g_seq_last + 1))
			g_seq_bad++;
		g_seq_last = seq;
		if (n != 13u + count * each)
			g_seq_bad += 100;
		fwrite(f + 4 + 13, 1, count * each, g_out);
		g_frames += count;
		g_pkts++;
	}
	return 0;
}

int main(int argc, char **argv)
{
	static const SppHost_t H = { send_cb, 0, 0 };
	SbcEnc_t enc;
	int16_t pcm[128 * 3];
	uint8_t frames[3 * 128];
	unsigned t = 0;

	(void)cidn;
	g_out = fopen(argc > 1 ? argv[1] : "a2dp_host.sbc", "wb");
	SPP_Init(&H);
	A2DP_SetWanted(24);
	A2DP_Go();
	SPP_LinkUp(HANDLE);
	SPP_Secure(true);
	pump();
	if (A2DP_State() != A2DP_STREAM) {
		printf("FAIL state %u error %u reject %u\n", A2DP_State(), A2DP_Error(), A2DP_Reject());
		return 1;
	}
	printf("streaming: freq %u bitpool %u\n", A2DP_Freq(), A2DP_Bitpool());
	SBC_Init(&enc, A2DP_Freq(), A2DP_Bitpool());
	SBC_SetStereo(&enc, A2DP_Stereo());
	SBC_SetJoint(&enc, A2DP_Joint());
	for (int pk = 0; pk < 200; pk++) {
		int size = SBC_FrameSize(&enc);

		for (int f = 0; f < 3; f++) {
			for (int i = 0; i < 128; i++, t++)
				pcm[f * 128 + i] = (int16_t)(9000 * sin(2 * 3.14159265358979 * 700 * t / 44100.0) + 5000 * sin(2 * 3.14159265358979 * 2300 * t / 44100.0));
			SBC_Encode(&enc, pcm + f * 128, frames + f * size);
		}
		if (A2DP_Send(frames, 3, (uint16_t)size) != 0) {
			printf("FAIL send %d\n", pk);
			return 1;
		}
	}
	fclose(g_out);
	printf("seid %d opened %d started %d packets %d frames %d seqbad %d psmbad %d conf %02x %02x %u %u\n", g_seid_ok, g_opened, g_started, g_pkts, g_frames,
	       g_seq_bad, g_psm_bad, g_conf[0], g_conf[1], g_conf[2], g_conf[3]);
	return (g_seid_ok && g_opened && g_started && g_pkts == 200 && !g_seq_bad && !g_psm_bad) ? 0 : 1;
}
