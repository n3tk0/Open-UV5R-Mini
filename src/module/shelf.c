/* Open-UV5R-Mini: the apps kept in the external flash. See module/shelf.h. */
#include "module/shelf.h"
#include "app/app.h"
#include "driver/extflash.h"
#include "driver/flash.h"
#include "driver/system.h"
#include "module/abi.h"          /* the layout of what an app sees (tools/mkapi.py) */
#include "module/loader.h"
#include "patch/patch.h"
#include "store/settings.h"

#if defined SPLIT_IMAGE && SETTINGS_ENABLE_SAVE
#define PAGE 256u
_Static_assert(sizeof(void *) != 4 || (sizeof(AppDef_t) == MOD_DEF_LEN && __builtin_offsetof(AppDef_t, ptt_stays) == MOD_DEF_PTT_STAYS),
               "AppDef_t changed");
/* The list, in two parts: the first 32 where there was room for them in RAM2, the rest in the main RAM (1.0.18: 64 apps;
 * neither has room for all of them) */
#define SHELF_LO 32
static ShelfApp_t s_lo[SHELF_LO] __attribute__((section(".ram2.shelf")));
static ShelfApp_t s_hi[SHELF_MAX - SHELF_LO];
static ShelfApp_t *app(uint32_t i) { return i < SHELF_LO ? &s_lo[i] : &s_hi[i - SHELF_LO]; }
static uint8_t    s_n;
static uint8_t    s_page[PAGE] __attribute__((aligned(4), section(".ram2.shelf")));
static const char MARK[16] = "UV5R-MINI APPS1";

static uint32_t at(uint32_t sector) { return EXTFLASH_APPS_LO + sector * MAP_SECTOR; }

void SHELF_ReadHead(const ShelfApp_t *a, uint32_t off, void *to, uint32_t n)
{
	EXTFLASH_Read(at(a->sector) + PAGE + off, to, n);
}

static bool same(const void *a, const void *b, uint32_t n)
{
	const uint8_t *p = a, *q = b;

	while (n--)
		if (*p++ != *q++)
			return false;
	return true;
}

static uint32_t head_check(const ShelfHead_t *h) { return PATCH_Crc32(0, (const uint8_t *)h, sizeof *h - 4u); }

static bool head_good(const ShelfHead_t *h)
{
	uint32_t n = (h->size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR;

	/* Before there were data sectors the image's own were all: both are good, so a shelf written before this one
	 * still reads (one that has data sectors needs this build to see it, and putting the app in again brings it). */
	return h->magic == SHELF_MAGIC && h->check == head_check(h) && h->size >= sizeof(ModHead_t) && h->size <= MAP_BIG_LEN
	       && (h->sectors == n || h->sectors == n + SHELF_DATA) && h->name[0] && !h->name[12];
}

static bool ours(void)
{
	if (EXTFLASH_ReadId() != EXTFLASH_ID)
		return false;
	EXTFLASH_Read(EXTFLASH_APPS_LO, s_page, sizeof MARK);
	return same(s_page, MARK, sizeof MARK);
}

static void note(const ShelfHead_t *h, uint32_t sector)
{
	ShelfApp_t *a = &(*app(s_n++));

	for (unsigned i = 0; i < sizeof a->text; i++)
		a->text[i] = h->name[i];
	a->name = a->text;
	a->id = h->id;
	a->flags = h->flags;
	a->sectors = h->sectors;
	a->crc = h->crc;
	a->ver = h->ver;
	a->size = (uint16_t)h->size;
	a->api_major = h->api_major;
	a->api_count = h->api_count;
	a->sector = (uint8_t)sector;
}

void SHELF_Init(void)
{
	s_n = 0;
	if (!ours())
		return;
	for (uint32_t s = 1; s <= SHELF_SECTORS && s_n < SHELF_MAX; s++) {
		const ShelfHead_t *h = (const ShelfHead_t *)(const void *)s_page;
		bool twice = false;

		EXTFLASH_Read(at(s), s_page, sizeof *h);
		if (!head_good(h) || s + h->sectors > SHELF_SECTORS + 1u)
			continue;
		for (unsigned i = 0; i < s_n; i++)   /* the power went while it was being replaced */
			twice = twice || (*app(i)).id == h->id;
		if (twice)                           /* its other sectors may be another app's by now */
			continue;
		note(h, s);
		s += h->sectors - 1u;
	}
}

const ShelfApp_t *SHELF_App(int i) { return i >= 0 && i < s_n ? &(*app(i)) : 0; }

/* the first place of so many free sectors; 0: none. The sectors of the app skip count as free (-1: none). */
static uint32_t room(uint32_t n, int skip)
{
	uint32_t from = 1;

	for (uint32_t s = 1; s <= SHELF_SECTORS; s++) {
		for (unsigned i = 0; i < s_n; i++)
			if ((*app(i)).id != skip && s >= (*app(i)).sector && s < (uint32_t)(*app(i)).sector + (*app(i)).sectors) {
				s = (*app(i)).sector + (*app(i)).sectors - 1u;
				from = s + 1u;
				break;
			}
		if (s + 1u >= from + n)
			return from;
	}
	return 0;
}

uint32_t SHELF_Free(void)
{
	uint32_t n = SHELF_SECTORS;

	for (unsigned i = 0; i < s_n; i++)
		n -= (*app(i)).sectors;
	return n;
}

uint32_t SHELF_Slot(uint32_t size) { return size > MAP_RUN_LEN ? MAP_BIG : MAP_RUN; }

bool SHELF_DataOf(const void *def, uint32_t *lo, uint32_t *hi, uint8_t *id)
{
	ModRow_t r;
	uint32_t img;

	if (!def || !lo || !hi || !id || !MODULES_RowOf(def, &r) || !r.shelf)
		return false;
	for (unsigned i = 0; i < s_n; i++)
		if ((*app(i)).id == r.id) {
			const ShelfApp_t *a = app(i);

			img = (a->size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR;
			if (a->sectors < img + SHELF_DATA)
				return false;    /* put there before there were data sectors: install it again */
			*lo = at(a->sector + img);
			*hi = at(a->sector + img + 1u);
			*id = r.id;       /* unique on the shelf (SHELF_Init skips a second head with it): the 5 s is keyed by it */
			return true;
		}
	return false;
}

/* where a module was linked for: the big slot when its AppDef_t is there */
static uint32_t slot_of(const ModHead_t *m, uint32_t size)
{
	return m->def >= MAP_BIG && m->def < MAP_BIG + MAP_BIG_LEN ? MAP_BIG : SHELF_Slot(size);
}

uint32_t SHELF_SlotOf(const ShelfApp_t *a) { return a->flags & MOD_F_BIG ? MAP_BIG : SHELF_Slot(a->size); }

/* its variables: in the RAM apps share, or in the RAM kept for a resident app (map.h), on a system that has that */
static bool ram_fits(const ModHead_t *h)
{
#if BT_LE_ENABLE
	if (h->data_start >= MAP_RES_RAM && h->bss_end <= MAP_RES_END)
		return true;
#endif
	return h->data_start >= MOD_RAM && h->bss_end <= MOD_RAM + MOD_RAM_SHARED;
}

static bool fits(const ModHead_t *h, uint32_t size)
{
	uint32_t r = slot_of(h, size);

	return size >= sizeof *h && size <= MAP_BIG_LEN && h->magic == MOD_MAGIC && h->layout == MAP_LAYOUT && h->size == size
	       && (h->flags & (MOD_F_RUN | MOD_F_SHARED)) == (MOD_F_RUN | MOD_F_SHARED) && !(h->def & 3u)
	       && h->def > r && h->def < r + size && r + size - h->def >= MOD_DEF_LEN
	       && h->data_end >= h->data_start && h->bss_end >= h->data_end
	       && ram_fits(h) && h->data_load >= r && h->data_load <= r + size
	       && h->data_end - h->data_start <= r + size - h->data_load;
}

bool SHELF_Fits(const uint8_t *image, uint32_t size) { return size >= sizeof(ModHead_t) && fits((const ModHead_t *)(const void *)image, size); }

/* The area is blank on the radios looked at; whatever is there on another one isn't ours to erase, unless the owner says
 * so on the radio (SHELF_Clear). */
static const char *claim(void)
{
	if (ours())
		return 0;
	for (uint32_t a = EXTFLASH_APPS_LO; a < EXTFLASH_APPS_HI; a += PAGE) {
		EXTFLASH_Read(a, s_page, PAGE);
		for (unsigned i = 0; i < PAGE; i++)
			if (s_page[i] != 0xFFu)
				return "memory in use";
		if (!(a & (MAP_SECTOR - 1u)))
			SYSTEM_WatchdogClear();
	}
	return EXTFLASH_Program(EXTFLASH_APPS_LO, (const uint8_t *)MARK, sizeof MARK) ? "memory write" : 0;
}

bool SHELF_Ours(void) { return ours(); }

uint32_t SHELF_Foreign(uint8_t map[SHELF_MAP])
{
	uint32_t n = 0;

	for (unsigned i = 0; i < SHELF_MAP; i++)
		map[i] = 0;
	for (uint32_t s = 0; s < SHELF_MAP * 8u; s++) {
		SYSTEM_WatchdogClear();
		for (uint32_t o = 0; o < MAP_SECTOR; o += PAGE) {
			bool blank = true;
			EXTFLASH_Read(at(s) + o, s_page, PAGE);
			for (unsigned i = 0; i < PAGE && blank; i++)
				blank = s_page[i] == 0xFFu;
			if (!blank) {
				map[s / 8u] |= (uint8_t)(0x80u >> (s % 8u));
				n++;
				break;
			}
		}
	}
	return n;
}

/* A chip that ignores address bit 20 (1 MB, or another kind) shows its first megabyte here again: the channels, the
 * settings and the calibration at 0xF000. The ID check comes first; this is the second guard. Each sector found in use is
 * compared with the one 1 MB below: when every one of them is the same, the area is that megabyte, and nothing is erased. */
static bool mirrored(const uint8_t map[SHELF_MAP])
{
	uint8_t lo[16], hi[16];
	uint32_t n = 0, same_n = 0;

	for (uint32_t s = 0; s < SHELF_MAP * 8u; s++) {
		bool eq = true;
		if (!(map[s / 8u] & (0x80u >> (s % 8u))))
			continue;
		SYSTEM_WatchdogClear();
		for (uint32_t o = 0; o < PAGE && eq; o += sizeof lo) {
			EXTFLASH_Read(at(s) + o - EXTFLASH_APPS_LO, lo, sizeof lo);
			EXTFLASH_Read(at(s) + o, hi, sizeof hi);
			eq = same(lo, hi, sizeof lo);
		}
		n++;
		same_n += eq;
	}
	return n && same_n == n;
}

const char *SHELF_Clear(uint32_t expect)
{
	uint8_t map[SHELF_MAP];
	uint32_t n;

	if (EXTFLASH_ReadId() != EXTFLASH_ID)
		return "no memory";
	if (ours())
		return "the area is ours";       /* apps go one at a time (SHELF_Remove) */
	n = SHELF_Foreign(map);
	if (n != expect)
		return "changed: look again";    /* not what the owner was shown */
	if (mirrored(map))
		return "memory wraps";
	for (uint32_t s = 0; s < SHELF_MAP * 8u; s++) {
		SYSTEM_WatchdogClear();
		if ((map[s / 8u] & (0x80u >> (s % 8u))) && EXTFLASH_Erase4K(at(s)))
			return "memory erase";
	}
	return claim();                      /* blank now: the mark goes in last, so a cut leaves it to do again */
}

static const char *take_out(uint8_t id)
{
	for (unsigned i = 0; i < s_n; i++)
		if ((*app(i)).id == id) {
			uint32_t img = ((*app(i)).size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR;

			if ((*app(i)).sectors >= img + SHELF_DATA) {   /* its own bytes go with it */
				if (EXTFLASH_Erase4K(at((*app(i)).sector + img)) || EXTFLASH_Erase4K(at((*app(i)).sector + img + 1u)))
					return "memory erase";
			}
			if (EXTFLASH_Erase4K(at((*app(i)).sector)))
				return "memory erase";
			for (s_n--; i < s_n; i++) {
				(*app(i)) = (*app(i + 1u));
				(*app(i)).name = (*app(i)).text;
			}
			return 0;
		}
	return "no app there";
}

/* Other heads of an app, left by a power cut while it was being replaced: only the head goes, the sectors behind it
 * are free. Else one comes back once the app is removed, or hides the new one at the next start. */
static void drop_heads(uint8_t id)
{
	for (uint32_t s = 1; s <= SHELF_SECTORS; s++) {
		const ShelfHead_t *h = (const ShelfHead_t *)(const void *)s_page;
		bool listed = false;

		for (unsigned i = 0; i < s_n; i++)
			listed = listed || (s >= (*app(i)).sector && s < (uint32_t)(*app(i)).sector + (*app(i)).sectors);
		if (listed)
			continue;
		SYSTEM_WatchdogClear();
		EXTFLASH_Read(at(s), s_page, sizeof *h);
		if (head_good(h) && h->id == id)
			(void)EXTFLASH_Erase4K(at(s));
	}
}

/* The entry an update of h keeps the data of: the same number and name, with data sectors. 0: none. */
static const ShelfApp_t *data_of(const ShelfHead_t *h)
{
	for (unsigned i = 0; i < s_n; i++) {
		const ShelfApp_t *a = app(i);
		if (a->id == h->id && same(a->text, h->name, sizeof a->text)
		    && a->sectors >= (a->size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR + SHELF_DATA)
			return a;
	}
	return 0;
}

/* The app's data sectors, from sector from to sector to. They may overlap (the new image on the old one's place): the
 * order is memmove's. */
static const char *data_move(uint32_t from, uint32_t to)
{
	if (from == to)
		return 0;
	for (uint32_t k = 0; k < SHELF_DATA; k++) {
		uint32_t j = to > from ? SHELF_DATA - 1u - k : k;

		if (EXTFLASH_Erase4K(at(to + j)))
			return "memory erase";
		for (uint32_t o = 0; o < MAP_SECTOR; o += PAGE) {
			SYSTEM_WatchdogClear();
			EXTFLASH_Read(at(from + j) + o, s_page, PAGE);
			if (EXTFLASH_Program(at(to + j) + o, s_page, PAGE))
				return "memory write";
		}
	}
	return 0;
}

const char *SHELF_Remove(uint8_t id)
{
	const char *why;

	MODULES_Evict();
	why = take_out(id);
	if (!why)
		drop_heads(id);
	MODULES_Reshelve();
	return why;
}

/* the app's name, 1 to 12 characters, into h; the image in RAM, or (image 0) in the external flash at sector s */
static uint32_t s_from;

static void bytes(const uint8_t *image, uint32_t o, uint8_t *b, uint32_t n)
{
	if (image)
		while (n--)
			*b++ = image[o++];
	else
		EXTFLASH_Read(at(s_from) + PAGE + o, b, n);
}

static bool name_of(const uint8_t *image, const ModHead_t *m, uint32_t size, ShelfHead_t *h)
{
	uint32_t r = slot_of(m, size), p;
	uint8_t w[4], t[13];

	bytes(image, m->def - r, w, 4);
	p = ((uint32_t)w[0] | (uint32_t)w[1] << 8 | (uint32_t)w[2] << 16 | (uint32_t)w[3] << 24) - r;
	if (p >= size)
		return false;
	bytes(image, p, t, size - p < 13u ? size - p : 13u);
	for (unsigned i = 0; i < 13u && size - p > i; i++) {
		char c = (char)t[i];
		if (!c)
			return i > 0;
		if (i == 12u || c < ' ' || c > '~')
			break;
		h->name[i] = c;
	}
	return false;
}

/* its head, from the module's (image: as name_of) */
static const char *head_of(const uint8_t *image, const ModHead_t *m, uint32_t size, uint32_t crc, ShelfHead_t *h)
{
	uint8_t stays;

	*h = (ShelfHead_t){ .magic = SHELF_MAGIC, .size = size, .crc = crc, .id = m->id, .flags = m->flags,
	                    .sectors = (uint8_t)((size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR + SHELF_DATA), .ver = m->ver,
	                    .layout = (uint16_t)m->layout, .api_major = m->api_major, .api_count = m->api_count };
	if (!name_of(image, m, size, h))
		return "name";
	bytes(image, m->def - slot_of(m, size) + MOD_DEF_PTT_STAYS, &stays, 1);
	if (stays)
		h->flags |= MOD_F_CALL;
	if (slot_of(m, size) == MAP_BIG)
		h->flags |= MOD_F_BIG;
	h->check = head_check(h);
	return 0;
}

static const char *put(const uint8_t *image, uint32_t size, uint32_t crc)
{
	const ModHead_t *m = (const ModHead_t *)(const void *)image;
	uint32_t n = (size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR + SHELF_DATA, s;
	ShelfHead_t h;
	const char *why;
	const ShelfApp_t *old;
	uint32_t data = 0;                   /* where the old data is; 0: none to keep */
	bool there = false, reuse = false;

	if (EXTFLASH_ReadId() != EXTFLASH_ID)
		return "no memory";
	if ((why = head_of(image, m, size, crc, &h)) != 0)
		return why;
	if ((why = claim()) != 0)
		return why;
	for (unsigned i = 0; i < s_n; i++)
		there = there || (*app(i)).id == h.id;
	if (!there && s_n >= SHELF_MAX)
		return "too many apps";
	s = s_n < SHELF_MAX ? room(n, -1) : 0;
	if (!s && there) {                   /* over the old one, if there is a place then: asked before anything goes */
		s = room(n, h.id);
		reuse = true;
	}
	if (!s)
		return "no room";
	if ((old = data_of(&h)) != 0)
		data = (uint32_t)old->sector + (old->size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR;
	if (reuse) {                         /* the old head goes first: its image is about to be written over */
		for (unsigned i = 0; i < s_n; i++)
			if ((*app(i)).id == h.id) {
				if (EXTFLASH_Erase4K(at((*app(i)).sector)))
					return "memory erase";
				for (s_n--; i < s_n; i++) {
					(*app(i)) = (*app(i + 1u));
					(*app(i)).name = (*app(i)).text;
				}
				break;
			}
		there = false;
	}
	if (data && (why = data_move(data, s + n - SHELF_DATA)) != 0)   /* before the image can cover it */
		return why;
	for (uint32_t i = 0; i < (data ? n - SHELF_DATA : n); i++) {
		SYSTEM_WatchdogClear();
		if (EXTFLASH_Erase4K(at(s + i)))
			return "memory erase";
	}
	for (uint32_t o = 0; o < size; o += PAGE) {
		SYSTEM_WatchdogClear();
		if (EXTFLASH_Program(at(s) + PAGE + o, image + o, size - o < PAGE ? size - o : PAGE))
			return "memory write";
	}
	if (EXTFLASH_Program(at(s), (const uint8_t *)&h, sizeof h))
		return "memory write";
	if (there && (why = take_out(h.id)) != 0)
		return why;
	note(&h, s);
	drop_heads(h.id);
	return 0;
}

const char *SHELF_Put(const uint8_t *image, uint32_t size, uint32_t crc)
{
	const char *why;

	MODULES_Evict();
	why = put(image, size, crc);
	MODULES_Reshelve();
	return why;
}

/* ------------------------------------------------------------------ one bigger than the RAM, a page at a time */
static uint32_t s_big;                   /* its size while it comes; s_from: its first sector */

const char *SHELF_Begin(uint32_t size)
{
	uint32_t n = (size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR + SHELF_DATA;
	const char *why;

	s_big = 0;
	if (size < sizeof(ModHead_t) || size > MAP_BIG_LEN)
		return "no room";
	if (EXTFLASH_ReadId() != EXTFLASH_ID)
		return "no memory";
	if ((why = claim()) != 0)
		return why;
	if ((s_from = room(n, -1)) == 0)         /* beside the one it replaces, if any: that goes only once this is whole */
		return "no room";
	for (uint32_t i = 0; i < n; i++) {
		SYSTEM_WatchdogClear();
		if (EXTFLASH_Erase4K(at(s_from + i)))
			return "memory erase";
	}
	s_big = size;
	return 0;
}

const char *SHELF_Page(uint32_t off, const uint8_t *p, uint32_t n)
{
	if (!s_big || (off & (PAGE - 1u)) || !n || n > PAGE || off + n > s_big)
		return "not in order";
	SYSTEM_WatchdogClear();
	return EXTFLASH_Program(at(s_from) + PAGE + off, p, n) ? "memory write" : 0;
}

static const char *end(uint32_t crc, bool (*ok)(const ModHead_t *h))
{
	ModHead_t m;
	ShelfHead_t h;
	uint32_t size = s_big, c = 0;
	const char *why;
	const ShelfApp_t *old;
	bool there = false;

	for (uint32_t o = 0; o < size; o += PAGE) {   /* as it is there, not as it came */
		uint32_t n = size - o < PAGE ? size - o : PAGE;
		EXTFLASH_Read(at(s_from) + PAGE + o, s_page, n);
		c = PATCH_Crc32(c, s_page, n);
		SYSTEM_WatchdogClear();
	}
	if (c != crc)
		return "crc";
	EXTFLASH_Read(at(s_from) + PAGE, (uint8_t *)&m, sizeof m);
	if (!fits(&m, size) || slot_of(&m, size) != MAP_BIG || !ok(&m))
		return "not for this system";
	if ((why = head_of(0, &m, size, crc, &h)) != 0)
		return why;
	for (unsigned i = 0; i < s_n; i++)
		there = there || (*app(i)).id == h.id;
	if (!there && s_n >= SHELF_MAX)
		return "too many apps";
	if ((old = data_of(&h)) != 0
	    && (why = data_move((uint32_t)old->sector + (old->size + PAGE + MAP_SECTOR - 1u) / MAP_SECTOR,
	                        s_from + h.sectors - SHELF_DATA)) != 0)
		return why;
	if (EXTFLASH_Program(at(s_from), (const uint8_t *)&h, sizeof h))
		return "memory write";
	if (there && (why = take_out(h.id)) != 0)
		return why;
	note(&h, s_from);
	drop_heads(h.id);
	return 0;
}

const char *SHELF_End(uint32_t crc, bool (*ok)(const ModHead_t *h))
{
	const char *why;

	if (!s_big)
		return "not in order";
	MODULES_Evict();
	why = end(crc, ok);
	MODULES_Reshelve();
	s_big = 0;
	return why;
}

/* ------------------------------------------------------------------ into a run slot */
static int rd(uint32_t a, uint8_t *b, uint32_t n) { return FLASH_Read(a, b, n) != FLASH_OK; }

/* ---- its addresses, for where it lands (module/shelf.h "Anywhere"). The image's list: after its code and data, h->relocs
 * words, each the offset of a place (low 24 bits) and its kind (high 8): SHELF_R_* */
static struct { const ShelfApp_t *a; uint32_t base, at, list, n, i; int32_t delta; } s_rel;

static uint32_t rel(uint32_t i)          /* the list's i-th */
{
	uint32_t w;

	EXTFLASH_Read(at(s_rel.a->sector) + PAGE + s_rel.list + 4u * i, (uint8_t *)&w, 4);
	return w;
}

/* the place's 6 bytes (fewer at the image's end), changed for where it lands; false: not one we know */
static bool fix(uint32_t w, uint8_t v[6])
{
	uint32_t o = w & 0xFFFFFFu, k = w >> 24, n = s_rel.a->size - o < 6u ? s_rel.a->size - o : 6u, x;
	int32_t d = s_rel.delta;

	EXTFLASH_Read(at(s_rel.a->sector) + PAGE + o, v, n);
#define H(i) ((uint32_t)v[2 * (i)] | (uint32_t)v[2 * (i) + 1] << 8)
#define SETH(i, y) (v[2 * (i)] = (uint8_t)(y), v[2 * (i) + 1] = (uint8_t)((y) >> 8))
	switch (k) {
	case SHELF_R_ABS32:                  /* a word with an address of its own */
		x = (H(0) | H(1) << 16) + (uint32_t)d;
		SETH(0, x);
		SETH(1, x >> 16);
		return true;
	case SHELF_R_MOV32:                  /* r = address: low half in w1, high in w2 */
		x = (H(1) | H(2) << 16) + (uint32_t)d;
		SETH(1, x);
		SETH(2, x >> 16);
		return true;
	case SHELF_R_CALL:                   /* call.l / goto.l out of it: 22 bits of half-words, in w0's low 6 and w1 */
		x = ((H(0) & 0x3Fu) << 16 | H(1)) - (uint32_t)(d / 2);
		SETH(0, (H(0) & ~0x3Fu) | (x >> 16 & 0x3Fu));
		SETH(1, x);
		return true;
	case SHELF_R_XCALL:                  /* call.xl / gotoss.xl out of it: 31 bits, w1's 15..1 low, w2 high */
		x = ((H(1) >> 1) | H(2) << 15) - (uint32_t)(d / 2);
		SETH(1, (H(1) & 1u) | (x & 0x7FFFu) << 1);
		SETH(2, x >> 15);
		return true;
	}
#undef H
#undef SETH
	return false;
}

/* the places in this page of the image (o, n bytes in s_page) */
static bool patch(uint32_t o, uint32_t n)
{
	uint8_t v[6];

	if (o < s_rel.at)                    /* the header's page comes last: from the start again */
		s_rel.i = 0;
	s_rel.at = o;
	while (s_rel.i < s_rel.n && (rel(s_rel.i) & 0xFFFFFFu) + 6u <= o)
		s_rel.i++;
	for (uint32_t i = s_rel.i; i < s_rel.n; i++) {
		uint32_t w = rel(i), p = w & 0xFFFFFFu;
		if (p >= o + n)
			break;
		if (!fix(w, v))
			return false;
		for (uint32_t k = 0; k < 6u; k++)
			if (p + k >= o && p + k < o + n)
				s_page[p + k - o] = v[k];
	}
	return true;
}

/* One page of a run slot (r): from the shelf, its addresses changed for r, checked. */
static bool copy(const ShelfApp_t *a, uint32_t o, uint32_t r)
{
	uint8_t back[PAGE] __attribute__((aligned(4)));
	uint32_t n = a->size - o < PAGE ? a->size - o : PAGE, fl = MAP_FL(r) + o;

	EXTFLASH_Read(at(a->sector) + PAGE + o, s_page, n);
	if (s_rel.delta && !patch(o, n))
		return false;
	for (; n < PAGE; n++)
		s_page[n] = 0xFF;
	PATCH_Crypt(fl, s_page, PAGE);
	SYSTEM_WatchdogClear();
	return FLASH_Program(fl, s_page, PAGE) == FLASH_OK && FLASH_Read(fl, back, PAGE) == FLASH_OK && same(back, s_page, PAGE);
}

uint32_t SHELF_Relocs(const ShelfApp_t *a)
{
	ModHead_t h;

	SHELF_ReadHead(a, 0, &h, sizeof h);
	return h.relocs * 4u <= h.size ? h.relocs : 0u;
}

/* the stamp: the 32 bytes after the copy's last page (copy pads each page, and the cipher goes by 32 bytes) */
#define STAMP_AT(size) (((size) + PAGE - 1u) & ~(PAGE - 1u))
uint32_t SHELF_Foot(uint32_t size, uint32_t relocs) { return relocs ? STAMP_AT(size) + 32u : size; }   /* one without: no stamp */

bool SHELF_StageFree(void) { return true; }   /* the patch waits in the external flash */

bool SHELF_Stamped(const ShelfApp_t *a, uint32_t r, uint32_t *gen)
{
	const ShelfStamp_t *t = (const ShelfStamp_t *)(uintptr_t)(r + STAMP_AT(a->size));

	if (!SHELF_Relocs(a)) {              /* made for one place: there, as it is */
		*gen = 0;
		return r == SHELF_SlotOf(a) && PATCH_Crc32(0, (const uint8_t *)(uintptr_t)r, a->size) == a->crc;
	}
	if (t->magic != SHELF_STAMP || t->crc != a->crc || PATCH_Crc32(0, (const uint8_t *)(uintptr_t)r, a->size) != t->here)
		return false;
	*gen = t->gen;
	return true;
}

const char *SHELF_Load(const ShelfApp_t *a, uint32_t r, uint32_t gen)
{
	static const PATCH_Port PORT = { .read = rd };
	ShelfStamp_t t = { SHELF_STAMP, a->crc, 0, gen };
	uint32_t crc = 0, foot = SHELF_Foot(a->size, SHELF_Relocs(a)), len = (foot + MAP_SECTOR - 1u) & ~(MAP_SECTOR - 1u), s = STAMP_AT(a->size);

	if (a->api_major != API_MAJOR || a->api_count > API_COUNT)
		return "UPDATE THE SYSTEM";
	for (uint32_t o = 0; o < a->size; o += PAGE) {
		uint32_t n = a->size - o < PAGE ? a->size - o : PAGE;
		EXTFLASH_Read(at(a->sector) + PAGE + o, s_page, n);
		crc = PATCH_Crc32(crc, s_page, n);
	}
	if (crc != a->crc)
		return "APP IS DAMAGED";
	if (PATCH_MapWrong(&PORT))
		return "FLASH MAP";
	s_rel.a = a;
	{
		ModHead_t h;

		SHELF_ReadHead(a, 0, &h, sizeof h);
		s_rel.base = SHELF_SlotOf(a);
		if (h.layout == 3u)
			s_rel.base = s_rel.base == MAP_BIG ? MAP3_BIG : MAP3_RUN;
	}
	s_rel.delta = (int32_t)(r - s_rel.base);
	s_rel.n = SHELF_Relocs(a);
	s_rel.list = a->size - 4u * s_rel.n;
	if (s_rel.delta && !s_rel.n)
		return "APP TOO OLD";            /* made for one place only (before 1.0.19): rebuild it */
	for (unsigned k = 0; k < 3u; k++) {
		bool ok = true;
		s_rel.i = s_rel.at = 0;
		for (uint32_t o = 0; ok && o < len; o += MAP_SECTOR) {
			SYSTEM_WatchdogClear();
			ok = FLASH_Erase4K(MAP_FL(r) + o) == FLASH_OK;
		}
		for (uint32_t o = PAGE; ok && o < a->size; o += PAGE)
			ok = copy(a, o, r);
		ok = ok && copy(a, 0, r);        /* the header last */
		FLASH_DropCache(r, len);
		if (ok && s_rel.n) {             /* then the stamp: which app, how it should read */
			uint8_t back[32];
			t.here = PATCH_Crc32(0, (const uint8_t *)(uintptr_t)r, a->size);
			for (unsigned i = 0; i < 32u; i++)
				s_page[i] = i < sizeof t ? ((const uint8_t *)&t)[i] : 0xFFu;
			PATCH_Crypt(MAP_FL(r) + s, s_page, 32);
			ok = FLASH_Program(MAP_FL(r) + s, s_page, 32) == FLASH_OK && FLASH_Read(MAP_FL(r) + s, back, 32) == FLASH_OK
			     && same(back, s_page, 32);
			FLASH_DropCache(r, len);
		}
		if (ok && SHELF_Stamped(a, r, &gen))
			return 0;
		FLASH_Unprotect();
	}
	return "FLASH WRITE";
}
#else
void              SHELF_Init(void) {}
const ShelfApp_t *SHELF_App(int i) { (void)i; return 0; }
uint32_t          SHELF_Free(void) { return 0; }
bool              SHELF_DataOf(const void *def, uint32_t *lo, uint32_t *hi, uint8_t *id) { (void)def; (void)lo; (void)hi; (void)id; return false; }
bool              SHELF_Fits(const uint8_t *image, uint32_t size) { (void)image; (void)size; return false; }
uint32_t          SHELF_Slot(uint32_t size) { (void)size; return MAP_RUN; }
uint32_t          SHELF_SlotOf(const ShelfApp_t *a) { (void)a; return MAP_RUN; }
const char       *SHELF_Begin(uint32_t size) { (void)size; return "not in this build"; }
const char       *SHELF_Page(uint32_t off, const uint8_t *p, uint32_t n) { (void)off; (void)p; (void)n; return "not in this build"; }
const char       *SHELF_End(uint32_t crc, bool (*ok)(const ModHead_t *h)) { (void)crc; (void)ok; return "not in this build"; }
const char       *SHELF_Put(const uint8_t *image, uint32_t size, uint32_t crc) { (void)image; (void)size; (void)crc; return "not in this build"; }
const char       *SHELF_Remove(uint8_t id) { (void)id; return "not in this build"; }
bool              SHELF_Ours(void) { return false; }
uint32_t          SHELF_Foreign(uint8_t map[SHELF_MAP]) { for (unsigned i = 0; i < SHELF_MAP; i++) map[i] = 0; return 0; }
const char       *SHELF_Clear(uint32_t expect) { (void)expect; return "not in this build"; }
const char       *SHELF_Load(const ShelfApp_t *a, uint32_t r, uint32_t gen) { (void)a; (void)r; (void)gen; return "NOT IN THIS BUILD"; }
uint32_t          SHELF_Relocs(const ShelfApp_t *a) { (void)a; return 0; }
uint32_t          SHELF_Foot(uint32_t size, uint32_t relocs) { (void)relocs; return size; }
bool              SHELF_StageFree(void) { return false; }
bool              SHELF_Stamped(const ShelfApp_t *a, uint32_t r, uint32_t *gen) { (void)a; (void)r; (void)gen; return false; }
#endif
