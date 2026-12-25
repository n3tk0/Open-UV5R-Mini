/* Open-UV5R-Mini: a very small classic Bluetooth serial port, the host side (see spp.h). Written from the Bluetooth Core
 * specification (L2CAP, SDP) and the ETSI TS 07.10 / Bluetooth RFCOMM specification; no vendor code. */
#include "bt/spp.h"

#define CID_SIG   0x0001u
#define CID_FIRST 0x0040u
#define PSM_SDP   0x0001u
#define PSM_RFCOMM 0x0003u

#define DLCI_OURS (SPP_CHANNEL * 2u)     /* the phone opens the channel: its D bit is 0 (RFCOMM 5.4) */

static const SppHost_t *s_h;
static uint16_t s_handle;
static bool     s_up, s_secure;

typedef struct {
	uint16_t lcid;                       /* ours; 0 = free */
	uint16_t rcid;                       /* the phone's */
	uint16_t psm;
	uint16_t mtu;                        /* what the phone takes in one frame */
	uint8_t  cfg;                        /* 1: the phone's configuration answered, 2: ours answered */
	uint8_t  wait;                       /* the phone's request id, while the answer waits for the link to be secure; 0 = not waiting */
} Chan_t;
static Chan_t  s_ch[2];
static uint8_t s_ident;

static uint8_t  s_rx[SPP_L2CAP_MTU + 4u];
static uint16_t s_rx_n, s_rx_need;
static uint8_t  s_tx[200];               /* a frame to the phone, 4 byte L2CAP header first */

static struct {
	bool     mux;                        /* the multiplexer (DLCI 0) is up */
	bool     open;                       /* the serial DLC is up */
	bool     credit;                     /* credit based flow control was agreed in PN */
	bool     fc;                         /* the phone said stop (MSC FC) */
	uint8_t  n1;                         /* the biggest frame payload the phone takes */
	uint16_t credits;                    /* frames we may still send */
} s_rf;

/* ------------------------------------------------------------------------------------------------- helpers */
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static void mcopy(uint8_t *d, const uint8_t *s, uint16_t n) { while (n--) *d++ = *s++; }

static Chan_t *chan_by_lcid(uint16_t cid)
{
	for (unsigned i = 0; i < 2; i++)
		if (s_ch[i].lcid && s_ch[i].lcid == cid)
			return &s_ch[i];
	return 0;
}

/* s_tx[4..4+n) is the payload: complete the L2CAP header and send it to the channel `cid` of the phone */
static int l2send(uint16_t cid, uint16_t n)
{
	put16(s_tx, n);
	put16(s_tx + 2, cid);
	if (s_up && s_h && s_h->send)
		return s_h->send(s_handle, s_tx, (uint16_t)(n + 4u));
	return -1;
}

/* ------------------------------------------------------------------------------------------------- L2CAP signalling */
static uint8_t *sig_begin(uint8_t code, uint8_t ident, uint16_t len)
{
	s_tx[4] = code;
	s_tx[5] = ident;
	put16(s_tx + 6, len);
	return s_tx + 8;
}

static void sig_end(uint16_t len) { l2send(CID_SIG, (uint16_t)(len + 4u)); }

static void rfcomm_reset(void) { s_rf.mux = s_rf.open = s_rf.credit = s_rf.fc = false; s_rf.n1 = 0; s_rf.credits = 0; }

static void chan_free(Chan_t *c)
{
	if (c->psm == PSM_RFCOMM)
		rfcomm_reset();
	c->lcid = 0;
}

/* the connection response "success", and our own configuration request: the biggest frame we take */
static void conn_ok(Chan_t *c, uint8_t id)
{
	uint8_t *o = sig_begin(0x03, id, 8);

	put16(o, c->lcid);
	put16(o + 2, c->rcid);
	put16(o + 4, 0);
	put16(o + 6, 0);
	sig_end(8);
	o = sig_begin(0x04, ++s_ident ? s_ident : ++s_ident, 8);
	put16(o, c->rcid);
	put16(o + 2, 0);
	o[4] = 1; o[5] = 2;
	put16(o + 6, SPP_L2CAP_MTU);
	sig_end(8);
}

static void l2_sig(const uint8_t *d, uint16_t n)
{
	while (n >= 4u) {
		uint8_t code = d[0], id = d[1];
		uint16_t len = get16(d + 2);
		const uint8_t *v = d + 4;
		uint8_t *o;

		if (4u + len > n)
			return;
		switch (code) {
		case 0x02:                       /* connection request: psm, source cid */
			if (len >= 4u) {
				uint16_t psm = get16(v), scid = get16(v + 2);
				Chan_t *c = 0;
				uint16_t result = 2;     /* PSM not supported */

				if (psm == PSM_SDP || psm == PSM_RFCOMM) {
					result = 4;          /* no resources */
					for (unsigned i = 0; i < 2 && !c; i++)
						if (!s_ch[i].lcid) {
							c = &s_ch[i];
							c->lcid = (uint16_t)(CID_FIRST + i);
							c->rcid = scid;
							c->psm = psm;
							c->mtu = 48;     /* until its configuration says */
							c->cfg = 0;
							c->wait = 0;
							result = 0;
						}
				}
				if (c && psm == PSM_RFCOMM && !s_secure) {   /* wait for authentication: "pending", status "authentication pending" */
					c->wait = id ? id : 0xFF;
					o = sig_begin(0x03, id, 8);
					put16(o, c->lcid);
					put16(o + 2, scid);
					put16(o + 4, 1);
					put16(o + 6, 1);
					sig_end(8);
					if (s_h && s_h->auth)
						s_h->auth(s_handle);
					break;
				}
				if (c)
					conn_ok(c, id);
				else {
					o = sig_begin(0x03, id, 8);
					put16(o, 0);
					put16(o + 2, scid);
					put16(o + 4, result);
					put16(o + 6, 0);
					sig_end(8);
				}
			}
			break;
		case 0x04:                       /* configuration request: dcid, flags, options */
			if (len >= 4u) {
				Chan_t *c = chan_by_lcid(get16(v));
				uint16_t result = 0;

				if (c) {
					for (uint16_t i = 4; i + 2u <= len; ) {
						uint8_t t = v[i], l = v[i + 1];
						if (i + 2u + l > len)
							break;
						if ((t & 0x7Fu) == 1 && l == 2)
							c->mtu = get16(v + i + 2);
						i = (uint16_t)(i + 2u + l);
					}
					c->cfg |= 1;
				} else
					result = 2;          /* rejected: no such channel */
				o = sig_begin(0x05, id, 6);
				put16(o, c ? c->rcid : get16(v));
				put16(o + 2, 0);
				put16(o + 4, result);
				sig_end(6);
			}
			break;
		case 0x05:                       /* configuration response to ours: scid, flags, result */
			if (len >= 6u) {
				Chan_t *c = chan_by_lcid(get16(v));
				if (c) {
					if (get16(v + 4) == 0)
						c->cfg |= 2;
					else {               /* not accepted: give the channel up */
						o = sig_begin(0x06, ++s_ident ? s_ident : ++s_ident, 4);
						put16(o, c->rcid);
						put16(o + 2, c->lcid);
						sig_end(4);
					}
				}
			}
			break;
		case 0x06:                       /* disconnection request: dcid (ours), scid (the phone's) */
			if (len >= 4u) {
				Chan_t *c = chan_by_lcid(get16(v));
				o = sig_begin(0x07, id, 4);
				put16(o, get16(v));
				put16(o + 2, get16(v + 2));
				sig_end(4);
				if (c)
					chan_free(c);
			}
			break;
		case 0x07:                       /* disconnection response */
			if (len >= 4u) {
				Chan_t *c = chan_by_lcid(get16(v + 2));
				if (c)
					chan_free(c);
			}
			break;
		case 0x08: {                     /* echo request */
			uint16_t m = len > 64u ? 64u : len;
			o = sig_begin(0x09, id, m);
			mcopy(o, v, m);
			sig_end(m);
			break;
		}
		case 0x0A:                       /* information request: nothing to tell */
			if (len >= 2u) {
				o = sig_begin(0x0B, id, 4);
				put16(o, get16(v));
				put16(o + 2, 1);         /* not supported */
				sig_end(4);
			}
			break;
		case 0x01: case 0x09: case 0x0B: case 0x03:   /* answers to what we did not ask */
			break;
		default:
			o = sig_begin(0x01, id, 2);
			put16(o, 0);                 /* command not understood */
			sig_end(2);
			break;
		}
		d += 4u + len;
		n = (uint16_t)(n - 4u - len);
	}
}

/* ------------------------------------------------------------------------------------------------- SDP */
/* The one record: service class SerialPort, protocols L2CAP and RFCOMM channel SPP_CHANNEL, browse group, language, profile
 * SerialPort 1.2, name. Each attribute is stored with its id, so a request can pick some. */
#define REC_HANDLE 0x00010000ul

typedef struct { uint16_t id; uint8_t len; const uint8_t *v; } Attr_t;

static const uint8_t A_HANDLE[] = { 0x0A, 0x00, 0x01, 0x00, 0x00 };
static const uint8_t A_CLASS[]  = { 0x35, 0x03, 0x19, 0x11, 0x01 };
static const uint8_t A_BROWSE[] = { 0x35, 0x03, 0x19, 0x10, 0x02 };
static const uint8_t A_LANG[]   = { 0x35, 0x09, 0x09, 0x65, 0x6E, 0x09, 0x00, 0x6A, 0x09, 0x01, 0x00 };
static const uint8_t A_PROF[]   = { 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x01, 0x09, 0x01, 0x02 };
static const uint8_t A_NAME[]   = { 0x25, 0x0B, 'U', 'V', '5', 'R', ' ', 'S', 'E', 'R', 'I', 'A', 'L' };
static const uint8_t A_PROTO[]  = { 0x35, 0x0C, 0x35, 0x03, 0x19, 0x01, 0x00, 0x35, 0x05, 0x19, 0x00, 0x03, 0x08, SPP_CHANNEL };
static const Attr_t ATTRS[] = {
	{ 0x0000, sizeof A_HANDLE, A_HANDLE }, { 0x0001, sizeof A_CLASS, A_CLASS }, { 0x0004, sizeof A_PROTO, A_PROTO },
	{ 0x0005, sizeof A_BROWSE, A_BROWSE }, { 0x0006, sizeof A_LANG, A_LANG }, { 0x0009, sizeof A_PROF, A_PROF },
	{ 0x0100, sizeof A_NAME, A_NAME },
};

/* a data element's header: its type (the top 5 bits), where the data starts and how long it is. 0: it is not whole */
static bool de(const uint8_t *p, uint16_t n, uint8_t *type, uint16_t *hdr, uint32_t *len)
{
	uint8_t sz;

	if (n < 1u)
		return false;
	*type = p[0] >> 3;
	sz = p[0] & 7u;
	if (sz <= 4u) {
		*hdr = 1;
		*len = (uint32_t)1u << sz;
		if (*type == 0)
			*len = 0;                    /* nil */
	} else if (sz == 5u && n >= 2u) {
		*hdr = 2; *len = p[1];
	} else if (sz == 6u && n >= 3u) {
		*hdr = 3; *len = (uint32_t)(p[1] << 8 | p[2]);
	} else
		return false;
	return *hdr + *len <= n;
}

static bool uuid_ours(const uint8_t *p, uint32_t len)
{
	uint32_t u;

	if (len == 2u)
		u = (uint32_t)(p[0] << 8 | p[1]);
	else if (len == 4u && p[0] == 0 && p[1] == 0)
		u = (uint32_t)(p[2] << 8 | p[3]);
	else if (len == 16u && p[0] == 0 && p[1] == 0 && p[4] == 0 && p[5] == 0 && p[6] == 0x10 && p[7] == 0 && p[8] == 0x80
	         && p[9] == 0 && p[10] == 0 && p[11] == 0x80 && p[12] == 0x5F && p[13] == 0x9B && p[14] == 0x34 && p[15] == 0xFB)
		u = (uint32_t)(p[2] << 8 | p[3]);
	else
		return false;
	return u == 0x0100u || u == 0x0003u || u == 0x1101u || u == 0x1002u;
}

/* does a ServiceSearchPattern (a sequence of UUIDs) match the record: every UUID in it is one of the record's */
static bool pattern_ok(const uint8_t *p, uint16_t n, uint16_t *used)
{
	uint8_t t;
	uint16_t h;
	uint32_t l;
	const uint8_t *q;
	bool ok = true;

	if (!de(p, n, &t, &h, &l) || t != 6)
		return false;
	*used = (uint16_t)(h + l);
	for (q = p + h; q < p + h + l; ) {
		uint8_t t2;
		uint16_t h2;
		uint32_t l2;
		if (!de(q, (uint16_t)(p + h + l - q), &t2, &h2, &l2) || t2 != 3)
			return false;
		if (!uuid_ours(q + h2, l2))
			ok = false;
		q += h2 + l2;
	}
	return ok;
}

/* an attribute id list: is attribute `id` asked for (a 16 bit id, or a range in a 32 bit element) */
static bool attr_wanted(const uint8_t *p, uint32_t n, uint16_t id)
{
	const uint8_t *e = p + n;

	while (p < e) {
		uint8_t t;
		uint16_t h;
		uint32_t l;
		if (!de(p, (uint16_t)(e - p), &t, &h, &l) || t != 1)
			return false;
		if (l == 2u && (uint16_t)(p[h] << 8 | p[h + 1]) == id)
			return true;
		if (l == 4u && id >= (uint16_t)(p[h] << 8 | p[h + 1]) && id <= (uint16_t)(p[h + 2] << 8 | p[h + 3]))
			return true;
		p += h + l;
	}
	return false;
}

/* the record's attributes that the list asks for, as one DataElementSequence, at o; its size */
static uint16_t attr_list(uint8_t *o, const uint8_t *ids, uint32_t idn)
{
	uint16_t n = 2;

	for (unsigned i = 0; i < sizeof ATTRS / sizeof ATTRS[0]; i++)
		if (attr_wanted(ids, idn, ATTRS[i].id)) {
			o[n++] = 0x09;
			o[n++] = (uint8_t)(ATTRS[i].id >> 8);
			o[n++] = (uint8_t)ATTRS[i].id;
			mcopy(o + n, ATTRS[i].v, ATTRS[i].len);
			n = (uint16_t)(n + ATTRS[i].len);
		}
	o[0] = 0x35;
	o[1] = (uint8_t)(n - 2u);
	return n;
}

/* One SDP response to the phone (PDU id pid, its transaction id, `n` parameter bytes already at s_tx[9]) */
static void sdp_reply(const Chan_t *c, uint8_t pid, const uint8_t *tid, uint16_t n)
{
	s_tx[4] = pid;
	s_tx[5] = tid[0];
	s_tx[6] = tid[1];
	s_tx[7] = (uint8_t)(n >> 8);
	s_tx[8] = (uint8_t)n;
	l2send(c->rcid, (uint16_t)(5u + n));
}

static void sdp_error(const Chan_t *c, const uint8_t *tid, uint16_t code)
{
	s_tx[9] = (uint8_t)(code >> 8);
	s_tx[10] = (uint8_t)code;
	sdp_reply(c, 0x01, tid, 2);
}

static void sdp_pdu(const Chan_t *c, const uint8_t *d, uint16_t n)
{
	uint8_t pid, t;
	uint16_t plen, used = 0, h, m;
	uint32_t l;
	const uint8_t *v;

	if (n < 5u)
		return;
	pid = d[0];
	plen = (uint16_t)(d[3] << 8 | d[4]);
	v = d + 5;
	if (plen > n - 5u)
		return;
	if (pid == 0x02u) {                  /* ServiceSearchRequest: the pattern, the most records */
		bool hit;

		if (plen < 4u || !de(v, plen, &t, &h, &l) || t != 6 || (uint32_t)h + l + 2u > plen) {
			sdp_error(c, d + 1, 0x0003);   /* invalid request syntax */
			return;
		}
		used = (uint16_t)(h + l);
		hit = pattern_ok(v, plen, &m) && (v[used] << 8 | v[used + 1]) != 0;
		s_tx[9] = 0; s_tx[10] = hit; s_tx[11] = 0; s_tx[12] = hit;       /* total and current record counts */
		m = 4;
		if (hit) {
			s_tx[9 + m++] = (uint8_t)(REC_HANDLE >> 24);
			s_tx[9 + m++] = (uint8_t)(REC_HANDLE >> 16);
			s_tx[9 + m++] = (uint8_t)(REC_HANDLE >> 8);
			s_tx[9 + m++] = (uint8_t)REC_HANDLE;
		}
		s_tx[9 + m++] = 0;               /* no continuation */
		sdp_reply(c, 0x03, d + 1, m);
	} else if (pid == 0x04u) {           /* ServiceAttributeRequest: the record handle, max bytes, the attribute id list */
		if (plen < 8u || !de(v + 6, (uint16_t)(plen - 6u), &t, &h, &l) || t != 6) {
			sdp_error(c, d + 1, 0x0003);
			return;
		}
		if (((uint32_t)v[0] << 24 | (uint32_t)v[1] << 16 | (uint32_t)v[2] << 8 | v[3]) != REC_HANDLE) {
			sdp_error(c, d + 1, 0x0002);   /* invalid service record handle */
			return;
		}
		m = attr_list(s_tx + 11, v + 6 + h, l);
		s_tx[9] = (uint8_t)(m >> 8);
		s_tx[10] = (uint8_t)m;
		s_tx[11 + m] = 0;
		sdp_reply(c, 0x05, d + 1, (uint16_t)(m + 3u));
	} else if (pid == 0x06u) {           /* ServiceSearchAttributeRequest: the pattern, max bytes, the attribute id list */
		uint8_t t2;
		uint16_t h2;
		uint32_t l2;

		if (plen < 4u || !de(v, plen, &t, &h, &l) || t != 6 || (uint32_t)h + l + 2u > plen) {
			sdp_error(c, d + 1, 0x0003);
			return;
		}
		used = (uint16_t)(h + l);
		if (!de(v + used + 2, (uint16_t)(plen - used - 2u), &t2, &h2, &l2) || t2 != 6) {
			sdp_error(c, d + 1, 0x0003);
			return;
		}
		if (!pattern_ok(v, plen, &m)) {  /* nothing matches: an empty list of lists */
			s_tx[9] = 0; s_tx[10] = 2; s_tx[11] = 0x35; s_tx[12] = 0; s_tx[13] = 0;
			sdp_reply(c, 0x07, d + 1, 5);
			return;
		}
		m = attr_list(s_tx + 13, v + used + 2 + h2, l2);   /* the record's attributes */
		s_tx[11] = 0x35;                 /* in a sequence of records */
		s_tx[12] = (uint8_t)m;
		m = (uint16_t)(m + 2u);
		s_tx[9] = (uint8_t)(m >> 8);
		s_tx[10] = (uint8_t)m;
		s_tx[9 + 2 + m] = 0;
		sdp_reply(c, 0x07, d + 1, (uint16_t)(m + 3u));
	} else
		sdp_error(c, d + 1, 0x0001);     /* unsupported SDP version / request */
}

/* ------------------------------------------------------------------------------------------------- RFCOMM */
uint8_t SPP_Fcs(const uint8_t *data, uint8_t len)
{
	uint8_t crc = 0xFF;

	while (len--) {
		crc ^= *data++;
		for (int k = 0; k < 8; k++)
			crc = (uint8_t)((crc & 1u) ? (crc >> 1) ^ 0xE0u : crc >> 1);
	}
	return (uint8_t)(0xFFu - crc);
}

/* One RFCOMM frame to the phone. cr: the C/R bit as we set it (we are the responder: 1 for UA and DM, 0 for commands and
 * data). len bytes of data follow the header. */
static int rf_send(const Chan_t *c, uint8_t dlci, uint8_t cr, uint8_t ctrl, const uint8_t *data, uint16_t len)
{
	uint8_t *p = s_tx + 4;
	unsigned k = 0;
	uint8_t fcs_len = (ctrl & 0xEFu) == 0xEFu ? 2u : 3u;   /* UIH: the address and control; else also the length */

	p[k++] = (uint8_t)(dlci << 2 | cr << 1 | 1u);
	p[k++] = ctrl;
	if (len < 128u)
		p[k++] = (uint8_t)(len << 1 | 1u);
	else {
		p[k++] = (uint8_t)(len << 1);
		p[k++] = (uint8_t)(len >> 7);
	}
	for (uint16_t i = 0; i < len; i++)
		p[k + i] = data[i];
	k += len;
	p[k] = SPP_Fcs(p, fcs_len);
	return l2send(c->rcid, (uint16_t)(k + 1u));
}

/* credits for the phone: a UIH frame with the P/F bit set, no data, the credit byte after the length */
static int rf_credit(const Chan_t *c, uint8_t credits)
{
	uint8_t *p = s_tx + 4;

	p[0] = (uint8_t)(DLCI_OURS << 2 | 1u);
	p[1] = 0xFF;
	p[2] = 1;                            /* length 0 */
	p[3] = credits;
	p[4] = SPP_Fcs(p, 2);
	return l2send(c->rcid, 5);
}

static Chan_t *rfcomm_chan(void)
{
	for (unsigned i = 0; i < 2; i++)
		if (s_ch[i].lcid && s_ch[i].psm == PSM_RFCOMM)
			return &s_ch[i];
	return 0;
}

/* a multiplexer message in a UIH frame on DLCI 0 (cr 0: ours, a command; the type byte's C/R bit says what it is) */
static void mcc_send(const Chan_t *c, uint8_t type, uint8_t cmd, const uint8_t *v, uint8_t n)
{
	uint8_t b[16];

	b[0] = (uint8_t)(type << 2 | (cmd ? 2u : 0u) | 1u);
	b[1] = (uint8_t)(n << 1 | 1u);
	for (uint8_t i = 0; i < n; i++)
		b[2 + i] = v[i];
	rf_send(c, 0, 0, 0xEF, b, (uint16_t)(n + 2u));
}

static void send_msc(const Chan_t *c)
{
	uint8_t v[2] = { (uint8_t)(DLCI_OURS << 2 | 3u), 0x8D };   /* EA, RTC, RTR, DV: ready for data */

	mcc_send(c, 0x38, 1, v, 2);
}

static void mcc(const Chan_t *c, const uint8_t *d, uint16_t n)
{
	while (n >= 2u) {
		uint8_t type = d[0] >> 2, cr = (d[0] >> 1) & 1u, len;
		uint8_t v[16];

		if (!(d[1] & 1u))
			return;                      /* a length of more than 127 bytes: not used by anything we answer */
		len = d[1] >> 1;
		if (len > 16u || 2u + len > n)
			return;
		for (uint8_t i = 0; i < len; i++)
			v[i] = d[2 + i];
		if (cr) {                        /* a command from the phone: answer it */
			switch (type) {
			case 0x20:                   /* PN: dlci, frame type and credit bits, priority, timer, N1, retries, credits */
				if (len == 8u) {
					uint16_t n1 = get16(v + 4);

					if ((v[1] >> 4) == 0xF) {
						s_rf.credit = true;
						s_rf.credits = v[7];
						v[1] = 0xE0;
						v[7] = SPP_CREDITS;
					} else {
						s_rf.credit = false;
						v[1] = 0;
						v[7] = 0;
					}
					s_rf.n1 = (uint8_t)(n1 > SPP_FRAME_MAX ? SPP_FRAME_MAX : n1);
					put16(v + 4, s_rf.n1);
					v[3] = 0;
					v[6] = 0;
					mcc_send(c, 0x20, 0, v, 8);
				}
				break;
			case 0x38:                   /* MSC: the phone's lines */
				if (len >= 2u) {
					s_rf.fc = (v[1] & 2u) != 0;
					mcc_send(c, 0x38, 0, v, len);
				}
				break;
			case 0x24:                   /* RPN: the port settings; a request has the dlci only */
				if (len == 1u) {
					uint8_t r[8] = { v[0], 0x07, 0x03, 0x00, 0x11, 0x13, 0x00, 0x00 };   /* 115200, 8N1 */
					mcc_send(c, 0x24, 0, r, 8);
				} else
					mcc_send(c, 0x24, 0, v, len);
				break;
			case 0x08:                   /* test: echoed */
			case 0x28:                   /* FCon */
			case 0x18:                   /* FCoff */
				mcc_send(c, type, 0, v, len);
				break;
			default: {                   /* not supported: NSC, with the command's type byte */
				uint8_t t = d[0];
				mcc_send(c, 0x04, 0, &t, 1);
				break;
			}
			}
		}
		d += 2u + len;
		n = (uint16_t)(n - 2u - len);
	}
}

static void rf_frame(const Chan_t *c, const uint8_t *d, uint16_t n)
{
	uint8_t addr, ctrl, dlci, fcs_n, pf;
	uint16_t len, hl;
	uint8_t cb;
	const uint8_t *data;

	if (n < 4u)
		return;
	addr = d[0];
	ctrl = d[1];
	dlci = addr >> 2;
	pf = (ctrl & 0x10u) != 0;
	if (d[2] & 1u) {
		len = d[2] >> 1;
		hl = 3;
	} else {
		if (n < 5u)
			return;
		len = (uint16_t)((d[2] >> 1) | d[3] << 7);
		hl = 4;
	}
	/* A UIH frame with the P/F bit set carries a credit byte between the length and the data once credit based flow control was agreed
	 * (RFCOMM 6.5.2); the length does not count it (Windows, 2026-12-22: 'hello' arrived and was dropped for a bad FCS before this). */
	cb = (ctrl & 0xEFu) == 0xEFu && pf && dlci != 0 && s_rf.credit ? 1u : 0u;
	if ((uint16_t)(hl + cb + len + 1u) > n)
		return;
	data = d + hl + cb;
	fcs_n = (ctrl & 0xEFu) == 0xEFu ? 2u : (uint8_t)hl;
	if (SPP_Fcs(d, fcs_n) != d[hl + cb + len])
		return;                          /* a damaged frame: dropped, the phone sends it again if it matters */

	switch (ctrl & 0xEFu) {
	case 0x2F:                           /* SABM */
		if (dlci == 0) {
			s_rf.mux = true;
			rf_send(c, 0, 1, (uint8_t)(0x63 | (pf ? 0x10u : 0u)), 0, 0);
		} else if (dlci == DLCI_OURS && s_rf.mux) {
			s_rf.open = true;
			if (!s_rf.n1)
				s_rf.n1 = 127;
			rf_send(c, dlci, 1, (uint8_t)(0x63 | (pf ? 0x10u : 0u)), 0, 0);
			send_msc(c);
		} else
			rf_send(c, dlci, 1, 0x1F, 0, 0);   /* DM: no such channel */
		break;
	case 0x43:                           /* DISC */
		if (dlci == 0) {
			rf_send(c, 0, 1, 0x73, 0, 0);
			rfcomm_reset();
		} else if (dlci == DLCI_OURS) {
			s_rf.open = false;
			rf_send(c, dlci, 1, 0x73, 0, 0);
		} else
			rf_send(c, dlci, 1, 0x1F, 0, 0);
		break;
	case 0xEF:                           /* UIH */
		if (dlci == 0)
			mcc(c, data, len);
		else if (dlci == DLCI_OURS && s_rf.open) {
			if (cb)                      /* credits from the phone */
				s_rf.credits = (uint16_t)(s_rf.credits + d[hl]);
			if (len && s_h && s_h->rx)
				s_h->rx(data, len);
			if (s_rf.credit && len)      /* one frame taken: the phone may send one more (a frame with no data and one credit) */
				rf_credit(c, 1);
		}
		break;
	default:                             /* UA, DM from the phone: nothing of ours is waiting */
		break;
	}
}

/* ------------------------------------------------------------------------------------------------- the frame level */
static void l2_frame(const uint8_t *f, uint16_t len)
{
	uint16_t cid = get16(f + 2), n = get16(f);
	Chan_t *c;

	if (cid == CID_SIG) {
		l2_sig(f + 4, n);
		return;
	}
	c = chan_by_lcid(cid);
	if (!c || c->wait)
		return;
	if (c->psm == PSM_SDP)
		sdp_pdu(c, f + 4, n);
	else if (c->psm == PSM_RFCOMM)
		rf_frame(c, f + 4, n);
	(void)len;
}

void SPP_Init(const SppHost_t *host) { s_h = host; s_up = false; s_secure = false; }

void SPP_Secure(bool on)
{
	s_secure = on;
	if (!on || !s_up)
		return;
	for (unsigned i = 0; i < 2; i++)     /* answers that waited */
		if (s_ch[i].lcid && s_ch[i].wait) {
			uint8_t id = s_ch[i].wait;
			s_ch[i].wait = 0;
			conn_ok(&s_ch[i], id);
		}
}

void SPP_LinkUp(uint16_t handle)
{
	s_handle = handle;
	s_up = true;
	s_secure = false;
	s_ch[0].lcid = s_ch[1].lcid = 0;
	s_rx_n = s_rx_need = 0;
	rfcomm_reset();
}

void SPP_LinkDown(void)
{
	s_up = false;
	s_secure = false;
	s_ch[0].lcid = s_ch[1].lcid = 0;
	s_rx_n = s_rx_need = 0;
	rfcomm_reset();
}

void SPP_Acl(uint16_t handle, uint8_t flags, const uint8_t *data, uint16_t len)
{
	if (!s_up || handle != s_handle)
		return;
	if ((flags & 3u) != 1u) {            /* the first packet of a frame: 2 (from the controller) or 0 */
		s_rx_n = s_rx_need = 0;
		if (len < 4u)
			return;
		if ((uint32_t)get16(data) + 4u > sizeof s_rx)   /* more than we accept: skip it, to the next first packet */
			return;
		s_rx_need = (uint16_t)(get16(data) + 4u);
	} else if (!s_rx_need)
		return;
	if ((uint32_t)s_rx_n + len > s_rx_need)
		len = (uint16_t)(s_rx_need - s_rx_n);
	mcopy(s_rx + s_rx_n, data, len);
	s_rx_n = (uint16_t)(s_rx_n + len);
	if (s_rx_n == s_rx_need) {
		uint16_t n = s_rx_need;

		s_rx_n = s_rx_need = 0;
		l2_frame(s_rx, n);
	}
}

bool SPP_Open(void) { return s_up && s_rf.open; }

int SPP_Write(const uint8_t *data, uint16_t len)
{
	Chan_t *c = rfcomm_chan();
	uint16_t n, mtu_room;

	if (!SPP_Open() || !c || s_rf.fc || !len || (s_rf.credit && s_rf.credits == 0))
		return 0;
	mtu_room = c->mtu > 6u ? (uint16_t)(c->mtu - 6u) : 0u;   /* the RFCOMM header (4) and its FCS (1) and a long length (1) are in the MTU */
	n = len;
	if (n > s_rf.n1)
		n = s_rf.n1;
	if (n > mtu_room)
		n = mtu_room;
	if (n > 100u)
		n = 100;                         /* our tx buffer */
	if (!n)
		return 0;
	if (rf_send(c, DLCI_OURS, 0, 0xEF, data, n) != 0)
		return 0;                        /* the controller had no room: nothing was used, try again later */
	if (s_rf.credit)
		s_rf.credits--;
	return n;
}
