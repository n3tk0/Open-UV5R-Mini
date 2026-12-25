/* Open-UV5R-Mini: classic Bluetooth session over standard HCI, for the serial port in spp.h. Host side only, like spp.c: it
 * takes HCI events and ACL packets from a controller and gives HCI commands and ACL packets back, through BtcHost_t.
 *
 * What it does: sets the controller up (reset, buffer sizes, event mask, simple pairing, name, class of device), makes the
 * radio connectable and discoverable while pairing is allowed, accepts one phone's connection, pairs by numeric comparison
 * (the radio shows six digits and the person presses a key: BTC_Number, BTC_Confirm), and lets the serial channel open only on
 * a link that is authenticated and encrypted (spp.h, SPP_Secure). It keeps no link key: a phone that comes back pairs again.
 *
 * Opcodes and event layouts are the Bluetooth Core Specification's, checked against the Linux kernel's net/bluetooth/hci.h.
 * Tested on the PC with a scripted controller (tests/btc_host.py). Not tried on a real controller: whether JieLi's controller
 * library answers these in this setup is not known (docs/BLUETOOTH-CLASSIC.md). */
#ifndef BT_BTC_H
#define BT_BTC_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
	/* A whole HCI command packet: opcode (2, little endian), parameter length (1), parameters. 0: taken */
	int  (*cmd)(const uint8_t *pkt, uint16_t len);
	/* A whole HCI ACL packet without the H4 type byte: handle and flags (2), data length (2), data. 0: taken */
	int  (*acl)(const uint8_t *pkt, uint16_t len);
	/* Bytes the phone sent on the serial channel */
	void (*rx)(const uint8_t *data, uint16_t len);
} BtcHost_t;

void BTC_Init(const BtcHost_t *host, const char *name, uint32_t class_of_device);
void BTC_Start(void);                    /* run the controller's set-up (the commands go out one at a time, as each is answered) */
void BTC_Event(const uint8_t *pkt, uint16_t len);   /* an HCI event packet: code, parameter length, parameters */
void BTC_Acl(const uint8_t *pkt, uint16_t len);     /* an HCI ACL packet from the controller: handle and flags, length, data */

void    BTC_Pairable(bool on);           /* a new phone may connect and pair (the radio is discoverable); off: nothing connects */
bool    BTC_Pairable_State(void);
int32_t BTC_Number(void);                /* the six digits to show while a phone pairs, or -1 */
void    BTC_Confirm(bool yes);           /* the person's answer to the number */
bool    BTC_Linked(void);                /* a phone is connected (not yet necessarily paired) */
bool    BTC_Ready(void);                 /* the controller's set-up is done */

bool BTC_Reconnect(void);                /* page the device whose link key we hold */
bool BTC_Call(const uint8_t addr[6]);    /* page a device and pair with it when it has no key */
bool BTC_Open(void);                     /* the serial channel is open */
int  BTC_Write(const uint8_t *data, uint16_t len);   /* bytes taken (spp.h SPP_Write) */

/* HCI opcodes and event codes used (for the tests) */
/* Secure Simple Pairing (our own controller does the math, bt/ssp.c). 0: legacy PIN pairing (PIN 0000). */
#ifndef BTC_SSP
#define BTC_SSP 1
#endif
#ifndef BTC_JUSTWORKS
#define BTC_JUSTWORKS 1                  /* no input and no output: pairing without a number to compare (headphones, a phone's quick pair) */
#endif
#define BTC_OP_RESET         0x0C03u
#define BTC_OP_SET_EVMASK    0x0C01u
#define BTC_OP_WRITE_NAME    0x0C13u
#define BTC_OP_WRITE_SCAN    0x0C1Au
#define BTC_OP_WRITE_COD     0x0C24u
#define BTC_OP_WRITE_SSP     0x0C56u
#define BTC_OP_READ_BUFSIZE  0x1005u
#define BTC_OP_ACCEPT        0x0409u
#define BTC_OP_REJECT        0x040Au
#define BTC_OP_LINKKEY_REPLY 0x040Bu
#define BTC_OP_LINKKEY_NEG   0x040Cu
#define BTC_OP_PIN_NEG       0x040Eu
#define BTC_OP_PIN_REPLY     0x040Du
#define BTC_OP_IOCAP_REPLY   0x042Bu
#define BTC_OP_CONFIRM_REPLY 0x042Cu
#define BTC_OP_CONFIRM_NEG   0x042Du
#define BTC_OP_IOCAP_NEG     0x0434u
#define BTC_OP_AUTH_REQ      0x0411u
#define BTC_OP_SET_ENCRYPT   0x0413u
#define BTC_OP_DISCONNECT    0x0406u

#endif
