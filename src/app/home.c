/* Open-UV5R-Mini: the home app. See app/home.h.
 * The record, 32 bytes at 0xA940 (after BATT CAL): 'H', the home app's id, up to HOME_SEEN ids already asked about,
 * the id of the app started at power-on (0: none), then 0x5A + the sum of what is before. */
#include "app/home.h"
#include "driver/extflash.h"
#include "module/loader.h"
#include "store/channels.h"
#include "store/settings.h"

#define AT        (STORE_LO + 10u * 32u)
#define HOME_SEEN 28u
#define BOOT_AT   (CHANNEL_SIZE - 2u)

static uint8_t s_rec[CHANNEL_SIZE];

static uint8_t sum_of(const uint8_t *r)
{
	uint8_t s = 0x5A;

	for (unsigned i = 0; i < CHANNEL_SIZE - 1u; i++)
		s = (uint8_t)(s + r[i]);
	return s;
}

static void clear(void)
{
	for (unsigned i = 0; i < CHANNEL_SIZE; i++)
		s_rec[i] = 0;
	s_rec[0] = 'H';
}

static void save(void)
{
	s_rec[CHANNEL_SIZE - 1u] = sum_of(s_rec);
#if SETTINGS_ENABLE_SAVE
	(void)STORE_Put(AT, s_rec);
#endif
}

void HOME_Load(void)
{
	EXTFLASH_Read(AT, s_rec, sizeof s_rec);
	if (s_rec[0] != 'H' || s_rec[CHANNEL_SIZE - 1u] != sum_of(s_rec))
		clear();
}

uint8_t HOME_Get(void) { return s_rec[0] == 'H' ? s_rec[1] : 0; }

uint8_t HOME_Boot(void) { return s_rec[0] == 'H' ? s_rec[BOOT_AT] : 0; }

void HOME_SetBoot(uint8_t id)
{
	if (s_rec[0] != 'H')
		clear();
	if (s_rec[BOOT_AT] != id) {
		s_rec[BOOT_AT] = id;
		save();
	}
}

void HOME_Set(uint8_t id)
{
	if (s_rec[0] != 'H')
		clear();
	if (s_rec[1] != id) {
		s_rec[1] = id;
		save();
	}
}

bool HOME_Asked(uint8_t id)
{
	for (unsigned i = 0; i < HOME_SEEN; i++)
		if (s_rec[2u + i] == id)
			return true;
	return false;
}

void HOME_MarkAsked(uint8_t id)
{
	if (s_rec[0] != 'H')
		clear();
	if (HOME_Asked(id))
		return;
	for (unsigned i = HOME_SEEN - 1u; i; i--)      /* the newest first; the oldest falls off */
		s_rec[2u + i] = s_rec[1u + i];
	s_rec[2] = id;
	save();
}

void HOME_Forget(void)
{
	uint8_t id = HOME_Get();

	for (unsigned i = 0; i < HOME_SEEN; i++)
		if (s_rec[2u + i] == id)
			s_rec[2u + i] = 0;
	HOME_Set(0);
}

/* the k-th app that can be one (1 on), 0: no such */
static bool row(int k, ModRow_t *r)
{
	for (int i = 0; MODULES_Row(i, r); i++)
		if (MODULES_Home(r->id) && !--k)
			return true;
	return false;
}

int HOME_Choices(void)
{
	ModRow_t r;
	int n = 1;

	for (int i = 0; MODULES_Row(i, &r); i++)
		n += MODULES_Home(r.id);
	return n;
}

uint8_t HOME_IdAt(int k)
{
	ModRow_t r;

	return k > 0 && row(k, &r) ? r.id : 0;
}

const char *HOME_NameAt(int k)
{
	ModRow_t r;

	return k > 0 && row(k, &r) ? r.name : "NORMAL";
}

int HOME_Index(void)
{
	for (int k = HOME_Choices() - 1; k > 0; k--)
		if (HOME_IdAt(k) == HOME_Get())
			return k;
	return 0;
}
