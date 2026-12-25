/* Open-UV5R-Mini: our own small classic Bluetooth controller (bt_ctl.c, docs/BT-BASEBAND.md) */
#ifndef BT_CTL_H
#define BT_CTL_H
#include <stdint.h>
#include <stdbool.h>

void     BTCTL_Init(const uint8_t addr[6], uint32_t cod);
void     BTCTL_SetName(const char *name);
void     BTCTL_InquiryWindow(bool open);
uint32_t BTCTL_Clock(void);
void     BTCTL_Start(const uint8_t addr[6], uint32_t cod);
void     BTCTL_ScanEnable(uint8_t bits);
void     BTCTL_Tick(uint32_t now);
void     BTCTL_SetEir(const char *name);
void     BTCTL_Accept(void);
void     BTCTL_Reject(uint8_t reason);
void     BTCTL_Disconnect(uint8_t reason);
int      BTCTL_AclOut(const uint8_t *pk, uint16_t len);
void     BTCTL_PinReply(uint8_t len, const uint8_t *pin);
void     BTCTL_PinNeg(void);
void     BTCTL_SspMode(uint8_t on);
void     BTCTL_IoCapReply(uint8_t io, uint8_t oob, uint8_t auth);
void     BTCTL_IoCapNeg(uint8_t reason);
void     BTCTL_Confirm(bool yes);
int  BTCTL_Inquiry(uint8_t len, uint8_t num);                 /* HCI Inquiry: len x 1.28 s; 0: started */
void BTCTL_InquiryCancel(void);
void BTCTL_Stop(void);                                       /* the host is gone: end the search, the call and the link */
int      BTCTL_Page(const uint8_t addr[6], int32_t clk_offset);   /* HCI Create Connection: we are the master */
void     BTCTL_Reset(void);
void     BTCTL_CmdTrace(uint16_t op);
void     BTCTL_KeyReply(const uint8_t *key);
void     BTCTL_KeyNeg(void);
void     BTCTL_AuthRequested(void);
void     BTCTL_SetEncryption(uint8_t on);

#endif
