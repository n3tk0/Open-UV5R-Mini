/* Open-UV5R-Mini: where everything sits in the app slot (docs/PATCH-UPDATE.md). The same numbers are in image.ld,
 * module.ld, src/firmware.ld, src/core/core.ld and tools/mkapi.py (tests/patch_host.py checks they agree).
 *
 *   core     0x01E00100..0x01E06000  start-up, the cable update mode (the update installer), the patch copier.
 *                                    Only a full cable update writes it: no code path of a patch can reach it.
 *   system   0x01E06000..0x01E52000  the radio: everything that isn't an app module (304 KB; 204 KB until layout 3)
 *   modules  0x01E52000..0x01E69000  the apps, in units of 2 KB. A small app (one unit) may share a 4 KB sector with one
 *                                    other small app; a bigger one has whole sectors, so a power cut while one app is
 *                                    written can't leave half of another
 *     run    0x01E56000..0x01E5A000  in there: the app of the external flash that was opened last (module/shelf.h). No
 *                                    app has its place here
 *   journal  0x01E69000..0x01E6A000  the system patch waiting or under way
 *   spare    0x01E6A000..0x01E6B000  the copier's spare sector (the sector being replaced, kept against a power cut)
 *   big      0x01E6B000..0x01E77000  the big run slot (MAP_BIG)
 *
 * The system patch as received waits in the EXTERNAL flash (MAP_XSTAGE), which the core reads with driver/extflash.c.
 *
 * Flash address = XIP address - 0x01E00000 + 0x4000: flash.bin, whose app area is at its 0x3000, sits at flash 0x1000. The
 * 4 KB sectors of both line up. (Layouts 1 and 2 had 0x3000 here, so they wrote one sector too low.) */
#ifndef MODULE_MAP_H
#define MODULE_MAP_H

#include <stdint.h>

#define MAP_XIP         0x01E00000u
#define MAP_FLASH       0x4000u         /* flash address of MAP_XIP: the app area, where stored bytes are encrypted */
#define MAP_SECTOR      0x1000u
#define MAP_UNIT        0x800u

#define MAP_CORE        0x01E00100u
#define MAP_SYSTEM      0x01E06000u
#define MAP_SYSTEM_END  0x01E52000u
#define MAP_MODULES     0x01E52000u
#define MAP_MODULES_END 0x01E69000u
#define MAP_RUN         0x01E56000u
#define MAP_RUN_LEN     0x4000u
#define MAP_JOURNAL     0x01E69000u
#define MAP_SPARE       0x01E6A000u
#define MAP_BIG         0x01E6B000u     /* an app of the external flash bigger than MAP_RUN_LEN runs from here */
#define MAP_BIG_LEN     0xC000u
#define MAP_END         0x01E77000u     /* the end of the app slot */

/* RAM of its own for an app that stays running while other apps are open (APP_RESIDENT, apps.h): the top of the
 * Bluetooth RAM, on a system with Bluetooth (ENABLE_BT_LE), classic or not. It is taken from the Bluetooth heap while such an app
 * is loaded (bt_le.c BTLE_Reserve), and no other app that opens ends it. */
#define MAP_RES_RAM     0x00009000u
#define MAP_RES_END     0x0000C000u

#define MAP_SYSTEM_LEN  (MAP_SYSTEM_END - MAP_SYSTEM)

/* External flash addresses. A sector that says the area is ours, then the system patch. */
#define MAP_XSTAGE_MARK 0x0C9000u
#define MAP_XSTAGE      0x0CA000u
#define MAP_STAGE_END   0x100000u
#define MAP_STAGE_LEN   (MAP_STAGE_END - MAP_XSTAGE)

/* Where apps built for layout 3 were linked: those with a list of their addresses are moved from there (module/shelf.c). */
#define MAP3_RUN        0x01E42000u
#define MAP3_BIG        0x01E54000u
#define MAP_FL(xip)     ((xip) - MAP_XIP + MAP_FLASH)

/* Raised when the layout above or the core's hand-over changes: a patch needs the same number on both sides. */
#define MAP_LAYOUT      4u
/* An app of the external flash made for layout 3 still runs: the interface it calls has not moved. */
#define MAP_APP_LAYOUT_OK(l) ((l) == MAP_LAYOUT || (l) == 3u)

/* The system's header, at MAP_SYSTEM (src/module/syshead.c). The core starts the system only with a good one. */
#define SYS_MAGIC       0x3153554Fu     /* "OUS1" */
#define SYS_KIND_NRF    1u
#define SYS_KIND_NRFB   2u
typedef struct {
	uint32_t magic;
	uint32_t layout;                    /* MAP_LAYOUT */
	uint32_t kind;                      /* SYS_KIND_*: checked against the core's own */
	uint32_t entry;                     /* _start */
	uint32_t end;                       /* first address after the image */
	uint32_t api;                       /* API_MAJOR << 16 | API_COUNT */
	char     build[40];
} SysHead_t;                            /* 64 bytes; the jump table (api.S) is at +0x80 */

/* A module's header, at the start of its first unit (module.ld). Written last, so a part-written one has none. */
#define MOD_MAGIC       0x31444F4Du     /* "MOD1" */
#define MOD_F_BT        1u              /* under BLUETOOTH in the menu */
#define MOD_F_HIDDEN    2u              /* not in the menu */
#define MOD_F_SHARED    4u              /* its RAM is the shared area */
#define MOD_F_RUN       8u              /* made for the run slot: on the shelf, or a copy of that */
#define MOD_F_QUIET    16u              /* its keys leave dual watch alone (games) */
#define MOD_F_CALL     32u              /* the shelf's: its AppDef_t has ptt_stays */
#define MOD_F_BIG     128u              /* the shelf's: made for the big run slot, whatever its size (an app that goes on
                                          * in the background, so that one in the small slot leaves it alone; 1.0.18) */
#define MOD_F_MODE     64u              /* offers a mode for MODULATION: runs in the background on the main screen's
                                         * frequency (app.c mode_tick; #define APP_MODE 1 in the app), or several modes
                                         * (#define APP_MODES "NXDN48,NXDN96": their names in the header's modes) */
typedef struct {
	uint32_t magic;
	uint16_t api_major, api_count;      /* built with: needs this major, at least this many entries */
	uint32_t def;                       /* its AppDef_t */
	uint32_t size;                      /* bytes from the header on: code, then the first values of its data */
	uint32_t data_load, data_start, data_end, bss_end;
	uint8_t  id, flags, units, zero;        /* units: 1, or an even number from a 4 KB boundary */
	uint32_t layout;
	uint16_t ver, relocs;               /* its version, 0x0102 = 1.2; 0 = from before there were any. relocs: the shelf's
	                                     * list of its addresses, the last words of size (module/shelf.h, 1.0.19; 0 before) */
	char     modes[20];                 /* MOD_F_MODE: the names of its modes, each ended by a 0, up to 4, 19 bytes in all
	                                     * (the web builder puts them here); none (all 0): one mode, by the app's name */
} ModHead_t;                            /* 64 bytes */

#endif
