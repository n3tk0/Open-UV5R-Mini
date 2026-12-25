/* Open-UV5R-Mini: the real updater (src/app/updater.c, src/module/loader.c, src/patch/patch.c) on the PC, as a program
 * that talks like the radio: lines in on stdin, replies on stdout (tests/updater_host.py).
 *
 *   updater_host IMAGE FLASHOUT
 * IMAGE: firmware.bin, mapped where the radio has it (0x01E00100). Lines: "!up ..." as the cable sends them;
 * "KEY MENU" / "KEY EXIT" a press on the radio, "FAKE MENU" one over the link (no key is down), "TICK n" n ms of the
 * main loop, "BATT n", "QUIT" (the flash is written to FLASHOUT, 1 MB raw).
 * It needs memory at the radio's addresses: Windows and Linux give it; macOS keeps the first 4 GB of a 64-bit program
 * unmapped. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "app/app.h"
#include "app/battery.h"
#include "app/keys.h"
#include "app/monitor.h"
#include "app/updater.h"
#include "driver/extflash.h"
#include "driver/flash.h"
#include "module/loader.h"
#include "module/shelf.h"
#include "patch/patch.h"
#include "variant.h"

static uint8_t flash[0x100000], ext[0x200000], *xip;
static int no_ext, ext_cut = -1;         /* ext_cut: so many erases and programs of it still work, then the power is gone */
static unsigned erases;
static int bad_erase, batt = 90, key_down, restarted;
uint16_t gAppTickMs = 10;
uint32_t gAppsUptimeMs = 5000;
uint32_t gAppsTune; int gAppsChannel; bool gAppsFlashOk;
bool gDebug, gPicOn;
uint8_t gMonBt;
const uint32_t gVariantKind = SYS_KIND_NRF;

/* what the system may write (driver/flash.c WRITABLE): checked here again */
static int may(uint32_t a, uint32_t n) { return a >= MAP_FL(MAP_MODULES) && a + n <= MAP_FL(MAP_END); }
uint32_t FLASH_Read(uint32_t a, uint8_t *b, uint32_t n) { memcpy(b, flash + a, n); return FLASH_OK; }
uint32_t FLASH_ReadStatus(void) { return 0; }
uint32_t FLASH_ReadId(void) { return 0x856014; }
uint32_t FLASH_Unprotect(void) { return 0; }
uint32_t FLASH_Erase4K(uint32_t a)
{
	if (bad_erase && bad_erase--) return FLASH_OK;      /* a flash that says yes and does nothing */
	if (!may(a, 0x1000)) { printf("BAD ERASE %X\n", a); return FLASH_ERR_ADDR; }
	memset(flash + a, 0xFF, 0x1000);
	erases++;
	return FLASH_OK;
}
uint32_t FLASH_Program(uint32_t a, const uint8_t *b, uint32_t n)
{
	if (!may(a, n)) { printf("BAD PROGRAM %X\n", a); return FLASH_ERR_ADDR; }
	for (uint32_t i = 0; i < n; i++) flash[a + i] &= b[i];
	return FLASH_OK;
}
/* what the CPU sees there: from now on what the flash has */
void FLASH_DropCache(uint32_t at, uint32_t len)
{
	memcpy((void *)(uintptr_t)at, flash + MAP_FL(at), len);
	PATCH_Crypt(MAP_FL(at), (void *)(uintptr_t)at, len);
}
uint32_t EXTFLASH_ReadId(void) { return no_ext ? 0xFFFFFF : EXTFLASH_ID; }
void EXTFLASH_Read(uint32_t a, uint8_t *b, uint32_t n) { memcpy(b, ext + a, n); }
static int ext_may(uint32_t a, uint32_t n)
{
	if (a >= EXTFLASH_APPS_LO && a + n <= EXTFLASH_APPS_HI)
		return 1;
	if (a >= EXTFLASH_STAGE_LO && a + n <= EXTFLASH_STAGE_HI)
		return 1;
	printf("BAD EXT %X\n", a);
	return 0;
}
int EXTFLASH_Erase4K(uint32_t a)
{
	if (!ext_may(a, 0x1000) || (a & 0xFFF)) return -1;
	if (ext_cut >= 0 && ext_cut-- <= 0) { ext_cut = 0; return -1; }
	memset(ext + a, 0xFF, 0x1000);
	return 0;
}
int EXTFLASH_Program(uint32_t a, const uint8_t *b, uint32_t n)
{
	if (!ext_may(a, n)) return -1;
	if (ext_cut >= 0 && ext_cut-- <= 0) { ext_cut = 0; return -1; }
	for (uint32_t i = 0; i < n; i++) ext[a + i] &= b[i];
	return 0;
}
void APP_BackgroundEnd(void) { }
void APP_Evicted(const AppDef_t *a) { (void)a; printf("EVICTED\n"); }
static unsigned redraws;
void APP_MonRedraw(void) { redraws++; }
const AppDef_t *APP_BackgroundDef(void) { return 0; }
static bool on_bt;
bool MON_OnBt(void) { return on_bt; }
void MON_Line(const char *s) { printf("%s\n", s); }
uint8_t BATTERY_Percent(void) { return (uint8_t)batt; }
uint8_t BATTERY_Raw(void) { return 100; }
const char *VERSION_Build(void) { return "host"; }
void SYSTEM_WatchdogClear(void) {}
void CRASH_CleanOff(void) {}
void IRQ_GlobalOff(void) {}
KEY_Code_t KEYBOARD_Poll(void) { return key_down ? KEY_MENU : KEY_INVALID; }
char *APPS_PutInt(char *b, int v) { return b + sprintf(b, "%d", v); }
void ST7735S_FillRect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
uint8_t UI_PrintString(const char *s, uint8_t x, uint8_t y, uint16_t f, uint16_t b, uint8_t k) { (void)s; (void)x; (void)y; (void)f; (void)b; (void)k; return 0; }
uint8_t UI_PrintPadded(const char *s, uint8_t x, uint8_t y, uint16_t f, uint16_t b, uint8_t k) { (void)s; (void)x; (void)y; (void)f; (void)b; (void)k; return 0; }
void UI_TitleBar(const char *a, const char *b) { (void)a; (void)b; }
void HOST_Restart(void);
void HOST_Restart(void) { restarted = 1; }

static bool open_;
static void ticks(int n)
{
	for (; n > 0; n -= 10) {
		gAppsUptimeMs += 10;
		if (UPD_WantsScreen() && !open_) {
			APP_UPDATE.enter();
			open_ = true;
		}
		if (open_ && APP_UPDATE.tick(false) != APPS_STAY) {
			APP_UPDATE.leave();
			open_ = false;
		}
		if (restarted) {
			printf("RESTART\n");
			return;
		}
	}
}

/* n bytes of memory at address a, or NULL (the caller checks it got a) */
static void *map_at(uintptr_t a, size_t n)
{
#ifdef _WIN32
	return VirtualAlloc((void *)a, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
	void *p = mmap((void *)a, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
	return p == MAP_FAILED ? NULL : p;
#endif
}

int main(int c, char **v)
{
	static char l[400];
	xip = map_at(MAP_XIP, 0x80000);
	uint8_t *ram = map_at(0x20000u, 0x10000);
	FILE *f;

	if (c != 3 || !xip || xip != (void *)(uintptr_t)MAP_XIP || ram != (void *)(uintptr_t)0x20000u) {
		printf("no memory at the radio's addresses\n");
		return 3;
	}
	setvbuf(stdout, 0, _IONBF, 0);
	memset(flash, 0xFF, sizeof flash);
	memset(ext, 0xFF, sizeof ext);
	memset(xip, 0xFF, 0x80000);
	f = fopen(v[1], "rb");
	fread(xip + 0x100, 1, 0x77000, f);
	fclose(f);
	memcpy(flash + MAP_FLASH, xip, 0x78000);
	PATCH_Crypt(MAP_FLASH, flash + MAP_FLASH, 0x78000);
	MODULES_Init();
	SHELF_Init();
	MODULES_Reshelve();
	printf("READY\n");
	while (fgets(l, sizeof l, stdin)) {
		l[strcspn(l, "\r\n")] = 0;
		if (!strncmp(l, "!up ", 4))
			printf(UPD_Command(l + 4) ? "@ok\n" : "@err\n");
		else if (!strncmp(l, "TICK ", 5))
			ticks(atoi(l + 5));
		else if (!strncmp(l, "BADERASE ", 9))
			bad_erase = atoi(l + 9);
		else if (!strcmp(l, "POWER")) {      /* off and on */
			ext_cut = -1;
			FLASH_DropCache(MAP_MODULES, MAP_MODULES_END - MAP_MODULES);
			MODULES_Init();
			SHELF_Init();
			MODULES_Reshelve();
		} else if (!strncmp(l, "OPEN ", 5)) {
			const char *why = 0;
			const AppDef_t *d = MODULES_Find((uint8_t)atoi(l + 5)), *a = 0;
			unsigned e = erases;
			if (d)
				a = MODULES_Ready(d, &why);
			printf("OPENED %s %u\n", !d ? "NONE" : !a ? why : (uintptr_t)a >= MAP_RUN && (uintptr_t)a < MAP_RUN + MAP_RUN_LEN ? "SLOT" : "MAIN", erases - e);
		} else if (!strncmp(l, "EXTCUT ", 7))
			ext_cut = atoi(l + 7);
		else if (!strncmp(l, "NOEXT ", 6))
			no_ext = atoi(l + 6);
		else if (!strncmp(l, "EXTXOR ", 7))
			ext[strtoul(l + 7, 0, 16)] ^= 0x10;
		else if (!strcmp(l, "REDRAWS"))     /* how often the screen was to be drawn whole (APP_MonRedraw) */
			printf("REDRAWS %u\n", redraws);
		else if (!strncmp(l, "AUTO ", 5))
			gUpdAuto = (uint8_t)atoi(l + 5);
		else if (!strncmp(l, "BT ", 3))
			on_bt = atoi(l + 3);
		else if (!strncmp(l, "BATT ", 5))
			batt = atoi(l + 5);
		else if (!strncmp(l, "KEY ", 4) || !strncmp(l, "FAKE ", 5)) {
			key_down = l[0] == 'K';
			if (open_ && APP_UPDATE.key(strstr(l, "MENU") ? KEY_ACT_MENU : KEY_ACT_EXIT) != APPS_STAY) {
				APP_UPDATE.leave();
				open_ = false;
			}
			key_down = 0;
		} else if (!strcmp(l, "QUIT"))
			break;
		printf(".\n");
	}
	f = fopen(v[2], "wb");
	fwrite(flash, 1, sizeof flash, f);
	fclose(f);
	return 0;
}
