/* Open-UV5R-Mini: the cryptography of Bluetooth secure simple pairing (Core Specification Vol 2 Part H): P-192 ECDH, SHA-256, HMAC, and the
 * functions f1, f2, f3, g. Written from the specification; checked against Python's hashlib and big integers (tests/ssp_host.py).
 * Byte order: all arguments here are the way they go over the air, least significant byte first, except where a name says "be". */
#ifndef BT_SSP_H
#define BT_SSP_H

#include <stdint.h>
#include <stdbool.h>

void SSP_Sha256(const uint8_t *msg, uint32_t len, uint8_t out[32]);
void SSP_Hmac(const uint8_t *key, uint32_t klen, const uint8_t *msg, uint32_t len, uint8_t out[32]);

/* P-192: private key 24 bytes (less than the curve order), public key x then y, 24 bytes each */
bool SSP_PublicKey(const uint8_t priv[24], uint8_t pub[48]);
bool SSP_PublicKeyValid(const uint8_t pub[48]);
bool SSP_DhKey(const uint8_t priv[24], const uint8_t peer_pub[48], uint8_t dhkey[24]);

/* u, v: public key x coordinates (24 bytes); x, n1, n2, r: 16 byte values; z: one byte; a1, a2: 6 byte addresses; io: 3 byte IO capability (cap, oob, auth) */
void SSP_F1(const uint8_t u[24], const uint8_t v[24], const uint8_t x[16], uint8_t z, uint8_t out[16]);
void SSP_F2(const uint8_t w[24], const uint8_t n1[16], const uint8_t n2[16], const uint8_t a1[6], const uint8_t a2[6], uint8_t out[16]);
void SSP_F3(const uint8_t w[24], const uint8_t n1[16], const uint8_t n2[16], const uint8_t r[16], const uint8_t io[3],
            const uint8_t a1[6], const uint8_t a2[6], uint8_t out[16]);
uint32_t SSP_G(const uint8_t u[24], const uint8_t v[24], const uint8_t x[16], const uint8_t y[16]);

#endif
