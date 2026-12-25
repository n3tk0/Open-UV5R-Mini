/* Open-UV5R-Mini: the apps there are. See module/loader.h. */
#include "module/loader.h"
#include "module/modules.h"
#include "module/shelf.h"
#if BT_LE_ENABLE
#include "bt/bt.h"
#endif

/* shelf: an app of the external flash. def is then its stand-in, and the real one while it is in the run slot */
static struct { const AppDef_t *def; const ModHead_t *head; const ShelfApp_t *shelf; uint8_t id, flags, use; } s_app[MODULES_MAX];
static uint8_t s_n;

static void add(const AppDef_t *def, const ModHead_t *head, uint8_t id, uint8_t flags)
{
	uint8_t i;

	if (s_n >= MODULES_MAX)
		return;
	for (i = s_n; i && s_app[i - 1u].id > id; i--)   /* by id: the menu's order */
		s_app[i] = s_app[i - 1u];
	s_app[i].def = def;
	s_app[i].head = head;
	s_app[i].shelf = 0;
	s_app[i].id = id;
	s_app[i].flags = flags;
	s_app[i].use = 0;
	s_n++;
}

/* the flash a module takes: a copy of an app of the shelf by its size and stamp (module/shelf.h), the others by their units */
static uint32_t foot(const ModHead_t *h)
{
	return h->flags & MOD_F_RUN ? (SHELF_Foot(h->size, h->relocs) + MAP_SECTOR - 1u) & ~(MAP_SECTOR - 1u) : h->units * MAP_UNIT;
}

#ifdef SPLIT_IMAGE
/* a module's variables: in the modules' RAM, or, for a resident app, in the RAM kept for one (map.h) */
static bool ram_ok(const ModHead_t *h)
{
	if (h->data_end < h->data_start || h->bss_end < h->data_end)
		return false;
#if BT_LE_ENABLE
	if (h->data_start >= MAP_RES_RAM && h->bss_end <= MAP_RES_END)
		return true;
#endif
	return h->data_start >= MOD_RAM && h->bss_end <= MOD_RAM_END;
}

bool MODULES_Good(const ModHead_t *h)
{
	uint32_t at = (uint32_t)(uintptr_t)h;

	if ((h->flags & MOD_F_RUN) && h->magic == MOD_MAGIC && h->size <= MAP_BIG_LEN)   /* a copy: anywhere in the cache */
		return MAP_APP_LAYOUT_OK(h->layout) && h->api_major == API_MAJOR && h->api_count <= API_COUNT && !(at & (MAP_SECTOR - 1u))
		       && h->size >= sizeof *h && ((at >= MAP_MODULES && at + foot(h) <= MAP_MODULES_END)
		                                   || (at >= MAP_BIG && at + foot(h) <= MAP_BIG + MAP_BIG_LEN))
		       && h->def > at && h->def < at + h->size
		       && ram_ok(h) && h->data_load >= at && h->data_load <= at + h->size
		       && h->data_end - h->data_start <= at + h->size - h->data_load;
	return h->magic == MOD_MAGIC && h->layout == MAP_LAYOUT && h->api_major == API_MAJOR && h->api_count <= API_COUNT
	       && (h->units == 1u || (h->units && !(h->units & 1u) && !(at & (MAP_SECTOR - 1u))))
	       && h->size >= sizeof *h && h->size <= h->units * MAP_UNIT
	       && (at + h->units * MAP_UNIT <= MAP_MODULES_END                 /* or the big run slot's (module/shelf.h) */
	           || (at == MAP_BIG && (h->flags & MOD_F_RUN) && h->units * MAP_UNIT <= MAP_BIG_LEN))
	       && h->def > at && h->def < at + h->size
	       && ram_ok(h) && h->data_load >= at && h->data_load <= at + h->size
		       && h->data_end - h->data_start <= at + h->size - h->data_load;
}

static void ram_init(const ModHead_t *h)
{
	const uint8_t *from = (const uint8_t *)(uintptr_t)h->data_load;
	uint8_t *p = (uint8_t *)(uintptr_t)h->data_start, *d = (uint8_t *)(uintptr_t)h->data_end;

	while (p < d)
		*p++ = *from++;
	for (d = (uint8_t *)(uintptr_t)h->bss_end; p < d; )
		*p++ = 0;
}

void MODULES_Init(void)
{
	s_n = 0;
	for (uint32_t a = MAP_MODULES; a < MAP_MODULES_END; a += MAP_UNIT) {
		const ModHead_t *h = (const ModHead_t *)(uintptr_t)a;
		if (!MODULES_Good(h))
			continue;
		/* A copy of an app of the shelf: MODULES_Reshelve finds it. Its units are still looked at: an app may have been
		 * written over part of an old copy, and the copy's header stays good. */
		if (h->flags & MOD_F_RUN)
			continue;
		add((const AppDef_t *)(uintptr_t)h->def, h, h->id, h->flags);
		if (!(h->flags & MOD_F_SHARED))
			ram_init(h);
		a += (h->units - 1u) * MAP_UNIT;
	}
}

void MODULES_Open(const AppDef_t *def)
{
	for (uint8_t i = 0; i < s_n; i++)
		if (s_app[i].def == def && s_app[i].head && (s_app[i].flags & MOD_F_SHARED)) {
#if BT_LE_ENABLE
			if (s_app[i].head->data_start == MAP_RES_RAM)
				BTLE_Reserve();              /* a resident app: that RAM leaves the Bluetooth heap */
#endif
			ram_init(s_app[i].head);
		}
}
#else
/* everything in one image (the Bluetooth edition inside JieLi's SDK) */
bool MODULES_Good(const ModHead_t *h) { (void)h; return false; }
void MODULES_Open(const AppDef_t *def) { (void)def; }

void MODULES_Init(void)
{
	s_n = 0;
#if APP_FM_ENABLE
	add(&APP_FM, 0, 0, 0);
#endif
#if APP_WEATHER_ENABLE
	add(&APP_WEATHER, 0, MOD_WEATHER, 0);
#endif
#if APP_HEARD_ENABLE
	add(&APP_HEARD, 0, MOD_HEARD, 0);
#endif
#if APP_SPECTRUM_ENABLE
	add(&APP_SPECTRUM, 0, MOD_SPECTRUM, 0);
#endif
#if APP_METER_ENABLE
	add(&APP_METER, 0, MOD_METER, 0);
#endif
#if APP_CHANNELS_ENABLE
	add(&APP_CHANNELS, 0, MOD_CHANNELS, 0);
#endif
#if APP_APRS_ENABLE
	add(&APP_APRS, 0, MOD_APRS, 0);
#endif
#if APP_SUBGHZ_ENABLE
	add(&APP_SUBGHZ, 0, MOD_SUBGHZ, 0);
#endif
#if APP_MORSE_ENABLE
	add(&APP_MORSE, 0, MOD_MORSE, 0);
#endif
#if APP_FCOPY_ENABLE
	add(&APP_FCOPY, 0, MOD_FCOPY, 0);
#endif
#if APP_SNAKE_ENABLE
	add(&APP_SNAKE, 0, MOD_SNAKE, 0);
#endif
#if APP_WATERFALL_ENABLE
	add(&APP_WATERFALL, 0, MOD_WATERFALL, 0);
#endif
#if APP_FREQLIST_ENABLE
	add(&APP_FREQLIST, 0, MOD_FREQLIST, 0);
#endif
#if APP_MARINE_ENABLE
	add(&APP_MARINE, 0, MOD_MARINE, 0);
#endif
#if APP_TIMER_ENABLE
	add(&APP_TIMER, 0, MOD_TIMER, 0);
#endif
#if APP_HAMREF_ENABLE
	add(&APP_HAMREF, 0, MOD_HAMREF, 0);
#endif
#if APP_TEXT_ENABLE
	add(&APP_TEXT, 0, MOD_TEXT, 0);
#endif
#if APP_BTSCAN_ENABLE
	add(&APP_BTSCAN, 0, MOD_BTSCAN, MOD_F_BT);
#endif
#if APP_BTBEACON_ENABLE
	add(&APP_BTBEACON, 0, MOD_BTBEACON, MOD_F_BT);
#endif
#if APP_FINDHUB_ENABLE
	add(&APP_FINDHUB, 0, MOD_FINDHUB, MOD_F_BT);
#endif
#if APP_BTSERIAL_ENABLE
	add(&APP_BTSERIAL, 0, MOD_BTSERIAL, MOD_F_BT);
#endif
#if APP_BTCHIRP_ENABLE
	add(&APP_BTCHIRP, 0, MOD_BTCHIRP, MOD_F_BT);
#endif
#if APP_BTINFO_ENABLE
	add(&APP_BTINFO, 0, MOD_BTINFO, MOD_F_BT);
#endif
#if APP_SYSINFO_ENABLE
	add(&APP_SYSINFO, 0, MOD_SYSINFO, MOD_F_HIDDEN);
#endif
}
#endif

/* the index of the i-th app shown under APPS (bt false) or BLUETOOTH */
static int nth(bool bt, int i)
{
	for (int k = 0; k < s_n; k++)
		if (!(s_app[k].flags & MOD_F_HIDDEN) && !!(s_app[k].flags & MOD_F_BT) == bt && i-- == 0)
			return k;
	return -1;
}

int MODULES_Count(bool bt)
{
	int n = 0;

	while (nth(bt, n) >= 0)
		n++;
	return n;
}

const AppDef_t *MODULES_At(bool bt, int i)
{
	int k = nth(bt, i);

	return k < 0 ? 0 : s_app[k].def;
}

const AppDef_t *MODULES_Find(uint8_t id)
{
	for (uint8_t i = 0; i < s_n; i++)
		if (s_app[i].id == id)     /* 0: FM RADIO (an app module since 1.0.22; the apps of the external flash are 30 and up) */
			return s_app[i].def;
	return 0;
}

uint8_t MODULES_Id(const AppDef_t *def)
{
	for (uint8_t i = 0; i < s_n; i++)
		if (s_app[i].def == def)
			return s_app[i].id;
	return 0;
}

const char *MODULES_Name(const ModHead_t *h)     /* the AppDef_t's first field */
{
	return (const char *)(uintptr_t)*(const uint32_t *)(uintptr_t)h->def;
}

const ModHead_t *MODULES_HeadOf(const AppDef_t *def)
{
	for (uint8_t i = 0; i < s_n; i++)
		if (s_app[i].def == def)
			return s_app[i].head;
	return 0;
}

/* The app declared APP_RF: the page builder writes "RF" into the header's modes area for an app that offers no modes
 * (web/lib/userapp.js); the core reads it here, and every RF grant asks this one predicate. */
bool MODULES_RfAllowed(const AppDef_t *def)
{
	for (uint8_t i = 0; i < s_n; i++)
		if (s_app[i].def == def) {
			const ModHead_t *h = s_app[i].head;
			return h && !(h->flags & MOD_F_MODE) && h->modes[0] == 'R' && h->modes[1] == 'F' && h->modes[2] == 0;
		}
	return false;
}

void MODULES_Drop(const ModHead_t *h)
{
	for (uint8_t i = 0; i < s_n; i++)
		if (h && s_app[i].head == h) {
			APP_BackgroundEnd();
			for (s_n--; i < s_n; i++)
				s_app[i] = s_app[i + 1u];
			return;
		}
}

const ModHead_t *MODULES_Head(int i)
{
	int n = 0;

	for (uint8_t k = 0; k < s_n; k++)
		if (s_app[k].head && !s_app[k].shelf && n++ == i)
			return s_app[k].head;
	return 0;
}

/* ------------------------------------------------------------------ the shelf's */
static void leave_slot(uint8_t i)
{
	APP_Evicted(s_app[i].def);
	s_app[i].def = (const AppDef_t *)(const void *)s_app[i].shelf;
	s_app[i].head = 0;
}

void MODULES_Evict(void)
{
	for (uint8_t i = 0; i < s_n; i++)
		if (s_app[i].shelf && s_app[i].head)
			leave_slot(i);
}

/* ---- the cache (1.0.19, module/shelf.h "Anywhere"): the main flash's modules area, but for the apps that live there, and the big
 * slot while no system patch needs it, in 4 KB sectors. An app of the shelf is copied in when opened and stays; the copies are
 * found again at power-on. A new one goes to the first free place from after the last one written (the writes go round the
 * cache: no sector wears first), else where it pushes out the fewest, longest unused. An app going on in the background stays.
 * Sean, 2026-12-03: "minimize flash wear as much as possible". */
#define C_MOD  ((MAP_MODULES_END - MAP_MODULES) / MAP_SECTOR)
#define C_ALL  (C_MOD + MAP_BIG_LEN / MAP_SECTOR)
static uint8_t  s_next;                  /* where the next copy goes from */
static uint32_t s_gen;                   /* the next copy's count */
static uint8_t  s_use;

static uint32_t c_addr(uint32_t c) { return c < C_MOD ? MAP_MODULES + c * MAP_SECTOR : MAP_BIG + (c - C_MOD) * MAP_SECTOR; }
static uint32_t c_end(uint32_t c) { return c < C_MOD ? C_MOD : C_ALL; }

static void match(void)                  /* the copies there are, for the apps of the shelf */
{
	uint32_t best = 0;

	for (uint32_t c = 0; c < C_ALL; c++) {
		const ModHead_t *h = (const ModHead_t *)(uintptr_t)c_addr(c);
		uint32_t gen;
		if (c >= C_MOD && !SHELF_StageFree())
			break;
		if (!(h->flags & MOD_F_RUN) || !MODULES_Good(h))
			continue;
		/* only a copy that is whole is skipped over: a newer one may lie in an overwritten one's place */
		for (uint8_t i = 0; i < s_n; i++)
			if (s_app[i].shelf && !s_app[i].head && s_app[i].id == h->id && SHELF_Stamped(s_app[i].shelf, c_addr(c), &gen)) {
				s_app[i].head = h;
				s_app[i].def = (const AppDef_t *)(uintptr_t)h->def;
				if (gen >= s_gen) {
					s_gen = gen + 1u;
					best = c + foot(h) / MAP_SECTOR;
				}
				c += foot(h) / MAP_SECTOR - 1u;
				break;
			}
	}
	s_next = (uint8_t)(best % C_ALL);
}

void MODULES_Reshelve(void)
{
	uint8_t n = 0;

	for (uint8_t i = 0; i < s_n; i++)
		if (!s_app[i].shelf)
			s_app[n++] = s_app[i];
	s_n = n;
	for (int k = 0; SHELF_App(k); k++) {
		const ShelfApp_t *x = SHELF_App(k);
		if (MODULES_Find(x->id) || s_n >= MODULES_MAX)   /* the main flash has it too: that one */
			continue;
		add((const AppDef_t *)(const void *)x, 0, x->id, x->flags);
		for (uint8_t i = 0; i < s_n; i++)
			if (s_app[i].def == (const AppDef_t *)(const void *)x)
				s_app[i].shelf = x;
	}
	match();
}

/* what sector c holds: 0xFF free, 0xFE kept (an app of the main flash, one in the background), else the index of a copy */
static uint8_t owner(uint32_t c, const AppDef_t *bg)
{
	uint32_t a = c_addr(c);

	if (c >= C_MOD && !SHELF_StageFree())
		return 0xFEu;
	for (uint8_t k = 0; k < s_n; k++) {
		const ModHead_t *h = s_app[k].head;
		uint32_t f = (uint32_t)(uintptr_t)h;
		if (h && f < a + MAP_SECTOR && a < f + foot(h))
			return !s_app[k].shelf || s_app[k].def == bg ? 0xFEu : k;
	}
	return 0xFFu;
}

/* where an app of n sectors goes: the sector, or -1. only: where it was linked (an app made before 1.0.19) */
static int place(uint32_t n, int only, const AppDef_t *bg)
{
	int best = -1;
	uint32_t cost = ~0u;

	for (uint32_t t = 0; t < C_ALL; t++) {
		uint32_t c = (s_next + t) % C_ALL, k, cc = 0, old = 0;
		if ((only >= 0 && c != (uint32_t)only) || c + n > c_end(c))
			continue;
		for (k = 0; k < n; k++) {
			uint8_t o = owner(c + k, bg);
			if (o == 0xFEu)
				break;
			if (o != 0xFFu) {            /* pushed out: fewest first, then the longest unused */
				cc += 0x100u;
				old = (uint8_t)(s_use - s_app[o].use) > old ? (uint8_t)(s_use - s_app[o].use) : old;
			}
		}
		if (k < n)
			continue;
		cc = cc ? cc + 0xFFu - old : 0u;
		if (cc < cost) {
			cost = cc;
			best = (int)c;
			if (!cc)
				break;
		}
	}
	return best;
}

const AppDef_t *MODULES_Ready(const AppDef_t *def, const char **why)
{
	*why = 0;
	for (uint8_t i = 0; i < s_n; i++)
		if (s_app[i].def == def && s_app[i].shelf) {
			const ShelfApp_t *a = s_app[i].shelf;
			const AppDef_t *bg = APP_BackgroundDef();
			uint32_t gen, n = (SHELF_Foot(a->size, SHELF_Relocs(a)) + MAP_SECTOR - 1u) / MAP_SECTOR;
			int c, only = -1;
			s_app[i].use = ++s_use;
			if (s_app[i].head) {             /* a copy: still good? (a system patch in the stage, a write over it) */
				uint32_t f = (uint32_t)(uintptr_t)s_app[i].head;
				if ((f < MAP_BIG || SHELF_StageFree()) && SHELF_Stamped(a, f, &gen))
					return def;
				leave_slot(i);
			}
			if (!SHELF_Relocs(a)) {          /* made for its run slot only */
				uint32_t r = SHELF_SlotOf(a);
				only = (int)(r < MAP_BIG ? (r - MAP_MODULES) / MAP_SECTOR : C_MOD + (r - MAP_BIG) / MAP_SECTOR);
			}
			if ((c = place(n, only, bg)) < 0) {
				*why = only >= 0 ? "APP TOO OLD" : "NO ROOM TO RUN";
				return 0;
			}
			for (uint32_t k = 0; k < n; k++) {
				uint8_t o = owner((uint32_t)c + k, bg);
				if (o < s_n)
					leave_slot(o);
			}
			if ((*why = SHELF_Load(a, c_addr((uint32_t)c), s_gen)) != 0)
				return 0;
			s_gen++;
			s_next = (uint8_t)(((uint32_t)c + n) % C_ALL);
			const ModHead_t *h = (const ModHead_t *)(uintptr_t)c_addr((uint32_t)c);
			if (!MODULES_Good(h) || !(h->flags & MOD_F_RUN)) {
				*why = "APP IS DAMAGED";
				return 0;
			}
			s_app[i].head = h;
			return s_app[i].def = (const AppDef_t *)(uintptr_t)h->def;
		}
	return def;
}

bool MODULES_Row(int i, ModRow_t *r)
{
	if (i < 0)
		return false;
	for (uint8_t k = 0; k < s_n; k++)
		if ((s_app[k].shelf || s_app[k].head) && i-- == 0) {
			const ShelfApp_t *x = s_app[k].shelf;
			r->def = s_app[k].def;
			r->name = s_app[k].def->name;
			r->id = s_app[k].id;
			r->flags = s_app[k].flags;
			r->ver = x ? x->ver : s_app[k].head->ver;
			r->size = x ? x->size : (uint16_t)s_app[k].head->size;
			r->shelf = x != 0;
			return true;
		}
	return false;
}

void MODULES_ModeNames(uint8_t id, char out[20])
{
	out[0] = 0;
	for (uint8_t k = 0; k < s_n; k++)
		if (s_app[k].id == id && (s_app[k].shelf || s_app[k].head)) {
			if (s_app[k].shelf)
				SHELF_ReadHead(s_app[k].shelf, (uint32_t)__builtin_offsetof(ModHead_t, modes), out, 20u);
			else
				for (unsigned i = 0; i < 20u; i++)
					out[i] = s_app[k].head->modes[i];
			break;
		}
	out[18] = out[19] = 0;
}

/* the module header's zero byte: the shortcut count in bits 0-2, MOD_ZERO_HOME; the flags of the row in *flags */
static uint8_t zero_of(uint8_t id, uint8_t *flags)
{
	uint8_t n = 0;

	for (uint8_t k = 0; k < s_n; k++)
		if (s_app[k].id == id && (s_app[k].shelf || s_app[k].head)) {
			*flags = s_app[k].flags;
			if (s_app[k].shelf)
				SHELF_ReadHead(s_app[k].shelf, (uint32_t)__builtin_offsetof(ModHead_t, zero), &n, 1u);
			else
				n = s_app[k].head->zero;
			break;
		}
	return n;
}

bool MODULES_Home(uint8_t id)
{
	uint8_t flags = 0, n = zero_of(id, &flags);

	return !(flags & MOD_F_MODE) && (n & MOD_ZERO_HOME);
}

unsigned MODULES_Shortcuts(uint8_t id, char out[20])
{
	uint8_t flags = 0, n = (uint8_t)(zero_of(id, &flags) & ~MOD_ZERO_HOME);

	if ((flags & MOD_F_MODE) || n > 4u)
		return 0;
	if (n)
		MODULES_ModeNames(id, out);
	return n;
}

bool MODULES_RowOf(const AppDef_t *def, ModRow_t *r)
{
	for (int i = 0; MODULES_Row(i, r); i++)
		if (r->def == def)
			return true;
	return false;
}
