/* Open-UV5R-Mini: a very small classic Bluetooth serial port (SPP), the host side only.
 *
 * What this is: L2CAP (the signalling channel and two dynamic channels), SDP (one canned record, the serial port) and RFCOMM
 * (one serial channel, with or without credit flow control), written for this firmware. It does not talk to a controller.
 * It takes complete L2CAP frames (SPP_Acl joins the controller's ACL fragments into them) and gives complete L2CAP frames
 * back through SppHost_t.send. Whoever links it does the HCI part: accept the phone's connection, pair, and move ACL packets
 * (docs/BLUETOOTH-CLASSIC.md says what is missing). Nothing here allocates memory; the whole state is s_* in spp.c.
 *
 * The radio is always the responder: the phone opens the SDP channel (PSM 1), looks up the serial port, opens the RFCOMM
 * channel (PSM 3), then the serial channel's DLC. Only one phone at a time.
 *
 * Tested on the PC only (tests/spp_host.py). Not tried against a controller, a radio or a phone. */
#ifndef BT_SPP_H
#define BT_SPP_H

#include <stdint.h>
#include <stdbool.h>

#define SPP_CHANNEL   2u                 /* the RFCOMM server channel in the SDP record (stock's JL_SPP uses 2 too) */
#define SPP_L2CAP_MTU 256u               /* what we accept in one L2CAP frame */
#define SPP_FRAME_MAX 127u               /* the RFCOMM frame payload we offer (PN's N1) */
#define SPP_CREDITS   7u                 /* RFCOMM credits we give the phone at the start */

typedef struct {
	/* One whole L2CAP frame (its 4 byte header and the payload) for the link `handle`. The caller splits it into ACL packets.
	 * 0 on success, anything else: not sent (the frame is dropped; the phone repeats what matters). */
	int  (*send)(uint16_t handle, const uint8_t *frame, uint16_t len);
	/* Bytes the phone sent on the serial channel. Called from SPP_Acl. */
	void (*rx)(const uint8_t *data, uint16_t len);
	/* The phone asks for the serial channel and the link is not authenticated and encrypted yet (SPP_Secure(false)): start that.
	 * The channel is answered "pending" until SPP_Secure(true). May be 0 if the link is always secure. */
	void (*auth)(uint16_t handle);
} SppHost_t;

void SPP_Init(const SppHost_t *host);    /* once */
void SPP_LinkUp(uint16_t handle);        /* a phone connected (ACL link `handle`): forget the last one's state */
void SPP_LinkDown(void);                 /* the phone is gone */
/* One ACL packet from the controller: `flags` the packet boundary bits (HCI: 0x2 first, 0x1 continuing; bits 12-13 of the
 * handle field), data its payload. */
void SPP_Acl(uint16_t handle, uint8_t flags, const uint8_t *data, uint16_t len);

void SPP_Secure(bool on);                /* the link is authenticated and encrypted: the serial channel may open. Before it, a request
                                          * for the channel waits (an L2CAP "pending" answer) and SppHost_t.auth is called once */
bool SPP_Open(void);                     /* the serial channel is open: bytes can go */
int  SPP_Write(const uint8_t *data, uint16_t len);   /* bytes taken, up to len; 0: no room now (no credit, or flow control) */

/* for the tests */
uint8_t SPP_Fcs(const uint8_t *data, uint8_t len);

#endif
