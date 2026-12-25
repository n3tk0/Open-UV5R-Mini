/* PC test of entry_tick, key_do and channel_keep_as (src/app/app.c, cut out by tests/app_keys_host.py). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "store/channels.h"

typedef enum { KEY_INVALID, KEY_UP } KEY_Code_t;
enum { KA_NONE, KA_LAMP, KA_SQL_UP, KA_APP0 };
typedef struct { uint8_t x; } AppDef_t;
static struct { uint16_t rx_only; uint32_t freq, tx_freq; uint8_t mod, step, squelch, power; } gVfo;
#define POWER_LOW 1

static uint32_t gAppsUptimeMs;
static uint32_t s_entry_t;
static uint8_t  s_entry_len, s_entry_dot;
static bool     s_mr;
static int      s_ch;
static unsigned s_active;
static uint16_t s_mode[2];
static KEY_Code_t s_key_held;
static uint8_t  s_key_act[4], s_key_sub[4];
static unsigned finished, redrawn, peeks_ended, saves;
static bool     peek, acted_on_peek;
static Channel_t flash[8];

static void entry_finish(void) { finished++; s_entry_len = 0; }
static void changed(void) { redrawn++; }
static void dw_end(void) { peeks_ended += peek; peek = false; }
static void key_action(uint8_t a) { (void)a; acted_on_peek = peek; }
static const AppDef_t *MODULES_Find(uint8_t id) { (void)id; return 0; }
static void LAUNCH_Shortcut(uint8_t id, uint8_t sub) { (void)id; (void)sub; }
bool CHANNEL_Load(uint16_t n, Channel_t *c) { *c = flash[n]; return true; }
int CHANNEL_Save(uint16_t n, const Channel_t *c) { saves++; flash[n] = *c; return 0; }

static void channel_keep(void);
#include "app_keys.h"

static int fails;
static void ok(bool c, const char *what) { fails += !c; printf("%s %s\n", c ? "ok  " : "FAIL", what); }

static void type(unsigned n, bool mr) { s_entry_len = (uint8_t)n; s_mr = mr; s_entry_t = gAppsUptimeMs; finished = redrawn = 0; }
static void wait(uint32_t ms) { while (ms) { ms -= 10; gAppsUptimeMs += 10; entry_tick(); } }

int main(void)
{
	type(1, true);
	wait(4990);
	ok(s_entry_len == 1, "one digit of a channel: still there before 5 s");
	wait(10);
	ok(!s_entry_len && !finished && redrawn == 1, "then dropped");
	type(5, false);
	wait(5000);
	ok(!s_entry_len && !finished, "five digits of a frequency: dropped");
	type(6, false);
	wait(1500);
	ok(finished == 1, "three decimals and a pause: taken, as before");

	s_key_act[0] = KA_SQL_UP;
	peek = true;
	key_do(0);
	ok(!acted_on_peek && peeks_ended == 1, "a BUTTON MAP action during a peek: the active side first");

	s_mr = true;
	s_ch = 2;
	strcpy(flash[2].name, "CALLING");
	s_key_held = KEY_UP;
	for (unsigned i = 1; i <= 5; i++) {
		gVfo.squelch = (uint8_t)i;
		channel_keep();
	}
	ok(!saves, "a held key: nothing written yet");
	s_key_held = KEY_INVALID;
	channel_flush();
	channel_flush();
	ok(saves == 1 && flash[2].squelch == 5, "let go: written once, with the last value");
	ok(!strcmp(flash[2].name, "CALLING"), "and the name it had");
	gVfo.squelch = 7;
	channel_keep();
	ok(saves == 2 && flash[2].squelch == 7, "no key held: written at once");
	s_key_held = KEY_UP;
	gVfo.squelch = 1;
	channel_keep();
	s_ch = 3;
	gVfo.squelch = 2;
	channel_keep();
	ok(saves == 3 && flash[2].squelch == 1, "another channel: the waiting one is written first");
	channel_flush();
	ok(flash[3].squelch == 2, "then the second");

	printf(fails ? "app_keys_host: %d FAILED\n" : "app_keys_host: all passed\n", fails);
	return fails != 0;
}
