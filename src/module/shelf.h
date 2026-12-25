/* Open-UV5R-Mini: the apps kept in the external flash (docs/PATCH-UPDATE.md, "The shelf").
 *
 * The CPU can't run from there. Opening one copies it into the run slot (map.h MAP_RUN) and runs it from that; it stays there until
 * another one is opened, so the same app again costs nothing. They are all linked for the run slot, so any number of them fits.
 * One bigger than the run slot is linked for the big one (MAP_BIG, in the stage) instead, and comes in a page at a time
 * (SHELF_Begin), straight into the external flash: the radio has no RAM for all of it.
 *
 * The area (driver/extflash.h EXTFLASH_APPS_LO) in 4 KB sectors: the first says that it is ours. An app has whole sectors: a page
 * with its ShelfHead_t, written last, then its image as a module (map.h ModHead_t). */
#ifndef MODULE_SHELF_H
#define MODULE_SHELF_H

#include <stdbool.h>
#include <stdint.h>
#include "app/apps.h"
#include "module/map.h"

#define MOD_DEF_LEN       32u           /* AppDef_t in an image: its length, where ptt_stays is */
#define MOD_DEF_PTT_STAYS 21u
#define SHELF_MAX     64            /* 32 until 1.0.18 */
#define SHELF_SECTORS 255u              /* for apps */
#define SHELF_DATA    2u                /* sectors after the image: the app's own persistent record (app/appdata.h) */
#define SHELF_MAGIC   0x31504158u       /* "XAP1" */

typedef struct {
	uint32_t magic, size, crc;          /* of the image */
	uint8_t  id, flags, sectors, zero;  /* MOD_F_*; with the head's page */
	uint16_t ver, layout, api_major, api_count;
	char     name[16];
	uint32_t check;                     /* CRC32 of the rest */
} ShelfHead_t;

/* What the system knows of one. While it isn't in the run slot its address stands for its AppDef_t, of which only the name is there. */
typedef struct {
	const char *name;
	char        text[13];
	uint8_t     id, flags, sectors;
	uint32_t    crc;
	uint16_t    ver, size;
	uint16_t    api_major, api_count;
	uint8_t     sector;
} ShelfApp_t;

void              SHELF_Init(void);      /* at power-on: what is there */
const ShelfApp_t *SHELF_App(int i);      /* 0 after the last */
uint32_t          SHELF_Free(void);      /* sectors */
/* The two sectors an app keeps its own bytes in (app/appdata.h), and its id, or false: not an app of the shelf, or one
 * put there before there were data sectors (install it again). They are inside the app's own sectors and go with it. */
bool              SHELF_DataOf(const void *def, uint32_t *lo, uint32_t *hi, uint8_t *id);
void              SHELF_ReadHead(const ShelfApp_t *a, uint32_t off, void *to, uint32_t n);   /* bytes of its ModHead_t */
/* These return 0, or why not */
const char       *SHELF_Put(const uint8_t *image, uint32_t size, uint32_t crc);   /* one that SHELF_Fits */
const char       *SHELF_Remove(uint8_t id);
/* An area that isn't ours: SHELF_Put says "memory in use" when it holds anything without the mark (another firmware's
 * leftovers, or data of a kind nobody has looked at). SHELF_Foreign: its sectors that are not blank, one bit each
 * (sector 0, at EXTFLASH_APPS_LO, in bit 7 of map[0]), and their count. SHELF_Clear erases exactly those, after the
 * owner said yes on the radio, when there are still expect of them; the mark goes in last. It refuses a chip without
 * our ID and one that shows its first megabyte here again (the calibration would go). */
#define SHELF_MAP 32u                   /* bytes: 256 sectors */
bool              SHELF_Ours(void);
uint32_t          SHELF_Foreign(uint8_t map[SHELF_MAP]);
const char       *SHELF_Clear(uint32_t expect);
/* Anywhere (1.0.19): an app is linked for its run slot (SHELF_SlotOf), and its image ends with a list of the places that hold an
 * address (ModHead_t relocs): SHELF_Load puts it at any 4 KB boundary r of the main flash's modules or the big slot and changes
 * them for r on the way. After it a stamp (which app, the CRC of the copy, a count) says what is there: copies are kept and
 * found again at power-on, so an app is written to the main flash only when it isn't there already (module/loader.c). */
#define SHELF_R_ABS32  8u               /* the ELF relocation types (pi32v2-isa docs/ELF.md) */
#define SHELF_R_MOV32  5u
#define SHELF_R_CALL   2u
#define SHELF_R_XCALL  4u
#define SHELF_STAMP    0x31505453u      /* "STP1" */
typedef struct { uint32_t magic, crc, here, gen; } ShelfStamp_t;   /* crc: the shelf's image; here: the copy's */
const char       *SHELF_Load(const ShelfApp_t *a, uint32_t r, uint32_t gen);   /* the caller sees that nothing there is in use */
uint32_t          SHELF_Relocs(const ShelfApp_t *a);   /* 0: it runs only where it was linked */
uint32_t          SHELF_Foot(uint32_t size, uint32_t relocs);   /* the bytes a copy takes, with its stamp if it has one */
bool              SHELF_StageFree(void);
bool              SHELF_Stamped(const ShelfApp_t *a, uint32_t r, uint32_t *gen);   /* a good copy of it at r */
/* May this go on the shelf? A module for the run slot with RAM of the shared area. (Not which system it needs.) */
bool              SHELF_Fits(const uint8_t *image, uint32_t size);
/* Where it runs: MAP_RUN, or MAP_BIG for one bigger than MAP_RUN_LEN */
uint32_t          SHELF_Slot(uint32_t size);
uint32_t          SHELF_SlotOf(const ShelfApp_t *a);   /* the one it runs in (MOD_F_BIG) */
/* One bigger than the RAM takes: SHELF_Begin, then its pages in order (256 bytes, the last may be shorter), then SHELF_End; it
 * is on the shelf only once that says yes. ok: the caller's own look at its header. */
const char       *SHELF_Begin(uint32_t size);
const char       *SHELF_Page(uint32_t off, const uint8_t *p, uint32_t n);
const char       *SHELF_End(uint32_t crc, bool (*ok)(const ModHead_t *h));

/* Apps that were built into the system until 1.0.17 and are apps of the apps repo now: the ids they keep (modules.def gaps), for
 * the places the system still knows one (the key actions, the call over a game). */
enum {
	MOD_SPECTRUM = 3, MOD_METER = 4, MOD_CHANNELS = 5, MOD_APRS = 6, MOD_SUBGHZ = 7, MOD_MORSE = 8, MOD_FCOPY = 11, MOD_SNAKE = 12,
	MOD_BTSCAN = 13, MOD_BTBEACON = 14, MOD_BTSERIAL = 15, MOD_BTCHIRP = 16, MOD_BTINFO = 17, MOD_WATERFALL = 19, MOD_FREQLIST = 20,
	MOD_MARINE = 21, MOD_TIMER = 23, MOD_HAMREF = 24, MOD_FINDHUB = 27, MOD_TEXT = 28,
};

#endif
