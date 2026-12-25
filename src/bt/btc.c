/* Open-UV5R-Mini: classic Bluetooth session over standard HCI (see btc.h). Written from the Bluetooth Core Specification. */
#include "bt/btc.h"
#include "bt/spp.h"

#define QN 12u

typedef struct { uint16_t op; uint8_t n; uint8_t p[24]; } Cmd_t;

static const BtcHost_t *s_h;
static char     s_name[24];
static uint32_t s_cod;
static Cmd_t    s_q[QN];
static uint8_t  s_qh, s_qn;
static bool     s_busy, s_ready, s_pairable, s_scan_sent, s_redial, s_redial_call;
static uint8_t  s_call_addr[6];          /* the device BTC_Call was asked for */
static bool     s_calling;               /* we paged a device and want it authenticated (and paired if it has no key) when the link is up */
static uint16_t s_acl_use, s_acl_credits;
static bool     s_linked;
static uint16_t s_link;
static uint8_t  s_addr[6];
static int32_t  s_number = -1;
static bool     s_enc_asked;
static uint8_t  s_key_addr[6], s_key[16];   /* the link key of the last pairing, kept while the app runs (legacy pairing has no numbers to compare) */
static bool     s_key_ok;

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static void pump(void)
{
	uint8_t b[3 + 248];
	Cmd_t *c;
	unsigned n;

	if (s_busy || !s_qn || !s_h || !s_h->cmd)
		return;
	c = &s_q[s_qh];
	b[0] = (uint8_t)c->op;
	b[1] = (uint8_t)(c->op >> 8);
	if (c->op == BTC_OP_WRITE_NAME) {    /* 248 bytes, the name and zeros */
		for (n = 0; n < 248u; n++)
			b[3 + n] = n < sizeof s_name - 1u && s_name[n] ? (uint8_t)s_name[n] : 0;
		b[2] = 248;
		n = 3u + 248u;
	} else {
		b[2] = c->n;
		for (n = 0; n < c->n; n++)
			b[3 + n] = c->p[n];
		n = 3u + c->n;
	}
	s_qh = (uint8_t)((s_qh + 1u) % QN);
	s_qn--;
	s_busy = true;
	if (s_h->cmd(b, (uint16_t)n) != 0)
		s_busy = false;                  /* not taken: forget it (the controller never saw it, so no answer is coming) */
	if (!s_busy)
		pump();
}

static void queue(uint16_t op, const uint8_t *p, uint8_t n)
{
	Cmd_t *c;

	if (s_qn >= QN)
		return;                          /* full: what is asked later repeats it */
	c = &s_q[(s_qh + s_qn) % QN];
	c->op = op;
	c->n = n;
	for (uint8_t i = 0; i < n; i++)
		c->p[i] = p[i];
	s_qn++;
	pump();
}

static void queue_addr(uint16_t op, const uint8_t *addr, const uint8_t *extra, uint8_t ne)
{
	uint8_t p[24];

	for (uint8_t i = 0; i < 6; i++)
		p[i] = addr[i];
	for (uint8_t i = 0; i < ne; i++)
		p[6 + i] = extra[i];
	queue(op, p, (uint8_t)(6u + ne));
}

static void queue_scan(void)
{
	uint8_t v = s_pairable ? 3u : 0u;    /* inquiry and page scan: found and connectable; or neither */

	queue(BTC_OP_WRITE_SCAN, &v, 1);
}

/* ------------------------------------------------------------------------------------------------- toward the phone */
static int acl_out(uint16_t handle, const uint8_t *f, uint16_t len)
{
	static uint8_t pkt[4 + 256];
	uint16_t pieces, at = 0;

	if (!s_acl_use || !s_h || !s_h->acl)
		return -1;
	pieces = (uint16_t)((len + s_acl_use - 1u) / s_acl_use);
	if (pieces > s_acl_credits)
		return -1;                       /* the controller has no buffer for it now */
	for (uint16_t k = 0; k < pieces; k++) {
		uint16_t n = (uint16_t)(len - at < s_acl_use ? len - at : s_acl_use);
		uint16_t hf = (uint16_t)((handle & 0x0FFFu) | (k ? 0x1000u : 0x2000u));   /* continuing, or the start (flushable) */

		pkt[0] = (uint8_t)hf; pkt[1] = (uint8_t)(hf >> 8);
		pkt[2] = (uint8_t)n; pkt[3] = (uint8_t)(n >> 8);
		for (uint16_t i = 0; i < n; i++)
			pkt[4 + i] = f[at + i];
		if (s_h->acl(pkt, (uint16_t)(4u + n)) != 0)
			return -1;
		s_acl_credits--;
		at = (uint16_t)(at + n);
	}
	return 0;
}

static void spp_rx(const uint8_t *d, uint16_t n) { if (s_h && s_h->rx) s_h->rx(d, n); }

static void spp_auth(uint16_t handle)
{
	uint8_t p[2];

	if (!s_linked || handle != s_link)
		return;
	p[0] = (uint8_t)handle; p[1] = (uint8_t)(handle >> 8);
	s_enc_asked = false;
	queue(BTC_OP_AUTH_REQ, p, 2);
}

static const SppHost_t SPP_HOST = { acl_out, spp_rx, spp_auth };

/* ------------------------------------------------------------------------------------------------- set-up */
void BTC_Init(const BtcHost_t *host, const char *name, uint32_t class_of_device)
{
	s_h = host;
	s_cod = class_of_device;
	for (unsigned i = 0; i < sizeof s_name; i++)
		s_name[i] = 0;
	for (unsigned i = 0; i < sizeof s_name - 1u && name && name[i]; i++)
		s_name[i] = name[i];
	s_qh = s_qn = 0;
	s_busy = s_ready = s_scan_sent = false;
	s_linked = false;
	s_acl_use = s_acl_credits = 0;
	s_number = -1;
	SPP_Init(&SPP_HOST);
}

void BTC_Start(void)
{
	static const uint8_t mask[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F };
	uint8_t one = BTC_SSP;
	uint8_t cod[3] = { (uint8_t)s_cod, (uint8_t)(s_cod >> 8), (uint8_t)(s_cod >> 16) };

	queue(BTC_OP_RESET, 0, 0);
	queue(BTC_OP_READ_BUFSIZE, 0, 0);
	queue(BTC_OP_SET_EVMASK, mask, 8);
	queue(BTC_OP_WRITE_SSP, &one, 1);
	queue(BTC_OP_WRITE_NAME, 0, 0);
	queue(BTC_OP_WRITE_COD, cod, 3);
	queue_scan();
	s_scan_sent = true;
}

void BTC_Pairable(bool on)
{
	if (on == s_pairable)
		return;
	s_pairable = on;
	if (s_ready || s_scan_sent)
		queue_scan();
}

bool BTC_Pairable_State(void) { return s_pairable; }
int32_t BTC_Number(void) { return s_number; }
bool BTC_Linked(void) { return s_linked; }
bool BTC_Ready(void) { return s_ready; }
bool BTC_Open(void) { return SPP_Open(); }

/* call any device (headphones in pairing mode, say): we page it, and when the link is up we authenticate, which pairs when there is no key */
bool BTC_Call(const uint8_t addr[6])
{
	uint8_t x[13];

	for (unsigned i = 0; i < 6; i++)
		s_call_addr[i] = addr[i];
	if (s_linked) {                      /* drop the link first (a link that is gone but not yet reported also ends here), then call */
		uint8_t q[3] = { (uint8_t)s_link, (uint8_t)(s_link >> 8), 0x13 };

		s_redial_call = true;
		queue(BTC_OP_DISCONNECT, q, 3);
		return true;
	}
	for (unsigned i = 0; i < 6; i++)
		x[i] = addr[i];
	x[6] = 0x18; x[7] = 0xCC;
	x[8] = 1; x[9] = 0;
	x[10] = x[11] = 0;
	x[12] = 0;
	s_pairable = true;                   /* we start the pairing: answer its questions */
	s_calling = true;
	queue(0x0405u, x, 13);
	return true;
}

/* call the phone or PC whose link key we hold (the last pairing): we are the master of the link, it opens the channel */
bool BTC_Reconnect(void)
{
	uint8_t x[13];

	if (!s_key_ok)
		return false;
	if (s_linked) {                      /* drop the link first, then call */
		uint8_t q[3] = { (uint8_t)s_link, (uint8_t)(s_link >> 8), 0x13 };
		s_redial = true;
		queue(BTC_OP_DISCONNECT, q, 3);
		return true;
	}
	for (unsigned i = 0; i < 6; i++)
		x[i] = s_key_addr[i];
	x[6] = 0x18; x[7] = 0xCC;            /* DM1 DH1 DM3 DH3 DM5 DH5 */
	x[8] = 1; x[9] = 0;                  /* page scan repetition mode R1, reserved */
	x[10] = x[11] = 0;                   /* clock offset not known */
	x[12] = 0;                           /* no role switch */
	queue(0x0405u, x, 13);
	return true;
}
int  BTC_Write(const uint8_t *data, uint16_t len) { return SPP_Write(data, len); }

void BTC_Confirm(bool yes)
{
	if (s_number < 0 || !s_linked)
		return;
	queue_addr(yes ? BTC_OP_CONFIRM_REPLY : BTC_OP_CONFIRM_NEG, s_addr, 0, 0);
	s_number = -1;
}

/* ------------------------------------------------------------------------------------------------- from the controller */
bool BTC_Reconnect(void);
static void link_gone(void)
{
	if (s_linked)
		SPP_LinkDown();
	s_linked = false;
	s_number = -1;
	s_enc_asked = false;
	queue_scan();                        /* the controller drops its scans while a link is up (tried on a radio): ask for them again */
	if (s_redial) {
		s_redial = false;
		BTC_Reconnect();
	}
	if (s_redial_call) {
		s_redial_call = false;
		BTC_Call(s_call_addr);
	}
}

void BTC_Event(const uint8_t *e, uint16_t len)
{
	uint8_t code, plen;
	const uint8_t *p;

	if (len < 2u)
		return;
	code = e[0];
	plen = e[1];
	if ((uint16_t)(2u + plen) > len)
		return;
	p = e + 2;
	switch (code) {
	case 0x0E:                           /* command complete: commands allowed, opcode, return parameters */
	case 0x0F:                           /* command status: status, commands allowed, opcode */
		if (code == 0x0E ? plen >= 3u : plen >= 4u) {
			uint16_t op = code == 0x0E ? le16(p + 1) : le16(p + 2);
			if (code == 0x0E && op == BTC_OP_READ_BUFSIZE && plen >= 11u && p[3] == 0) {
				uint16_t mtu = le16(p + 4);
				s_acl_use = mtu > 256u ? 256u : mtu;
				s_acl_credits = le16(p + 7);
			}
			if (code == 0x0E && op == BTC_OP_WRITE_SCAN)
				s_ready = true;
			s_busy = false;
		}
		pump();
		break;
	case 0x04:                           /* connection request: address, class, link type */
		if (plen >= 10u) {
			if (p[9] != 1u || !s_pairable || s_linked) {   /* not an ACL link, not now, or one already */
				uint8_t reason = s_linked ? 0x0Du : 0x0Fu;
				queue_addr(BTC_OP_REJECT, p, &reason, 1);
			} else {
				uint8_t role = 1;            /* stay the slave */
				queue_addr(BTC_OP_ACCEPT, p, &role, 1);
			}
		}
		break;
	case 0x03:                           /* connection complete: status, handle, address, type, encryption */
		if (plen >= 11u && p[0] == 0 && !s_linked && p[9] == 1u) {
			s_link = (uint16_t)(le16(p + 1) & 0x0FFFu);
			s_linked = true;
			for (unsigned i = 0; i < 6; i++)
				s_addr[i] = p[3 + i];
			SPP_LinkUp(s_link);
			if (p[10])
				SPP_Secure(true);
			if (s_calling) {
				s_calling = false;
				spp_auth(s_link);
			}
		} else if (plen >= 1u && p[0] != 0)
			s_calling = false;
		break;
	case 0x05:                           /* disconnection complete: status, handle, reason */
		if (plen >= 4u && p[0] == 0 && s_linked && (le16(p + 1) & 0x0FFFu) == s_link)
			link_gone();
		break;
	case 0x17:                           /* link key request: the one kept, if it is for this address */
		if (plen >= 6u) {
			bool same = s_key_ok;

			for (unsigned i = 0; i < 6u; i++)
				if (p[i] != s_key_addr[i])
					same = false;
			if (same)
				queue_addr(BTC_OP_LINKKEY_REPLY, p, s_key, 16);
			else
				queue_addr(BTC_OP_LINKKEY_NEG, p, 0, 0);
		}
		break;
	case 0x18:                           /* link key notification: address, key, type (a new pairing) */
		if (plen >= 22u) {
			for (unsigned i = 0; i < 6u; i++)
				s_key_addr[i] = p[i];
			for (unsigned i = 0; i < 16u; i++)
				s_key[i] = p[6 + i];
			s_key_ok = true;
		}
		break;
	case 0x16:                           /* PIN code request (legacy pairing): the fixed PIN while pairing is on, else no */
		if (plen >= 6u) {
			if (s_pairable && s_linked) {
				uint8_t x[17] = { 4, '0', '0', '0', '0' };   /* length, then the PIN padded to 16 */
				queue_addr(BTC_OP_PIN_REPLY, p, x, 17);
			} else
				queue_addr(BTC_OP_PIN_NEG, p, 0, 0);
		}
		break;
	case 0x31:                           /* IO capability request: display and yes/no, no out of band, MITM protection, no bonding */
		if (plen >= 6u) {
			if (s_pairable && s_linked) {
#if BTC_JUSTWORKS
				uint8_t x[3] = { 3, 0, 0 };      /* no input, no output: Just Works, no man-in-the-middle protection, no bonding */
#else
				uint8_t x[3] = { 1, 0, 1 };      /* display and yes/no, protection against a man in the middle */
#endif
				queue_addr(BTC_OP_IOCAP_REPLY, p, x, 3);
			} else {
				uint8_t why = 0x18;      /* pairing not allowed */
				queue_addr(BTC_OP_IOCAP_NEG, p, &why, 1);
			}
		}
		break;
	case 0x33:                           /* user confirmation request: address, the number to compare */
		if (plen >= 10u) {
#if BTC_JUSTWORKS
			queue_addr(s_pairable && s_linked ? BTC_OP_CONFIRM_REPLY : BTC_OP_CONFIRM_NEG, p, 0, 0);   /* nothing to compare: yes */
#else
			uint32_t v = (uint32_t)p[6] | (uint32_t)p[7] << 8 | (uint32_t)p[8] << 16 | (uint32_t)p[9] << 24;
			if (s_pairable && s_linked) {
				s_number = (int32_t)(v % 1000000u);
				for (unsigned i = 0; i < 6; i++)
					s_addr[i] = p[i];
			} else
				queue_addr(BTC_OP_CONFIRM_NEG, p, 0, 0);
#endif
		}
		break;
	case 0x36:                           /* simple pairing complete: status, address */
		s_number = -1;
		break;
	case 0x06:                           /* authentication complete: status, handle */
		if (plen >= 3u && s_linked && (le16(p + 1) & 0x0FFFu) == s_link) {
			uint8_t q[3] = { (uint8_t)s_link, (uint8_t)(s_link >> 8), 0 };
			if (p[0] == 0) {
				if (!s_enc_asked) {      /* now switch encryption on */
					q[2] = 1;
					s_enc_asked = true;
					queue(BTC_OP_SET_ENCRYPT, q, 3);
				}
			} else if (p[0] == 0x06 && s_key_ok) {   /* the other side has no key for us (it was erased): forget ours and pair again */
					s_key_ok = false;
					spp_auth(s_link);
				} else {                     /* it failed: drop the link (reason 5, authentication failure) */
				q[2] = 0x05;
				queue(BTC_OP_DISCONNECT, q, 3);
			}
		}
		break;
	case 0x08:                           /* encryption change: status, handle, on or off */
		if (plen >= 4u && s_linked && (le16(p + 1) & 0x0FFFu) == s_link)
			SPP_Secure(p[0] == 0 && p[3] != 0);
		break;
	case 0x13:                           /* number of completed packets: the controller has room again */
		if (plen >= 1u && plen >= 1u + 4u * p[0]) {
			for (uint8_t i = 0; i < p[0]; i++)
				if (s_linked && (le16(p + 1 + 4u * i) & 0x0FFFu) == s_link)
					s_acl_credits = (uint16_t)(s_acl_credits + le16(p + 3 + 4u * i));
		}
		break;
	default:
		break;
	}
}

void BTC_Acl(const uint8_t *pkt, uint16_t len)
{
	uint16_t hf, dl;

	if (len < 4u)
		return;
	hf = le16(pkt);
	dl = le16(pkt + 2);
	if ((uint16_t)(4u + dl) > len)
		return;
	SPP_Acl((uint16_t)(hf & 0x0FFFu), (uint8_t)((hf >> 12) & 3u), pkt + 4, dl);
}
