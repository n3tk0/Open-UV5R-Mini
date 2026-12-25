/* Open-UV5R-Mini: Bluetooth interface, the one header apps and the radio code use.
 *
 * Which backend is linked decides what works; BT_Caps() says which parts are there, so an app can show what it
 * can't do instead of failing:
 *
 *   bt/bt_none.c               the fully open build: no Bluetooth at all (BT_Caps() == 0)
 *   platform/jl_sdk/bt_spp.c   the Bluetooth edition (JieLi's SDK and its closed btstack/btctrler libraries, from
 *                              the user's own SDK copy): SPP serial only so far
 *
 * A bare-metal BLE backend on JieLi's controller library (btctrler.a speaks standard HCI) is the planned next step;
 * docs/BLUETOOTH.md "Bluetooth API and Flipper-style apps" has what it needs. Nothing else in the firmware depends
 * on which backend is linked.
 *
 * All calls are from the main loop (the apps' key and tick), never from an interrupt. Received data and scan reports
 * are polled, so an app never runs inside the Bluetooth code. */
#ifndef BT_BT_H
#define BT_BT_H

#include <stdint.h>
/* Inside the JieLi SDK, typedef.h already defines bool (as u8), true and false. */
#ifndef OPEN_UV5R_SDK_TYPES
#include <stdbool.h>
#endif

/* ------------------------------------------------------------------ what the linked backend can do */
#define BT_CAP_SPP      0x01u            /* classic serial port (a PC or phone sees a COM port) */
#define BT_CAP_LE_SCAN  0x02u            /* BLE scanning: advertising reports from devices nearby */
#define BT_CAP_LE_ADV   0x04u            /* BLE advertising: the radio's own beacon */
#define BT_CAP_LE_DATA  0x08u            /* BLE data link to a phone (one serial-like service) */
#define BT_CAP_HID      0x10u            /* the radio as a BLE keyboard / remote */
#define BT_CAP_CLASSIC  0x20u            /* classic (BR/EDR) Bluetooth in the controller: BT_HciSend takes standard HCI for it */

uint8_t     BT_Caps(void);
const char *BT_Backend(void);            /* "NONE", "JL SDK", ...: up to 12 characters */
bool        BT_GetAddress(uint8_t addr[6]); /* the radio's own address, most significant byte first; false: unknown */

/* ------------------------------------------------------------------ serial link (SPP or the BLE data service) */
typedef void (*BT_ReceiveHandler_t)(const uint8_t *data, uint16_t len);

bool BT_IsAvailable(void);               /* a serial link exists in this build (BT_CAP_SPP or BT_CAP_LE_DATA) */
void BT_Init(BT_ReceiveHandler_t on_receive);
bool BT_IsConnected(void);
int  BT_Send(const uint8_t *data, uint16_t len); /* 0 on success */
int  BT_SendStart(const uint8_t *data, uint16_t len); /* without waiting: the count taken, 0 = no room now, -1 = no link */
void BT_WaitMs(uint32_t ms); /* wait while the Bluetooth stack runs (the SDK's OS delay; a plain delay without it) */

/* Pairing (BLE: bt/smp.h). Pairing mode accepts a new phone or PC; a paired one reconnects encrypted any time. */
typedef enum { BT_PAIR_NONE, BT_PAIR_PAIRING, BT_PAIR_PAIRED, BT_PAIR_FAILED } BT_PairState_t;
void           BT_SetPairable(bool on);  /* pairing mode on or off */
bool           BT_Pairable(void);
void           BT_Quiet(bool on);        /* while transmitting: no advertising from the radio, whose bursts are heard in the audio; a link in use is left alone */
BT_PairState_t BT_PairState(void);       /* of the link now: PAIRED = encrypted with a paired phone's key */
int32_t        BT_Passkey(void);         /* the six digits to show while a phone pairs by passkey, or -1 */

/* An app's own GATT server in place of the serial service (web/extra/bitchat.c). Set before BT_Init, cleared after BT_Init(0). */
typedef struct {
	bool         (*acl)(const uint8_t *pkt, uint16_t size); /* each ACL packet from the phone, with its 4 byte header, inside the
	                                      * controller's call: only keep it. true: taken */
	const uint8_t *adv;                  /* connectable advertising data instead of ours, up to 31 bytes */
	uint8_t        adv_len;
	uint8_t        addr;                 /* advertising address: 0 non-resolvable private, changing (default); 1 static random,
	                                      * this radio's own but not the serial link's; 2 the controller's, as public.
	                                      * 1 and 2 are found by centrals that drop private addresses (Garmin watches) */
	uint8_t        links;                /* how many it has: the top bar's sign */
	uint8_t        ver;                  /* 1: BT_Raw is used, not BT_Init, and the serial link goes on beside it; 2: also classic Bluetooth (BT_HciSend), whose
	                                      * ACL packets are freed on the classic side */
	uint8_t        spare[4];             /* [0]: what the app's links are, for the top bar's sign (BT_KIND_) */
#define BT_KIND_PHONES 1              /* headphones */
	bool         (*evt)(const uint8_t *packet, uint16_t size);   /* an HCI event; true: taken. Set before BT_Init: the links are the app's own (it
	                                       * sends with le_hci_send_acl_packet, connects with ll_hci_create_conn), and BT_Init again advertises again */
	void          *own;                  /* the app's, for the two above */
} BtRaw_t;
extern BtRaw_t gBtRaw;
/* Its links. on: others find it (gBtRaw.adv) until one connects, then on again for another. Off, after gBtRaw.evt = 0: done. */
bool BT_Raw(bool on);
void BT_Private(bool on);                /* the serial link for paired phones only, the radio not to be told by others */
/* one ACL packet of up to 27 bytes (first: it starts an L2CAP frame). 1: on its way, 0: no room now, -1: no link.
 * Nothing to send (len 0): only whether there is one */
int  BT_AclSend(const uint8_t *data, uint16_t len, bool first);

/* Classic Bluetooth for apps (BT_CAP_CLASSIC): the controller takes standard HCI. An app that has called BT_Raw(true) gets the events and
 * the ACL packets in gBtRaw.evt and gBtRaw.acl, and sends with this: type 1 a command (opcode, length, parameters), 2 ACL data (handle and
 * flags, length, data). 0: taken, -1: not on, not there in this build, or a command this controller has no call for. The host side (L2CAP, SDP, RFCOMM, pairing) is the app's. */
int  BT_HciSend(uint8_t type, const uint8_t *packet, uint16_t len);
/* An app that carries the serial link over classic Bluetooth lends it to the system: send takes bytes for the PC (0 on success), as BT_Send does;
 * tick runs from the controller's loop, so the app can move events to its host stack while a blocking session (CHIRP programming,
 * PROGRAM_PollBt) waits. Both 0 again when the app leaves. BT_Send then uses send. */
void BTLE_Reserve(void);                  /* leave the top of the Bluetooth RAM to a resident app */
void BT_ClassicLink(int (*send)(const uint8_t *data, uint16_t len), void (*tick)(void));

/* the controller's calls for that. conn: interval (1.25 ms), latency, timeout (10 ms), 2 bytes each; addr: its type and 6 bytes, least
 * significant first. malloc, while Bluetooth is on, is from its heap: free it again (it is gone when Bluetooth goes off) */
int   ll_hci_create_conn(const uint8_t *conn, const uint8_t *addr);
int   ll_hci_create_conn_cancel(void);
int   ll_hci_disconnect(uint16_t handle, uint8_t reason);
int   le_hci_send_acl_packet(const uint8_t *packet, uint16_t size);
void *malloc(__SIZE_TYPE__ n);
void  free(void *p);

/* ------------------------------------------------------------------ BLE scanning (BT_CAP_LE_SCAN) */
#define BT_ADV_MAX 31                    /* legacy advertising: up to 31 bytes of AD structures */

typedef enum {                           /* the HCI LE Advertising Report's event types */
	BT_ADV_IND = 0,                      /* connectable, scannable */
	BT_ADV_DIRECT_IND = 1,
	BT_ADV_SCAN_IND = 2,                 /* scannable, not connectable */
	BT_ADV_NONCONN_IND = 3,              /* a beacon */
	BT_ADV_SCAN_RSP = 4,                 /* the answer to our scan request (active scanning) */
} BT_AdvType_t;

typedef struct {
	uint8_t addr[6];                     /* most significant byte first, as printed: AA:BB:CC:DD:EE:FF */
	uint8_t addr_type;                   /* 0 public, 1 random */
	uint8_t type;                        /* BT_AdvType_t */
	int8_t  rssi;                        /* dBm */
	uint8_t len;                         /* bytes in data */
	uint8_t data[BT_ADV_MAX];            /* AD structures (bt/le_adv.h parses them) */
} BT_LeReport_t;

bool BT_LeScanStart(bool active);        /* active: also ask for scan responses (more names); false: can't */
void BT_LeScanStop(void);
bool BT_LePoll(BT_LeReport_t *out);      /* the next report heard, if any */

/* ------------------------------------------------------------------ BLE advertising (BT_CAP_LE_ADV) */
/* The radio's own advertising: data is AD structures (up to 31 bytes), interval 20..10240 ms, non-connectable. */
bool BT_LeAdvStart(const uint8_t *data, uint8_t len, uint16_t interval_ms);
void BT_LeAdvStop(void);

#endif
