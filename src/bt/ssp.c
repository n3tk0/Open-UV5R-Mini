/* Open-UV5R-Mini: secure simple pairing cryptography (see ssp.h). Written from the Bluetooth Core Specification, Vol 2 Part H, and FIPS 180-4
 * (SHA-256) and the SEC 2 curve secp192r1 (P-192). No 64 bit arithmetic: the numbers are 12 limbs of 16 bits, least significant first. */
#include "bt/ssp.h"

/* ---------------------------------------------------------------------------------------------- SHA-256 */
static const uint32_t K[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
	0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
	0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
	0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
	0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
	0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

typedef struct { uint32_t h[8]; uint8_t buf[64]; uint32_t n; uint32_t total; } Sha_t;

static void sha_block(Sha_t *s, const uint8_t *p)
{
	uint32_t w[64], a, b, c, d, e, f, g, h;

	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for (int i = 16; i < 64; i++) {
		uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
		uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));

		h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
	}
	s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha_init(Sha_t *s)
{
	static const uint32_t iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };

	for (int i = 0; i < 8; i++)
		s->h[i] = iv[i];
	s->n = 0;
	s->total = 0;
}

static void sha_update(Sha_t *s, const uint8_t *p, uint32_t len)
{
	s->total += len;
	while (len--) {
		s->buf[s->n++] = *p++;
		if (s->n == 64) {
			sha_block(s, s->buf);
			s->n = 0;
		}
	}
}

static void sha_final(Sha_t *s, uint8_t out[32])
{
	uint32_t bits_hi = s->total >> 29, bits_lo = s->total << 3;
	uint8_t pad = 0x80;

	sha_update(s, &pad, 1);
	pad = 0;
	while (s->n != 56)
		sha_update(s, &pad, 1);
	for (int i = 3; i >= 0; i--) {
		uint8_t b = (uint8_t)(bits_hi >> (8 * i));
		sha_update(s, &b, 1);
	}
	for (int i = 3; i >= 0; i--) {
		uint8_t b = (uint8_t)(bits_lo >> (8 * i));
		sha_update(s, &b, 1);
	}
	for (int i = 0; i < 8; i++) {
		out[4 * i] = (uint8_t)(s->h[i] >> 24);
		out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
		out[4 * i + 2] = (uint8_t)(s->h[i] >> 8);
		out[4 * i + 3] = (uint8_t)s->h[i];
	}
}

void SSP_Sha256(const uint8_t *msg, uint32_t len, uint8_t out[32])
{
	Sha_t s;

	sha_init(&s);
	sha_update(&s, msg, len);
	sha_final(&s, out);
}

void SSP_Hmac(const uint8_t *key, uint32_t klen, const uint8_t *msg, uint32_t len, uint8_t out[32])
{
	uint8_t k[64], pad[64], inner[32];
	Sha_t s;

	for (int i = 0; i < 64; i++)
		k[i] = 0;
	if (klen > 64) {
		SSP_Sha256(key, klen, k);
	} else {
		for (uint32_t i = 0; i < klen; i++)
			k[i] = key[i];
	}
	for (int i = 0; i < 64; i++)
		pad[i] = k[i] ^ 0x36;
	sha_init(&s);
	sha_update(&s, pad, 64);
	sha_update(&s, msg, len);
	sha_final(&s, inner);
	for (int i = 0; i < 64; i++)
		pad[i] = k[i] ^ 0x5c;
	sha_init(&s);
	sha_update(&s, pad, 64);
	sha_update(&s, inner, 32);
	sha_final(&s, out);
}

/* ---------------------------------------------------------------------------------------------- P-192 */
#define NL 12                            /* 16 bit limbs in a 192 bit number */
typedef uint16_t Num[NL];

static const Num P = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFE, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
static const Num B = { 0xB9B1, 0xC146, 0xDEEC, 0xFEB8, 0x3049, 0x7224, 0xE9AB, 0x0FA7, 0x80E7, 0xE59C, 0x0519, 0x6421 };
static const Num GX = { 0x1012, 0x82FF, 0x0AFD, 0xF4FF, 0x8800, 0x43A1, 0x20EB, 0x7CBF, 0x90F6, 0xB030, 0xA80E, 0x188D };
static const Num GY = { 0x4811, 0x1E79, 0x77A1, 0x73F9, 0xCDD5, 0x6B24, 0x11ED, 0x6310, 0xDA78, 0xFFC8, 0x2B95, 0x0719 };
static const Num ORDER = { 0x2831, 0xB4D2, 0xC9B1, 0x146B, 0xF836, 0x99DE, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };

static void n_set(Num r, const Num a) { for (int i = 0; i < NL; i++) r[i] = a[i]; }
static void n_zero(Num r) { for (int i = 0; i < NL; i++) r[i] = 0; }
static bool n_is_zero(const Num a) { uint16_t o = 0; for (int i = 0; i < NL; i++) o |= a[i]; return o == 0; }

static int n_cmp(const Num a, const Num b)
{
	for (int i = NL - 1; i >= 0; i--)
		if (a[i] != b[i])
			return a[i] > b[i] ? 1 : -1;
	return 0;
}

/* r = a + b, returns the carry */
static uint32_t n_add(Num r, const Num a, const Num b)
{
	uint32_t c = 0;

	for (int i = 0; i < NL; i++) {
		uint32_t t = (uint32_t)a[i] + b[i] + c;

		r[i] = (uint16_t)t;
		c = t >> 16;
	}
	return c;
}

/* r = a - b, returns the borrow */
static uint32_t n_sub(Num r, const Num a, const Num b)
{
	uint32_t br = 0;

	for (int i = 0; i < NL; i++) {
		uint32_t t = (uint32_t)a[i] - b[i] - br;

		r[i] = (uint16_t)t;
		br = (t >> 16) & 1u;
	}
	return br;
}

static void m_add(Num r, const Num a, const Num b)
{
	uint32_t c = n_add(r, a, b);

	if (c || n_cmp(r, P) >= 0)
		n_sub(r, r, P);
}

static void m_sub(Num r, const Num a, const Num b)
{
	if (n_sub(r, a, b))
		n_add(r, r, P);
}

/* r = a * b mod p. The product has 24 limbs; 2^192 = 2^64 + 1 (mod p) folds the upper half down. */
static void m_mul(Num r, const Num a, const Num b)
{
	uint32_t t[2 * NL + 8];
	uint16_t c[2 * NL + 8];

	for (int i = 0; i < 2 * NL + 8; i++)
		t[i] = 0;
	for (int i = 0; i < NL; i++) {
		uint32_t carry = 0;

		for (int j = 0; j < NL; j++) {
			uint32_t v = (uint32_t)a[i] * b[j] + t[i + j] + carry;

			t[i + j] = v & 0xFFFFu;
			carry = v >> 16;
		}
		t[i + NL] += carry;
	}
	for (int i = 0; i < 2 * NL + 8; i++)
		c[i] = (uint16_t)t[i];
	/* fold: value = lo + hi * 2^192, hi * 2^192 = hi * (2^64 + 1); a few rounds until hi is zero */
	for (int round = 0; round < 4; round++) {
		uint16_t hi[NL + 4];
		uint32_t carry = 0;
		bool any = false;

		for (int i = 0; i < NL + 4; i++) {
			hi[i] = c[NL + i];
			if (hi[i])
				any = true;
			c[NL + i] = 0;
		}
		if (!any)
			break;
		for (int i = 0; i < NL + 4; i++) {          /* + hi at limb 0 */
			uint32_t v = (uint32_t)c[i] + hi[i] + carry;

			c[i] = (uint16_t)v;
			carry = v >> 16;
		}
		for (int i = NL + 4; i < NL + 8 && carry; i++) {
			uint32_t v = (uint32_t)c[i] + carry;

			c[i] = (uint16_t)v;
			carry = v >> 16;
		}
		carry = 0;
		for (int i = 0; i < NL + 4; i++) {          /* + hi at limb 4 (2^64) */
			uint32_t v = (uint32_t)c[i + 4] + hi[i] + carry;

			c[i + 4] = (uint16_t)v;
			carry = v >> 16;
		}
		for (int i = NL + 8; i < 2 * NL + 8 && carry; i++) {
			uint32_t v = (uint32_t)c[i] + carry;

			c[i] = (uint16_t)v;
			carry = v >> 16;
		}
	}
	for (int i = 0; i < NL; i++)
		r[i] = c[i];
	while (n_cmp(r, P) >= 0)
		n_sub(r, r, P);
}

static void m_sqr(Num r, const Num a) { m_mul(r, a, a); }

/* r = a^-1 mod p (a^(p-2)) */
static void m_inv(Num r, const Num a)
{
	Num e, x, t;

	n_set(e, P);
	e[0] = (uint16_t)(e[0] - 2u);        /* p - 2: the lowest limb of p is FFFF */
	n_zero(x);
	x[0] = 1;
	n_set(t, a);
	for (int i = 0; i < 192; i++) {
		if (e[i / 16] >> (i % 16) & 1u)
			m_mul(x, x, t);
		m_sqr(t, t);
	}
	n_set(r, x);
}

/* Jacobian points (X, Y, Z); infinity is Z = 0 */
typedef struct { Num x, y, z; } Pt;

static void pt_double(Pt *r, const Pt *p)
{
	Num a, b, c, d, e, t;

	if (n_is_zero(p->z) || n_is_zero(p->y)) {
		n_zero(r->x); n_zero(r->y); n_zero(r->z);
		r->x[0] = 1; r->y[0] = 1;
		return;
	}
	/* a = -3: delta = Z^2, gamma = Y^2, beta = X*gamma, alpha = 3 (X - delta)(X + delta) */
	m_sqr(a, p->z);                      /* delta */
	m_sqr(b, p->y);                      /* gamma */
	m_sub(c, p->x, a);
	m_add(d, p->x, a);
	m_mul(c, c, d);
	m_add(d, c, c);
	m_add(c, d, c);                      /* alpha */
	m_mul(d, p->x, b);                   /* beta */
	m_sqr(e, c);                         /* alpha^2 */
	m_add(t, d, d);
	m_add(t, t, t);
	m_add(t, t, t);                      /* 8 beta */
	{
		Num x3, z3, y3;

		m_sub(x3, e, t);
		m_add(z3, p->y, p->z);
		m_sqr(z3, z3);
		m_sub(z3, z3, b);
		m_sub(z3, z3, a);
		m_add(t, d, d);
		m_add(t, t, t);                  /* 4 beta */
		m_sub(t, t, x3);
		m_mul(y3, c, t);
		m_sqr(t, b);                     /* gamma^2 */
		m_add(t, t, t);
		m_add(t, t, t);
		m_add(t, t, t);                  /* 8 gamma^2 */
		m_sub(y3, y3, t);
		n_set(r->x, x3); n_set(r->y, y3); n_set(r->z, z3);
	}
}

/* r = p + q where q is affine (Z = 1) */
static void pt_add_affine(Pt *r, const Pt *p, const Num qx, const Num qy)
{
	Num z1z1, u2, s2, h, hh, i, j, rr, v, t;
	Pt o;

	if (n_is_zero(p->z)) {
		n_set(r->x, qx); n_set(r->y, qy); n_zero(r->z); r->z[0] = 1;
		return;
	}
	m_sqr(z1z1, p->z);
	m_mul(u2, qx, z1z1);
	m_mul(s2, qy, p->z);
	m_mul(s2, s2, z1z1);
	m_sub(h, u2, p->x);
	m_sub(t, s2, p->y);
	if (n_is_zero(h)) {
		if (n_is_zero(t)) {              /* the same point */
			pt_double(r, p);
			return;
		}
		n_zero(r->x); n_zero(r->y); n_zero(r->z);
		r->x[0] = 1; r->y[0] = 1;
		return;
	}
	m_sqr(hh, h);
	m_add(i, hh, hh);
	m_add(i, i, i);                      /* 4 HH */
	m_mul(j, h, i);
	m_add(rr, t, t);                     /* 2 (S2 - Y1) */
	m_mul(v, p->x, i);
	m_sqr(o.x, rr);
	m_sub(o.x, o.x, j);
	m_sub(o.x, o.x, v);
	m_sub(o.x, o.x, v);
	m_sub(t, v, o.x);
	m_mul(o.y, rr, t);
	m_mul(t, p->y, j);
	m_add(t, t, t);
	m_sub(o.y, o.y, t);
	m_add(o.z, p->z, h);
	m_sqr(o.z, o.z);
	m_sub(o.z, o.z, z1z1);
	m_sub(o.z, o.z, hh);
	*r = o;
}

/* k * (x, y); false when the result is the point at infinity */
static bool scalar_mul(Num rx, Num ry, const Num k, const Num x, const Num y)
{
	Pt r;
	Num zi, z2;

	n_zero(r.x); n_zero(r.y); n_zero(r.z);
	r.x[0] = 1; r.y[0] = 1;
	for (int i = 191; i >= 0; i--) {
		pt_double(&r, &r);
		if (k[i / 16] >> (i % 16) & 1u)
			pt_add_affine(&r, &r, x, y);
	}
	if (n_is_zero(r.z))
		return false;
	m_inv(zi, r.z);
	m_sqr(z2, zi);
	m_mul(rx, r.x, z2);
	m_mul(z2, z2, zi);
	m_mul(ry, r.y, z2);
	return true;
}

static void from_bytes(Num r, const uint8_t *b)       /* 24 bytes, least significant first */
{
	for (int i = 0; i < NL; i++)
		r[i] = (uint16_t)(b[2 * i] | b[2 * i + 1] << 8);
}

static void to_bytes(uint8_t *b, const Num a)
{
	for (int i = 0; i < NL; i++) {
		b[2 * i] = (uint8_t)a[i];
		b[2 * i + 1] = (uint8_t)(a[i] >> 8);
	}
}

bool SSP_PublicKey(const uint8_t priv[24], uint8_t pub[48])
{
	Num k, x, y;

	from_bytes(k, priv);
	if (n_is_zero(k) || n_cmp(k, ORDER) >= 0)
		return false;
	if (!scalar_mul(x, y, k, GX, GY))
		return false;
	to_bytes(pub, x);
	to_bytes(pub + 24, y);
	return true;
}

bool SSP_PublicKeyValid(const uint8_t pub[48])
{
	Num x, y, l, r, t;

	from_bytes(x, pub);
	from_bytes(y, pub + 24);
	if (n_cmp(x, P) >= 0 || n_cmp(y, P) >= 0)
		return false;
	m_sqr(l, y);
	m_sqr(r, x);
	m_mul(r, r, x);
	m_add(t, x, x);
	m_add(t, t, x);
	m_sub(r, r, t);
	m_add(r, r, B);
	return n_cmp(l, r) == 0;
}

bool SSP_DhKey(const uint8_t priv[24], const uint8_t peer_pub[48], uint8_t dhkey[24])
{
	Num k, px, py, x, y;

	if (!SSP_PublicKeyValid(peer_pub))
		return false;
	from_bytes(k, priv);
	from_bytes(px, peer_pub);
	from_bytes(py, peer_pub + 24);
	if (!scalar_mul(x, y, k, px, py))
		return false;
	to_bytes(dhkey, x);
	return true;
}

/* ---------------------------------------------------------------------------------------------- f1, f2, f3, g */
/* The specification writes the values most significant byte first; the air has them least significant first: each value is reversed. */
/* the values go over the air least significant byte first; the formulas take them most significant byte first */
static void rev(uint8_t *d, const uint8_t *s, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		d[i] = s[n - 1 - i];
}
#define REVN(d, s, n) rev(d, s, n)
#define REVK(d, s, n) rev(d, s, n)
#define REVR(d, s, n) rev(d, s, n)
#define REVO(d, s, n) rev(d, s, n)

void SSP_F1(const uint8_t u[24], const uint8_t v[24], const uint8_t x[16], uint8_t z, uint8_t out[16])
{
	uint8_t m[24 + 24 + 1], k[16], h[32];

	REVK(m, u, 24);
	REVK(m + 24, v, 24);
	m[48] = z;
	REVN(k, x, 16);
	SSP_Hmac(k, 16, m, sizeof m, h);
	REVO(out, h, 16);                    /* the first (most significant) 128 bits of the digest; seen working with Windows and a phone */
}

void SSP_F2(const uint8_t w[24], const uint8_t n1[16], const uint8_t n2[16], const uint8_t a1[6], const uint8_t a2[6], uint8_t out[16])
{
	uint8_t m[16 + 16 + 4 + 6 + 6], k[24], h[32];

	REVN(m, n1, 16);
	REVN(m + 16, n2, 16);
	m[32] = 'b'; m[33] = 't'; m[34] = 'l'; m[35] = 'k';
	REVR(m + 36, a1, 6);
	REVR(m + 42, a2, 6);
	REVK(k, w, 24);
	SSP_Hmac(k, 24, m, sizeof m, h);
	REVO(out, h, 16);
}

void SSP_F3(const uint8_t w[24], const uint8_t n1[16], const uint8_t n2[16], const uint8_t r[16], const uint8_t io[3],
            const uint8_t a1[6], const uint8_t a2[6], uint8_t out[16])
{
	uint8_t m[16 + 16 + 16 + 3 + 6 + 6], k[24], h[32];

	REVN(m, n1, 16);
	REVN(m + 16, n2, 16);
	REVN(m + 32, r, 16);
	REVR(m + 48, io, 3);
	REVR(m + 51, a1, 6);
	REVR(m + 57, a2, 6);
	REVK(k, w, 24);
	SSP_Hmac(k, 24, m, sizeof m, h);
	REVO(out, h, 16);
}

uint32_t SSP_G(const uint8_t u[24], const uint8_t v[24], const uint8_t x[16], const uint8_t y[16])
{
	uint8_t m[24 + 24 + 16 + 16], h[32];

	REVK(m, u, 24);
	REVK(m + 24, v, 24);
	REVN(m + 48, x, 16);
	REVN(m + 64, y, 16);
	SSP_Sha256(m, sizeof m, h);
	return (uint32_t)h[28] << 24 | (uint32_t)h[29] << 16 | (uint32_t)h[30] << 8 | h[31];
}
