/* Open-UV5R-Mini: updates while the radio runs. See app/updater.h. */
#include "app/updater.h"
#include "app/app.h"
#include "app/battery.h"
#include "app/keys.h"
#include "app/monitor.h"
#include "app/scratch.h"
#include "app/version.h"
#include "bsp/ac695n.h"
#include "driver/crash.h"
#include "driver/extflash.h"
#include "driver/flash.h"
#include "driver/irq.h"
#include "driver/st7735s.h"
#include "driver/system.h"
#include "module/loader.h"
#include "module/shelf.h"
#include "patch/patch.h"
#include "ui/helper.h"
#include "ui/status.h"
#include "ui/theme.h"

#define CONSENT_MS 600000u               /* MENU on the radio counts this long */
#define SILENT_MS  20000u                /* nothing for this long: the transfer is over */

enum { IDLE, ASK, GO, NO };
enum { T_NONE, T_SYS, T_MOD, T_SHELF, T_XBIG };   /* T_XBIG: for the shelf, bigger than gScratch (SHELF_Begin) */

static uint8_t  s_state, s_kind;         /* the question; what is coming in */
static bool     s_open, s_changed, s_patch;   /* the screen is up; something to restart for; a patch is ready */
static bool     s_show;
static bool     s_auto;                  /* yes by PC INSTALL, not by a key: over the cable only, for what auto_ok lets in */
uint8_t         gUpdAuto;
static uint32_t s_go_ms, s_last_ms, s_restart_ms;
static char     s_label[22];
#define NOTE_ROWS 18u
static char     s_note[NOTE_ROWS][22];   /* what is new, as lines of the screen */
static uint8_t  s_notes, s_note_top;
static uint8_t  s_want_sys, s_want_mods;
static uint32_t s_at, s_len, s_crc, s_off;
static PatchHead_t s_head;
static uint8_t  s_page[256] __attribute__((aligned(4)));
static const char *s_msg, *s_reason;

bool UPD_Busy(void) { return s_kind != T_NONE || s_restart_ms; }
/* until 2 minutes after the last word from the PC, so a question nobody answers doesn't stay lit for ever */
bool UPD_KeepsLight(void) { return s_open && (UPD_Busy() || gAppsUptimeMs - s_last_ms < 120000u); }
bool UPD_WantsScreen(void) { return s_show && !s_open; }

#if defined SPLIT_IMAGE && MON_ENABLE
static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }

static char *phex(char *o, uint32_t v, unsigned d)
{
	while (d--) {
		unsigned x = v >> (4u * d) & 15u;
		*o++ = (char)(x < 10u ? '0' + x : 'A' + x - 10u);
	}
	*o = 0;
	return o;
}

static const char *skip(const char *s) { while (*s == ' ') s++; return s; }

static bool hex(const char **s, uint32_t *v)
{
	const char *p = skip(*s);
	uint32_t x = 0;
	unsigned n = 0;

	for (;; p++, n++) {
		char c = *p;
		if (c >= '0' && c <= '9') x = x << 4 | (uint32_t)(c - '0');
		else if (c >= 'a' && c <= 'f') x = x << 4 | (uint32_t)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') x = x << 4 | (uint32_t)(c - 'A' + 10);
		else break;
	}
	*s = p;
	*v = x;
	return n > 0 && n <= 8u;
}

static bool is(const char *s, const char *word)
{
	while (*word)
		if (*s++ != *word++)
			return false;
	return *s == 0 || *s == ' ';
}

static bool fail(const char *why)
{
	char b[48];

	put(put(b, "@up "), why);
	MON_Line(b);
	return false;
}

static char s_fl[24] = "flash";          /* "flash erase 4 00": what the flash refused, its error (driver/flash.h), its status */

static bool flash_no(const char *what, uint32_t err)
{
	char *o = phex(put(put(s_fl, "flash "), what), err >> 24 & 15u, 1);

	*o++ = ' ';
	phex(o, FLASH_ReadStatus() & 0xFFu, 2);
	return false;
}

static void drop(void)
{
	s_kind = T_NONE;
	s_msg = 0;
}

/* ------------------------------------------------------------------ the patch engine's way to the flash */
static int fl_read(uint32_t a, uint8_t *b, uint32_t n) { return FLASH_Read(a, b, n) != FLASH_OK; }
static int fl_erase(uint32_t a) { (void)a; return 1; }       /* checking a patch writes nothing */
static int fl_program(uint32_t a, const uint8_t *b, uint32_t n) { (void)a; (void)b; (void)n; return 1; }
static void progress(uint32_t d, uint32_t of) { (void)d; (void)of; SYSTEM_WatchdogClear(); }
static int fl_stage(uint32_t off, uint8_t *b, uint32_t n)
{
	if (off > MAP_STAGE_LEN || n > MAP_STAGE_LEN - off)
		return 1;
	EXTFLASH_Read(MAP_XSTAGE + off, b, n);
	return 0;
}

static const PATCH_Port PORT = { fl_read, fl_erase, fl_program, progress, fl_stage };

/* Erased, and seen to be. A sector that stays as it was may be protected: that is taken off for the next try. */
static bool erase(uint32_t fl, uint32_t len)
{
	uint8_t back[256] __attribute__((aligned(4)));

	if (PATCH_MapWrong(&PORT))           /* every write starts with an erase */
		return flash_no("map ", 0);
	for (uint32_t o = 0; o < len; o += MAP_SECTOR) {
		for (unsigned t = 0; ; t++) {
			uint32_t e, k = 0;
			SYSTEM_WatchdogClear();
			e = FLASH_Erase4K(fl + o);
			for (; e == FLASH_OK && k < MAP_SECTOR; k += 256u) {
				e = FLASH_Read(fl + o + k, back, 256);
				for (unsigned i = 0; e == FLASH_OK && i < 256u; i++)
					if (back[i] != 0xFFu)
						e = 1;
			}
			if (e == FLASH_OK)
				break;
			if (t >= 2u)
				return flash_no(e == 1u ? "left " : "erase ", e);
			FLASH_Unprotect();
		}
	}
	return true;
}

/* one page as stored, checked */
static bool page(uint32_t fl, const uint8_t *p)
{
	uint8_t back[256] __attribute__((aligned(4)));

	SYSTEM_WatchdogClear();
	uint32_t e = FLASH_Program(fl, p, 256);
	if (e != FLASH_OK)
		return flash_no("write ", e);
	if ((e = FLASH_Read(fl, back, 256)) != FLASH_OK)
		return flash_no("read ", e);
	for (unsigned i = 0; i < 256u; i++)
		if (back[i] != p[i])
			return flash_no("check ", 0);
	return true;
}

/* ------------------------------------------------------------------ what is in the radio */
static uint32_t sys_sum(void)
{
	static uint32_t sum;
	static bool known;

	if (!known) {                        /* the running system never changes: once */
		sum = 0;
		for (uint32_t s = 0; s < PATCH_SECTORS; s++) {
			uint32_t c = PATCH_Crc32(0, (const uint8_t *)(uintptr_t)(MAP_SYSTEM + s * MAP_SECTOR), MAP_SECTOR);
			uint8_t b[4] = { (uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16), (uint8_t)(c >> 24) };
			sum = PATCH_Crc32(sum, b, 4);
			SYSTEM_WatchdogClear();
		}
		known = true;
	}
	return sum;
}

static void info(void)
{
	const SysHead_t *sys = (const SysHead_t *)(uintptr_t)MAP_SYSTEM;
	const ModHead_t *h;
	char b[160], *o;                     /* the @sys line: up to 98 characters and a build name of up to 39 */

	o = phex(put(b, "@sys kind="), sys->kind, 2);
	o = phex(put(o, " layout="), MAP_LAYOUT, 2);
	o = phex(put(o, " api="), sys->api, 8);
	o = phex(put(o, " sum="), sys_sum(), 8);
	o = phex(put(o, " end="), sys->end, 8);
	o = phex(put(o, " stage="), MAP_STAGE_LEN, 6);
	o = APPS_PutInt(put(o, " batt="), BATTERY_Raw() ? BATTERY_Percent() : -1);
	o = put(put(o, " ahead="), UPD_AHEAD);
	put(put(o, " build="), VERSION_Build());
	MON_Line(b);
	for (int i = 0; (h = MODULES_Head(i)) != 0; i++) {
		o = phex(put(b, "@mod "), (uint32_t)(uintptr_t)h, 8);
		*o++ = ' ';
		o = phex(o, h->id, 2);
		*o++ = ' ';
		o = phex(o, h->size, 4);
		*o++ = ' ';
		o = phex(o, PATCH_Crc32(0, (const uint8_t *)h, h->size), 8);
		*o++ = ' ';
		const char *name = MODULES_Name(h);
		for (unsigned k = 0; k < 16u && name[k]; k++)   /* a damaged module's name may not end */
			*o++ = name[k];
		*o = 0;
		MON_Line(b);
		o = phex(put(b, "@ver "), h->id, 2);    /* a line of its own: older pages take all of @mod's end as the name */
		*o++ = ' ';
		phex(o, h->ver, 4);
		MON_Line(b);
		SYSTEM_WatchdogClear();
	}
	if (EXTFLASH_ReadId() != EXTFLASH_ID)
		return;
	o = phex(put(b, "@shelf run="), MAP_RUN, 8);
	o = phex(put(o, " len="), MAP_RUN_LEN, 6);
	o = phex(put(o, " free="), SHELF_Free(), 2);
	o = phex(put(o, " of="), SHELF_SECTORS, 2);
	o = phex(put(o, " max="), SHELF_MAX, 2);
	o = phex(put(o, " big="), MAP_BIG, 8);
	o = phex(put(o, " blen="), MAP_BIG_LEN, 6);
	put(o, " cache=1");                 /* 1.0.19: apps run from anywhere in a cache (module/loader.c) */
	MON_Line(b);
	for (int i = 0; SHELF_App(i); i++) {
		const ShelfApp_t *x = SHELF_App(i);
		o = phex(put(b, "@xapp "), x->id, 2);
		*o++ = ' ';
		o = phex(o, x->ver, 4);
		*o++ = ' ';
		o = phex(o, x->size, 4);
		*o++ = ' ';
		o = phex(o, x->crc, 8);
		*o++ = ' ';
		o = phex(o, x->sectors, 2);
		*o++ = ' ';
		put(o, x->name);
		MON_Line(b);
	}
}

/* ------------------------------------------------------------------ what comes in */
#define UNITS ((MAP_MODULES_END - MAP_MODULES) / MAP_UNIT)
static uint8_t s_own[UNITS];             /* whose each unit is: 1 + the owner's first unit; 0 = free */
static bool    s_own_set;

static void own(uint32_t at, uint32_t units)
{
	uint32_t u = (at - MAP_MODULES) / MAP_UNIT;

	for (uint32_t i = 0; i < UNITS; i++)   /* what was at this place is gone */
		if (s_own[i] == u + 1u)
			s_own[i] = 0;
	for (uint32_t i = u; i < u + units && i < UNITS; i++)
		s_own[i] = (uint8_t)(u + 1u);
}

static uint32_t owned(uint32_t at)       /* the units of the module that starts here; 0 = none does */
{
	uint32_t n = 0, u = (at - MAP_MODULES) / MAP_UNIT;

	for (uint32_t i = u; i < UNITS && s_own[i] == u + 1u; i++)
		n++;
	return n;
}

static bool mod_room(uint32_t at, uint32_t units)
{
	const ModHead_t *h;
	uint32_t u;

	if (!s_own_set) {                    /* as at power-on; kept up by what is written since */
		for (int i = 0; (h = MODULES_Head(i)) != 0; i++)
			own((uint32_t)(uintptr_t)h, h->units);
		s_own_set = true;
	}
	if (at < MAP_MODULES || (at & (MAP_UNIT - 1u)) || !units || units > UNITS || at + units * MAP_UNIT > MAP_MODULES_END)
		return false;
	if (units > 1u && (at & (MAP_SECTOR - 1u)))
		return false;
	if (at < MAP_RUN + MAP_RUN_LEN && MAP_RUN < at + units * MAP_UNIT && !owned(at))
		return false;                    /* the run slot: only an app from before there was one stays in its place */
	u = (at - MAP_MODULES) / MAP_UNIT;
	for (uint32_t i = u; i < u + units; i++)
		if (s_own[i] && s_own[i] != u + 1u)
			return false;                /* it would run into another one */
	return true;
}

/* One unit, as stored (0: blank); the other half of its sector stays as it is. A power cut can lose the two small apps
 * of the sector, never half of one: only they have their bytes in it. */
static bool unit_write(uint32_t fl, const uint8_t *p)
{
	uint8_t *sec = gScratch + MAP_SECTOR;
	uint32_t base = fl & ~(MAP_SECTOR - 1u), mine = fl - base;

	uint32_t e = FLASH_Read(base, sec, MAP_SECTOR);
	if (e != FLASH_OK)
		return flash_no("read ", e);
	for (uint32_t i = 0; i < MAP_UNIT; i++)
		sec[mine + i] = p ? p[i] : 0xFF;
	for (unsigned t = 0; ; t++) {
		bool ok = erase(base, MAP_SECTOR);
		for (uint32_t o = 256u; ok && o < MAP_SECTOR; o += 256u)
			if (o != MAP_UNIT)
				ok = page(base + o, sec + o);
		/* the headers last, the other app's first */
		if (ok && page(base + (mine ^ MAP_UNIT), sec + (mine ^ MAP_UNIT)) && page(base + mine, sec + mine))
			return true;
		if (t >= 2u)
			return false;
	}
}

static bool big_write(uint32_t fl, uint32_t len, uint32_t n)
{
	for (unsigned t = 0; ; t++) {
		bool ok = erase(fl, len);
		for (uint32_t o = 256u; ok && o < n; o += 256u)
			ok = page(fl + o, gScratch + o);
		if (ok && page(fl, gScratch))        /* its header last: until now there is no module */
			return true;
		if (t >= 2u)
			return false;
	}
}

static uint32_t stored(uint32_t at)      /* the word the flash itself has there */
{
	uint8_t b[32] __attribute__((aligned(4)));

	if (FLASH_Read(MAP_FL(at), b, 32) != FLASH_OK)
		return 0;
	PATCH_Crypt(MAP_FL(at), b, 32);
	return *(const uint32_t *)(const void *)b;
}

/* After a write that failed: an app whose header is gone must leave the list, nobody may look at it any more. */
static void settle(void)
{
	const ModHead_t *h;

	for (int i = 0; (h = MODULES_Head(i)) != 0; )
		if (stored((uint32_t)(uintptr_t)h) == MOD_MAGIC)
			i++;
		else {
			own((uint32_t)(uintptr_t)h, 0);
			MODULES_Drop(h);
		}
}

/* Where a write can be tried without harm: the copier's spare sector, and one between the small and the big apps. */
static const uint32_t TRY[2] = { MAP_SPARE, MAP_RUN + 0x2000u };

static void try_line(uint32_t a)         /* what the flash has there, as stored */
{
	uint8_t w[16] __attribute__((aligned(4)));
	char b[64], *o;

	FLASH_Read(MAP_FL(a), w, 16);
	o = phex(put(b, "@try "), a, 8);
	for (unsigned i = 0; i < 16u; i += 4u) {
		*o++ = ' ';
		o = phex(o, *(const uint32_t *)(const void *)(w + i), 8);
	}
	MON_Line(b);
}

/* Erase and program them, saying what the flash answers at each step; `look` after a restart shows whether it stayed. */
static void try_write(void)
{
	if (PATCH_MapWrong(&PORT)) {
		MON_Line("@write no: wrong map");
		return;
	}
	for (unsigned t = 0; t < 2u; t++) {
		uint32_t a = TRY[t], e, n = 0, same = 0;
		uint8_t back[256] __attribute__((aligned(4)));
		char b[80], *o;

		if (a < MAP_MODULES_END && (!mod_room(a, 2) || owned(a)))
			continue;                    /* an app is there */
		o = phex(put(b, "@write "), a, 8);
		o = phex(put(o, " status="), FLASH_ReadStatus(), 8);
		o = phex(put(o, " erase="), FLASH_Erase4K(MAP_FL(a)), 8);
		o = phex(put(o, "/"), FLASH_ReadStatus(), 8);
		for (uint32_t k = 0; k < MAP_SECTOR; k += 256u) {
			FLASH_Read(MAP_FL(a) + k, back, 256);
			for (unsigned i = 0; i < 256u; i++)
				n += back[i] != 0xFFu;
		}
		phex(put(o, " left="), n, 4);
		MON_Line(b);
		for (unsigned i = 0; i < 256u; i++)
			s_page[i] = (uint8_t)(i * 7u + gAppsUptimeMs);
		e = FLASH_Program(MAP_FL(a), s_page, 256);
		o = phex(put(b, "@write "), a, 8);
		o = phex(put(o, " program="), e, 8);
		o = phex(put(o, "/"), FLASH_ReadStatus(), 8);
		FLASH_Read(MAP_FL(a), back, 256);
		for (unsigned i = 0; i < 256u; i++)
			same += back[i] == s_page[i];
		phex(put(o, " same="), same, 4);
		MON_Line(b);
		try_line(a);
		SYSTEM_WatchdogClear();
	}
}

/* For looking at a radio where something does not stick: what the flash says of itself, and every unit where it and the
 * memory window see different things or an app that is not in the list. */
static void look(void)
{
	char b[96], *o;

	o = phex(put(b, "@flash id="), FLASH_ReadId(), 6);
	o = phex(put(o, " status="), FLASH_Unprotect(), 4);
	o = phex(put(o, " sfc="), REG32(0x001F0200u), 8);
	o = phex(put(o, " baud="), REG32(0x001F0204u), 4);
	o = phex(put(o, " spi="), REG32(0x001E1C00u), 8);
	phex(put(o, " baud="), REG32(0x001E1C04u), 4);
	MON_Line(b);
	for (unsigned t = 0; t < 2u; t++)
		try_line(TRY[t]);
	for (uint32_t a = MAP_SYSTEM, said = 0; a < MAP_MODULES_END && said < 12u; a += 32u) {   /* the first of each sector */
		uint8_t f[32] __attribute__((aligned(4)));
		unsigned i = 0;

		if (!(a & 0xFFFu))
			SYSTEM_WatchdogClear();
		FLASH_Read(MAP_FL(a), f, 32);
		PATCH_Crypt(MAP_FL(a), f, 32);
		while (i < 8u && ((const uint32_t *)(const void *)f)[i] == ((const uint32_t *)(uintptr_t)a)[i])
			i++;
		if (i == 8u)
			continue;
		o = phex(put(b, "@diff "), a + 4u * i, 8);
		o = phex(put(o, " flash="), ((const uint32_t *)(const void *)f)[i], 8);
		phex(put(o, " seen="), ((const uint32_t *)(uintptr_t)a)[i], 8);
		MON_Line(b);
		said++;
		a |= 0xFE0u;
	}
	for (uint32_t a = MAP_MODULES; a < MAP_MODULES_END; a += MAP_UNIT) {
		const ModHead_t *h = (const ModHead_t *)(uintptr_t)a;
		uint32_t f = stored(a);

		SYSTEM_WatchdogClear();
		if (f != h->magic || (f == MOD_MAGIC && !owned(a))) {
			o = phex(put(b, "@unit "), a, 8);
			o = phex(put(o, " flash="), f, 8);
			o = phex(put(o, " seen="), h->magic, 8);
			put(o, MODULES_Good(h) ? " good" : "");
			MON_Line(b);
		}
	}
}

/* The numbers of apps that the system has nothing of its own with: people's and ours, and some that were part of it once */
static bool shelf_id(uint32_t id)
{
	return id >= 3u && id != 18u;     /* 1 WEATHER, 2 HEARD and 18 SYSTEM INFO are its own; the rest moved out by 1.0.18 (9, 10, 22, 25, 26 before) */
}

static const char *mod_write(void)
{
	const ModHead_t *h = (const ModHead_t *)(void *)gScratch;
	uint32_t fl = MAP_FL(s_at), n = (s_len + 255u) & ~255u;

	if (PATCH_Crc32(0, gScratch, s_len) != s_crc)
		return "crc";
	if (h->magic != MOD_MAGIC || h->layout != MAP_LAYOUT || h->size != s_len || h->def <= s_at || h->def >= s_at + s_len
	    || (!s_patch && (h->api_major != API_MAJOR || h->api_count > API_COUNT)))
		return "not for this system";       /* with a patch waiting it may be for the new one; the loader looks again at power-on */
	if ((h->units != 1u && (h->units & 1u)) || !mod_room(s_at, h->units) || s_len > h->units * MAP_UNIT)
		return "no room";
	{                                        /* nor into another one's RAM; those that share take turns */
		const ModHead_t *o;
		for (int i = 0; (o = MODULES_Head(i)) != 0; i++)
			if ((uint32_t)(uintptr_t)o != s_at && owned((uint32_t)(uintptr_t)o) && !(o->flags & h->flags & MOD_F_SHARED) && h->data_start < o->bss_end
			    && o->data_start < h->bss_end)
				return "no room";
	}
	{
		uint32_t units = h->units;
		if (units == 1u)
			n = MAP_UNIT;
		for (uint32_t i = s_len; i < n; i++)
			gScratch[i] = 0xFF;
		PATCH_Crypt(fl, gScratch, n);        /* as it is stored */
		s_changed = true;
		own(s_at, units);
		if (units == 1u ? unit_write(fl, gScratch) : big_write(fl, units * MAP_UNIT, n))
			return 0;
	}
	settle();
	return s_fl;
}

_Static_assert(MAP_RUN_LEN == SCRATCH_LEN, "xmod: the run slot's apps come whole into gScratch, bigger ones a page at a time");

static bool xbig_ok(const ModHead_t *h)
{
	return shelf_id(h->id) && (s_patch || (h->api_major == API_MAJOR && h->api_count <= API_COUNT));
}

static const char *xbig_write(void)
{
	s_changed = true;
	return SHELF_End(s_crc, xbig_ok);
}

static const char *shelf_write(void)
{
	const ModHead_t *h = (const ModHead_t *)(void *)gScratch;

	if (PATCH_Crc32(0, gScratch, s_len) != s_crc)
		return "crc";
	if (!SHELF_Fits(gScratch, s_len) || !shelf_id(h->id) || (!s_patch && (h->api_major != API_MAJOR || h->api_count > API_COUNT)))
		return "not for this system";
	s_changed = true;
	return SHELF_Put(gScratch, s_len, s_crc);
}

static bool take_out(uint32_t at)
{
	uint32_t n = owned(at);

	s_kind = T_NONE;                     /* gScratch is used here */
	if (n > 1u ? erase(MAP_FL(at), MAP_SECTOR) : unit_write(MAP_FL(at), 0)) {
		own(at, 0);
		MODULES_Drop((const ModHead_t *)(uintptr_t)at);   /* its header is no more: nobody may look at it */
		return true;
	}
	settle();
	return false;
}

/* From the menu: nothing of the app runs, so it only has to leave the list; no restart. */
const char *UPD_Delete(const AppDef_t *app)
{
	const ModHead_t *h = MODULES_HeadOf(app);
	uint32_t at = (uint32_t)(uintptr_t)h;
	ModRow_t r;
	const char *why;

	if (!MODULES_RowOf(app, &r))
		return "PART OF THE SYSTEM";
	if (UPD_Busy() || s_open)
		return "UPDATE UNDER WAY";
	if (BATTERY_Raw() && BATTERY_Percent() < 20u)
		return "BATTERY LOW";
	if (r.shelf) {
		why = SHELF_Remove(r.id);
		return why ? "MEMORY ERROR" : 0;
	}
	return mod_room(at, 1) && take_out(at) ? 0 : s_fl;
}

/* Room for a patch of len bytes in the external flash. The area is ours when its first sector says so; one that is
 * blank from end to end is taken; anything else is left alone (another stock version may keep something there). */
static bool stage_erase(uint32_t len)
{
#if !SETTINGS_ENABLE_SAVE
	(void)len;                           /* this build writes nothing to the external flash */
	return false;
#else
	static const uint8_t MARK[16] = { 'U', 'V', '5', 'R', '-', 'M', 'I', 'N', 'I', ' ', 'P', 'A', 'T', 'C', 'H', '1' };   /* no NUL: 16 bytes exactly */
	uint8_t b[16];
	bool mine = true, blank = true;

	EXTFLASH_Read(MAP_XSTAGE_MARK, b, sizeof b);
	for (unsigned i = 0; i < sizeof b; i++) {
		mine = mine && b[i] == MARK[i];
		blank = blank && b[i] == 0xFF;
	}
	for (uint32_t a = MAP_XSTAGE; !mine && blank && a < MAP_STAGE_END; a += 256u) {
		uint8_t page[256];
		EXTFLASH_Read(a, page, sizeof page);
		for (unsigned i = 0; i < sizeof page; i++)
			blank = blank && page[i] == 0xFF;
		SYSTEM_WatchdogClear();
	}
	if (!mine && (!blank || EXTFLASH_Erase4K(MAP_XSTAGE_MARK) || EXTFLASH_Program(MAP_XSTAGE_MARK, MARK, sizeof MARK)))
		return false;
	for (uint32_t o = 0; o < len; o += MAP_SECTOR) {
		SYSTEM_WatchdogClear();
		if (EXTFLASH_Erase4K(MAP_XSTAGE + o))
			return false;
	}
	return true;
#endif
}

static const char *sys_ready(void)
{
	static const char *const WHY[] = { 0, "header", "crc", "not for this system", "does not unpack", "wrong result" };
	int r;

	s_head.crc = PATCH_Crc32(0, (const uint8_t *)&s_head, sizeof s_head - 4u);
	r = PATCH_Check(&PORT, &s_head, gScratch);
	if (r)
		return WHY[r];
	if (!erase(MAP_FL(MAP_JOURNAL), MAP_SECTOR))
		return "flash";
	s_patch = s_changed = true;              /* the journal is written at the restart (done) */
	return 0;
}

static int b64(char c)
{
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	return c == '+' ? 62 : c == '/' ? 63 : -1;
}

static int stage_page(uint32_t at, const uint8_t *p)
{
#if SETTINGS_ENABLE_SAVE
	return EXTFLASH_Program(MAP_XSTAGE + at, p, 256u);
#else
	(void)at; (void)p;
	return -1;
#endif
}

static bool take(uint8_t v)
{
	if (s_off >= s_len)
		return false;
	if (s_kind != T_SYS && s_kind != T_XBIG)
		gScratch[s_off++] = v;
	else {
		s_page[s_off & 255u] = v;
		s_off++;
		if (!(s_off & 255u) || s_off == s_len) {
			uint32_t at = (s_off - 1u) & ~255u;
			if (s_kind == T_XBIG)
				return SHELF_Page(at, s_page, s_off - at) == 0;
			for (uint32_t i = s_off - at; i < 256u; i++)
				s_page[i] = 0xFF;
			if (stage_page(at, s_page))
				return false;
		}
	}
	return true;
}

/* A line is decoded and checked whole before any of it counts: a byte lost on the way would shift the rest (Sean's radio,
 * 2026-11-28: every app ended with "crc"). The check is behind '=' (4 hex digits, the CRC32's low half); older senders
 * have none. */
static bool data(const char *s)
{
	uint8_t b[150];
	uint32_t off, acc = 0, n = 0, k = 0, sum;
	bool bad = false;

	if (s_kind == T_NONE)
		return fail("nothing open");
	bad = !hex(&s, &off) || off != s_off;
	for (s = skip(s); !bad && *s && *s != '='; s++) {
		int v = b64(*s);
		if (v < 0 || k >= sizeof b) {
			bad = true;
			break;
		}
		acc = acc << 6 | (uint32_t)v;
		n += 6u;
		if (n >= 8u) {
			n -= 8u;
			b[k++] = (uint8_t)(acc >> n);
		}
	}
	while (*s == '=')
		s++;
	if (!bad && hex(&s, &sum) && sum != (PATCH_Crc32(0, b, k) & 0xFFFFu))
		bad = true;
	if (bad || s_off + k > s_len) {
		char t[24];
		phex(put(t, "@up want "), s_off, 6);
		MON_Line(t);
		return false;
	}
	for (uint32_t i = 0; i < k; i++)
		if (!take(b[i])) {
			drop();
			return fail("flash");
		}
	return true;
}

/* one more line of what is new, broken at the spaces */
static void note(const char *s)
{
	bool first = true;

	while (*(s = skip(s)) && s_notes < NOTE_ROWS) {
		char *o = s_note[s_notes++];
		unsigned n = 0, cut = 0, k;

		if (first)
			*o++ = '-';
		*o++ = ' ';
		k = first ? 19u : 20u;
		while (s[n] && n < k) {
			if (s[n] == ' ')
				cut = n;
			n++;
		}
		if (s[n] && s[n] != ' ' && cut)
			n = cut;
		for (unsigned i = 0; i < n; i++)
			*o++ = s[i] >= 'a' && s[i] <= 'z' ? (char)(s[i] - 32) : s[i];
		*o = 0;
		s += n;
		first = false;
	}
}

static bool allowed(void)
{
	if (s_state != GO || gAppsUptimeMs - s_go_ms > CONSENT_MS)
		return fail("ask first");
	if (!s_open)
		return fail("screen closed");
	if (BATTERY_Raw() && BATTERY_Percent() < 20u)
		return fail("battery low");
	return true;
}

static bool deleting(void);
static bool erasing(void);

/* ------------------------------------------------------------------ an apps area that isn't ours (module/shelf.h) */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* @xscan ours, or @xscan used=N and @xmap with one bit a sector: read only, no question asked */
static bool xscan(void)
{
	uint8_t map[SHELF_MAP];
	char b[80], *o;
	uint32_t n;

	if (EXTFLASH_ReadId() != EXTFLASH_ID)
		return fail("no memory");
	if (SHELF_Ours()) {
		MON_Line("@xscan ours");
		return true;
	}
	n = SHELF_Foreign(map);
	phex(put(b, "@xscan used="), n, 3);
	MON_Line(b);
	o = put(b, "@xmap ");
	for (unsigned i = 0; i < SHELF_MAP; i++)
		o = phex(o, map[i], 2);
	MON_Line(b);
	return true;
}

/* @xr ADDR base64, 96 bytes a line, lines of them from ADDR: inside the apps area only, read only, so a copy can be kept
 * before it is erased */
#define XREAD_LINE 96u
static bool xread(const char *s)
{
	uint32_t a, lines = 1;
	uint8_t d[XREAD_LINE];
	char b[12 + XREAD_LINE / 3u * 4u], *o;

	if (!hex(&s, &a))
		return false;
	(void)hex(&s, &lines);
	if (!lines || lines > 16u)
		lines = lines ? 16u : 1u;
	if (a < EXTFLASH_APPS_LO || a >= EXTFLASH_APPS_HI)
		return fail("not in the apps area");
	if (EXTFLASH_ReadId() != EXTFLASH_ID)
		return fail("no memory");
	for (; lines && a < EXTFLASH_APPS_HI; lines--, a += XREAD_LINE) {
		uint32_t n = EXTFLASH_APPS_HI - a < XREAD_LINE ? EXTFLASH_APPS_HI - a : XREAD_LINE;
		EXTFLASH_Read(a, d, n);
		o = phex(put(b, "@xr "), a, 6);
		*o++ = ' ';
		for (uint32_t i = 0; i < n; i += 3u) {
			uint32_t v = (uint32_t)d[i] << 16 | (i + 1u < n ? (uint32_t)d[i + 1u] << 8 : 0) | (i + 2u < n ? d[i + 2u] : 0u);
			*o++ = B64[v >> 18];
			*o++ = B64[v >> 12 & 63u];
			*o++ = i + 1u < n ? B64[v >> 6 & 63u] : '=';
			*o++ = i + 2u < n ? B64[v & 63u] : '=';
		}
		*o = 0;
		MON_Line(b);
		SYSTEM_WatchdogClear();
	}
	return true;
}

/* what PC INSTALL lets in without a key: the answer to `ask` was a key's, or this is the cable and
 * an app of the external flash (1), or also the system and apps of the chip (2). Never a deletion. */
static bool auto_ok(const char *s)
{
	if (!s_auto)
		return true;
	if (!gUpdAuto || MON_OnBt())
		return false;
	if (is(s, "xmod") || is(s, "end"))
		return true;
	return gUpdAuto >= 2u && (is(s, "mod") || (is(s, "sys") && s_want_sys));
}

bool UPD_Command(const char *s)
{
	uint32_t v[7];
	const char *why;

	s_last_ms = gAppsUptimeMs;
	if (is(s, "d"))
		return data(s + 1);
	if (is(s, "info")) {
		info();
		return true;
	}
	if (is(s, "look")) {
		mod_room(MAP_MODULES, 1);            /* s_own */
		look();
		return true;
	}
	if (is(s, "xscan"))
		return xscan();
	if (is(s, "xread"))
		return xread(s + 5);
	if (is(s, "state")) {
		MON_Line(UPD_Busy() ? "@up busy" : s_state == ASK || (s_auto && s_state == GO && !s_open) ? "@up ask" : s_state == GO ? "@up go" : s_state == NO ? "@up no" : "@up idle");
		return true;
	}
	if (is(s, "ask")) {
		unsigned n = 0;
		s += 3;
		if (!hex(&s, &v[0]) || !hex(&s, &v[1]))
			return false;
		s = skip(s);
		for (; s[n] && n < sizeof s_label - 1u; n++)
			s_label[n] = s[n] >= 'a' && s[n] <= 'z' ? (char)(s[n] - 32) : s[n];
		s_label[n] = 0;
		s_want_sys = (uint8_t)v[0];
		s_want_mods = (uint8_t)v[1];
		if (s_state == GO && !s_auto && gAppsUptimeMs - s_go_ms <= CONSENT_MS && s_open && !erasing())
			return true;                 /* already yes; never for an erase: that is asked on its own screen */
		s_state = ASK;
		s_msg = 0;
		s_notes = s_note_top = 0;
		s_show = true;
		if (s_open)                      /* a new question on a screen still up (after FAILED): drawn whole, title too */
			APP_MonRedraw();
		s_auto = gUpdAuto && !MON_OnBt() && (!s_want_sys || gUpdAuto >= 2u) && !deleting() && !erasing();
		if (s_auto) {
			s_state = GO;
			s_go_ms = gAppsUptimeMs;
		}
		return true;
	}
	if (is(s, "note")) {
		if (s_state == ASK)
			note(s + 4);
		return true;
	}
	if (is(s, "bye")) {
		drop();
		s_state = IDLE;
		s_show = false;
		return true;
	}
	if (is(s, "done")) {
		if (s_changed) {
			if (s_patch) {
				uint8_t h[256] __attribute__((aligned(4)));
				for (unsigned i = 0; i < 256u; i++)
					h[i] = i < sizeof s_head ? ((const uint8_t *)&s_head)[i] : 0xFF;
				if (!page(MAP_FL(MAP_JOURNAL), h))
					return fail("flash");
			}
			s_msg = "RESTARTING...";
			s_restart_ms = gAppsUptimeMs ? gAppsUptimeMs : 1u;
		} else {
			s_state = IDLE;
			s_show = false;
		}
		return true;
	}
	if (!allowed())
		return false;
	if (!auto_ok(s))
		return fail("press MENU");
	if (is(s, "try")) {
		try_write();
		return true;
	}
	if (is(s, "sys")) {
		s += 3;
		for (int i = 0; i < 7; i++)
			if (!hex(&s, &v[i]))
				return false;
		if (!v[0] || v[0] > MAP_STAGE_LEN || v[4] > PATCH_SECTORS || v[5] != gVariantKind || v[6] != MAP_LAYOUT)
			return fail("not for this radio");
		if (v[2] != sys_sum())
			return fail("not for this system");
		s_patch = false;
		MODULES_Evict();                     /* nothing runs while the system is checked */
		s_head = (PatchHead_t){ .magic = PATCH_MAGIC, .layout = MAP_LAYOUT, .kind = gVariantKind, .steps = v[4],
		                        .patch_len = v[0], .patch_crc = v[1], .old_sum = v[2], .new_sum = v[3] };
		if (!erase(MAP_FL(MAP_JOURNAL), MAP_SECTOR))
			return fail("flash");
		if (!stage_erase(v[0]))
			return fail("memory");
		s_len = v[0];
		s_off = 0;
		s_kind = T_SYS;
		s_msg = "SYSTEM";
		return true;
	}
	if (is(s, "mod")) {
		s += 3;
		if (!hex(&s, &v[0]) || !hex(&s, &v[1]) || !hex(&s, &v[2]))
			return false;
		if (v[1] < sizeof(ModHead_t) || v[1] > SCRATCH_LEN || !mod_room(v[0], v[1] <= MAP_UNIT ? 1u : (v[1] + MAP_SECTOR - 1u) / MAP_SECTOR * 2u))
			return fail("no room");
		s_at = v[0];
		s_len = v[1];
		s_crc = v[2];
		s_off = 0;
		s_kind = T_MOD;
		s_reason = 0;
		s_msg = "APP";
		return true;
	}
	if (is(s, "xmod")) {                 /* an app for the external flash */
		s += 4;
		if (!hex(&s, &v[0]) || !hex(&s, &v[1]))
			return false;
		if (v[0] < sizeof(ModHead_t) || v[0] > MAP_BIG_LEN || (v[0] > MAP_RUN_LEN) != (v[0] > SCRATCH_LEN))
			return fail("no room");
		if (v[0] > SCRATCH_LEN && (why = SHELF_Begin(v[0])) != 0)
			return fail(why);
		s_len = v[0];
		s_crc = v[1];
		s_off = 0;
		s_kind = v[0] > SCRATCH_LEN ? T_XBIG : T_SHELF;
		s_reason = 0;
		s_msg = "APP";
		return true;
	}
	if (is(s, "xrm")) {
		s += 3;
		if (!hex(&s, &v[0]))
			return false;
		s_changed = true;
		why = SHELF_Remove((uint8_t)v[0]);
		s_msg = why ? "FAILED" : "DELETED";
		s_reason = why;
		return why ? fail(why) : true;
	}
	if (is(s, "end")) {
		if (s_kind == T_NONE || s_off != s_len)
			return fail("not all there");
		why = s_kind == T_SYS ? sys_ready() : s_kind == T_SHELF ? shelf_write() : s_kind == T_XBIG ? xbig_write() : mod_write();
		s_kind = T_NONE;
		s_last_ms = gAppsUptimeMs;
		s_msg = why ? "FAILED" : "OK";
		s_reason = why;
		return why ? fail(why) : true;
	}
	if (is(s, "xclear")) {               /* only after MENU on the ERASE screen, never by PC INSTALL */
		s += 6;
		if (!hex(&s, &v[0]))
			return false;
		if (!erasing() || s_auto)
			return fail("ask first");
		why = SHELF_Clear(v[0]);
		s_msg = why ? "FAILED" : "ERASED";
		s_reason = why;
		return why ? fail(why) : true;
	}
	if (is(s, "rm")) {
		s += 2;
		if (!hex(&s, &v[0]) || !mod_room(v[0], 1))
			return fail("no app there");
		s_changed = true;
		why = take_out(v[0]) ? 0 : s_fl;
		s_msg = why ? "FAILED" : "DELETED";
		s_reason = why;
		return why ? fail(why) : true;
	}
	return false;
}

#ifdef UPD_HOST
void HOST_Restart(void);
#define restart() HOST_Restart()
#else
static void restart(void)
{
	CRASH_CleanOff();
	IRQ_GlobalOff();
	P33_Write(0xA0u, 0x10u);             /* the chip's own restart (P3_PR_PWR; app.c reboot_to_rescue) */
	for (;;)
		;
}
#endif
#else
bool UPD_Command(const char *s) { (void)s; return false; }
const char *UPD_Delete(const AppDef_t *app) { (void)app; return "NOT IN THIS BUILD"; }
#define restart() ((void)0)
#define drop()    (s_kind = T_NONE)
#endif

/* ------------------------------------------------------------------ the screen */
#define NOTE_SHOWN 5u

/* the PC wants to take apps out, and nothing else: its label says so ("DELETE SNAKE", "DELETE APPS") */
static bool deleting(void)
{
	const char *d = "DELETE ", *l = s_label;

	while (*d)
		if (*d++ != *l++)
			return false;
	return true;
}

/* the PC wants to erase the apps area: "ERASE APPS AREA" */
static bool erasing(void)
{
	const char *d = "ERASE ", *l = s_label;

	while (*d)
		if (*d++ != *l++)
			return false;
	return true;
}

static void draw(bool full)
{
	char b[24], *o;
	bool del = deleting(), era = erasing();

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar(del ? "DELETE" : era ? "ERASE" : "UPDATE", "");
	}
	if (UPD_Busy() || s_msg) {
		UI_PrintPadded(s_kind ? "RECEIVING" : "", 2, 24, COLOR_TEXT, COLOR_BG, 21);
		UI_PrintPadded(s_msg ? s_msg : "", 2, 38, COLOR_INFO, COLOR_BG, 21);
		if (s_kind && s_len) {
			uint32_t pc = s_off * 100u / s_len;
			o = APPS_PutInt(b, (int)pc);
			*o++ = '%';
			*o = 0;
			UI_PrintPadded(b, 2, 52, COLOR_TEXT, COLOR_BG, 6);
			ST7735S_FillRect(2, 66, (uint8_t)(pc * 124u / 100u + 1u), 6, COLOR_ACCENT);
			ST7735S_FillRect((uint8_t)(3u + pc * 124u / 100u), 66, (uint8_t)(125u - pc * 124u / 100u), 6, COLOR_FAINT);
		}
		if (s_reason && !s_kind)
			UI_PrintPadded(s_reason, 2, 80, COLOR_WARN, COLOR_BG, 21);
		UI_PrintPadded("KEEP THE LINK AND", 2, 96, COLOR_DIM, COLOR_BG, 21);
		UI_PrintPadded("THE RADIO ON", 2, 106, COLOR_DIM, COLOR_BG, 21);
		return;
	}
	if (s_state == GO) {
		UI_PrintPadded("WAITING FOR THE PC", 2, 24, COLOR_TEXT, COLOR_BG, 21);
		UI_PrintPadded("EXIT   CANCEL", 2, 118, COLOR_DIM, COLOR_BG, 21);
		return;
	}
	if (era) {                               /* the warning is the radio's own, whatever the PC says under it */
		UI_PrintPadded("ERASE OLD DATA FROM", 2, 15, COLOR_WARN, COLOR_BG, 21);
		UI_PrintPadded("ANOTHER FIRMWARE?", 2, 26, COLOR_WARN, COLOR_BG, 21);
		UI_PrintPadded("IT IS GONE FOR GOOD", 2, 36, COLOR_TEXT, COLOR_BG, 21);
		for (unsigned r = 0; r < NOTE_SHOWN; r++)
			UI_PrintPadded(s_note_top + r < s_notes ? s_note[s_note_top + r] : "", 2, (uint8_t)(49u + 10u * r), COLOR_TEXT, COLOR_BG, 21);
		UI_PrintPadded("MENU ERASE", 2, 107, COLOR_WARN, COLOR_BG, 14);
		UI_PrintPadded("EXIT KEEP", 2, 117, COLOR_TEXT, COLOR_BG, 14);
		UI_PrintPadded(s_note_top ? "UP" : "", 98, 107, COLOR_DIM, COLOR_BG, 5);
		UI_PrintPadded(s_notes > s_note_top + NOTE_SHOWN ? "DOWN" : "", 98, 117, COLOR_DIM, COLOR_BG, 5);
		return;
	}
	UI_PrintPadded(!del ? "UPDATE AVAILABLE" : s_want_mods > 1u ? "DELETE THESE APPS?" : "DELETE THIS APP?", 2, 15, COLOR_WARN, COLOR_BG, 21);
	UI_PrintPadded(del ? s_label + 7 : s_label, 2, 26, COLOR_TEXT, COLOR_BG, 21);
	o = b;
	for (const char *q = s_want_sys ? s_want_mods ? "SYSTEM + " : "SYSTEM" : ""; *q; )
		*o++ = *q++;
	if (s_want_mods && (!del || s_want_mods > 1u)) {
		o = APPS_PutInt(o, s_want_mods);
		for (const char *q = s_want_mods == 1u ? " APP" : " APPS"; *q; )
			*o++ = *q++;
	}
	*o = 0;
	UI_PrintPadded(b, 2, 36, COLOR_INFO, COLOR_BG, 21);
	for (unsigned r = 0; r < NOTE_SHOWN; r++)
		UI_PrintPadded(s_note_top + r < s_notes ? s_note[s_note_top + r] : "", 2, (uint8_t)(49u + 10u * r), COLOR_TEXT, COLOR_BG, 21);
	UI_PrintPadded(del ? "MENU DELETE" : "MENU INSTALL", 2, 107, COLOR_TEXT, COLOR_BG, 14);
	UI_PrintPadded(del ? "EXIT KEEP" : "EXIT LATER", 2, 117, COLOR_TEXT, COLOR_BG, 14);
	UI_PrintPadded(s_note_top ? "UP" : "", 98, 107, COLOR_DIM, COLOR_BG, 5);
	UI_PrintPadded(s_notes > s_note_top + NOTE_SHOWN ? "DOWN" : "", 98, 117, COLOR_DIM, COLOR_BG, 5);
}

static void enter(void)
{
	s_open = true;
	s_last_ms = gAppsUptimeMs;
}

static void leave(void)                      /* a transfer under way is dropped: what is running is untouched */
{
	s_open = s_show = false;
	drop();
	if (s_state == ASK)
		s_state = NO;
	if (s_state == GO)
		s_state = IDLE;
	s_patch = false;                         /* a patch is put in by `done` only */
	if (s_changed)
		restart();                           /* an app may be gone or new: the list is made at power-on */
}

static AppsResult_t key(KEY_Code_t k)
{
	if (UPD_Busy() || KEYBOARD_Poll() == KEY_INVALID)   /* only the radio's own keys answer */
		return APPS_STAY;
	if (s_state == ASK && k == KEY_ACT_MENU) {
		s_state = GO;
		s_auto = false;
		s_go_ms = s_last_ms = gAppsUptimeMs;
		draw(true);
		return APPS_STAY;
	}
	if (s_state == ASK && k == KEY_ACT_DOWN && s_notes > s_note_top + NOTE_SHOWN)
		s_note_top++;
	else if (s_state == ASK && k == KEY_ACT_UP && s_note_top)
		s_note_top--;
	if (k == KEY_ACT_EXIT) {
		s_state = s_state == ASK ? NO : IDLE;
		return APPS_EXIT;
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	static uint16_t ms;

	if (s_restart_ms && gAppsUptimeMs - s_restart_ms > 500u) {   /* the answer is out */
		draw(true);
		restart();
	}
	if (s_kind != T_NONE && gAppsUptimeMs - s_last_ms > SILENT_MS) {
		drop();
		s_msg = "LINK LOST";
	}
	if (!s_show || (s_state != ASK && !s_restart_ms && gAppsUptimeMs - s_last_ms > 120000u))
		return APPS_EXIT;
	if (full || (ms = (uint16_t)(ms + APP_TICK_MS)) >= 250u) {
		ms = 0;
		draw(full);
	}
	return APPS_STAY;
}

const AppDef_t APP_UPDATE = { "UPDATE", enter, key, tick, leave, false, true,
	"MENU    YES\nEXIT    LATER\nUP/DOWN WHAT IS NEW\nTHE PC OR PHONE SENDS\nTHE UPDATE; THE RADIO\nRESTARTS AT THE END.", 0 };
