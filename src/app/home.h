/* Open-UV5R-Mini: the home app, an app that takes the main screen's place (docs/HOME-APPS.md). */
#ifndef APP_HOME_H
#define APP_HOME_H

#include <stdbool.h>
#include <stdint.h>

void        HOME_Load(void);              /* at power-on, once the external flash answered */
uint8_t     HOME_Get(void);               /* the app's id, 0: the normal main screen */
uint8_t     HOME_Boot(void);              /* the app started in the background at power-on (APP_AtBoot), 0: none */
void        HOME_SetBoot(uint8_t id);
void        HOME_Set(uint8_t id);         /* 0 or the id of an app that can be one */
bool        HOME_Asked(uint8_t id);       /* "SET AS HOME?" was answered for it */
void        HOME_MarkAsked(uint8_t id);
void        HOME_Forget(void);            /* the home app is gone: the normal screen, and ask again if it comes back */

/* the installed apps that can be a home app, as the HOME APP setting lists them: 0 is NORMAL */
int         HOME_Choices(void);           /* NORMAL and each of them */
int         HOME_Index(void);             /* of the one set */
uint8_t     HOME_IdAt(int k);             /* 0 for NORMAL */
const char *HOME_NameAt(int k);

#endif
