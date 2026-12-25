/* Open-UV5R-Mini: the feature tables and SYS_Feature. See module/feature.h. */
#include "module/feature.h"
#if INPUT_ENABLE
#include "app/input.h"
#endif
#include "app/appdata.h"
#include "app/io.h"
#include "app/launch.h"
#include "app/light.h"
#include "app/memory.h"
#include "app/rf.h"
#include "app/serial.h"
#include "app/zone.h"
#include "app/menu.h"
#include "app/monitor.h"
#include "app/remset.h"
#include "ui/theme.h"
#include "ui/userfont.h"

/* The rev of a table: the two bytes after its size (module/feature.h). Read as bytes, so no table is reached through
 * a type it is not. */
static uint16_t table_rev(const void *table)
{
	const uint8_t *b = table;
	return (uint16_t)(b[2] | (b[3] << 8));
}

#if INPUT_ENABLE
const InputFeature_t INPUT_FEATURE = {
	.size = sizeof(InputFeature_t),
	.rev = INPUT_FEATURE_REV,
	.down = INPUT_Down,
	.edges = INPUT_Edges,
	.claim = INPUT_Claim,
	.release = INPUT_Release,
};
#endif

/* The cable as a session for the open app (app/serial.c): always in the build, refused while programming or an
 * update has the link. */
static const SerialFeature_t SERIAL_FEATURE = {
	.size = sizeof(SerialFeature_t),
	.rev = SERIAL_FEATURE_REV,
	.claim = SERIAL_Claim,
	.read = SERIAL_Read,
	.write = SERIAL_Write,
	.release = SERIAL_Release,
};

/* The pins, the wire and the clock (app/io.c). Always in the build: the allow table decides what an app may have. */
static const IoFeature_t IO_FEATURE = {
	.size = sizeof(IoFeature_t),
	.rev = IO_FEATURE_REV,
	.pin_claim = IO_Claim,
	.pin_read = IO_Read,
	.pin_write = IO_Write,
	.pin_release = IO_Release,
	.analog_stream = IO_AnalogStream,
	.analog_read = IO_AnalogRead,
	.analog_stop = IO_AnalogStop,
};

static const PerfFeature_t PERF_FEATURE = {
	.size = sizeof(PerfFeature_t),
	.rev = PERF_FEATURE_REV,
	.set = PERF_Set,
	.level = PERF_Level,
};

/* Guarded RF for an APP_RF app (app/rf.c): every entry is refused unless the app's image declares it. */
static const RfFeature_t RF_FEATURE = {
	.size = sizeof(RfFeature_t),
	.rev = RF_FEATURE_REV,
	.request = RF_Request,
	.prepare = RF_Prepare,
	.key = RF_Key,
	.release = RF_Release,
	.session = RF_Session,
	.overlay = RF_Overlay,
	.sidetone = RF_Sidetone,
	.cancel = RF_Cancel,
	.why = RF_Why,
};

/* An app's own persistent record in the external flash (app/appdata.c): only an app of the shelf has them. */
static const StorageFeature_t STORE_FEATURE = {
	.size = sizeof(StorageFeature_t),
	.rev = APPDATA_FEATURE_REV,
	.load = APP_Load,
	.save = APP_Save,
	.capacity = APP_Capacity,
};

/* The flashlight, the LCD backlight and the two LEDs (app/light.c). Always in the build: the core resets them when
 * the app goes, so an app cannot leave the screen dark or an LED on. */
static const LightFeature_t LIGHT_FEATURE = {
	.size = sizeof(LightFeature_t),
	.rev = LIGHT_FEATURE_REV,
	.flashlight = LIGHT_Flashlight,
	.backlight = LIGHT_Backlight,
	.led = LIGHT_Led,
	.level = LIGHT_Level,
};

/* One app opens another (app/launch.c). */
static const LaunchFeature_t LAUNCH_FEATURE = {
	.size = sizeof(LaunchFeature_t),
	.rev = LAUNCH_FEATURE_REV,
	.open = LAUNCH_To,
	.read = LAUNCH_Read,
};

/* An app writes the memory channels (app/app.c). */
static const MemoryFeature_t MEMORY_FEATURE = {
	.size = sizeof(MemoryFeature_t),
	.rev = MEMORY_FEATURE_REV,
	.save = APP_MemorySave,
	.remove = APP_MemoryRemove,
};

/* Which zone each side is in, and setting the selected side's (app/app.c). */
static const ZoneFeature_t ZONE_FEATURE = {
	.size = sizeof(ZoneFeature_t),
	.rev = ZONE_FEATURE_REV,
	.get = APP_Zone,
	.set = APP_ZoneSet,
};

#if MON_ENABLE
/* The menu's settings and the main screen's scan (app/app.c). */
static const MenuFeature_t MENU_FEATURE = {
	.size = sizeof(MenuFeature_t),
	.rev = MENU_FEATURE_REV,
	.sections = SETLIST_Sections,
	.row = SETLIST_Row,
	.get = SETLIST_Get,
	.option = SETLIST_Option,
	.put = APP_MenuPut,
	.scan = APP_Scan,
	.scanning = APP_Scanning,
	.is_home = APP_IsHome,
	.keylock = APP_KeyLock,
	.monitor = APP_Monitor,
	.open = APP_MenuOpen,
	.dtmf = APP_Dtmf,
};
#endif

/* The screen's ten colors and the fonts (ui/theme.c, ui/userfont.c), which the system's screens draw with: the
 * channel name's, and the system font every string is drawn in. */
static const ThemeFeature_t THEME_FEATURE = {
	.size = sizeof(ThemeFeature_t),
	.rev = THEME_FEATURE_REV,
	.get = THEME_Get,
	.set = THEME_Set,
	.reset = THEME_Reset,
	.font_get = THEME_FontGet,
	.font_set = THEME_FontSet,
	.font_info = UFONT_SlotInfo,
	.sysfont_get = THEME_SysFontGet,
	.sysfont_set = THEME_SysFontSet,
};

static const struct {
	uint16_t    id;
	const void *table;
} FEATURES[] = {
#if INPUT_ENABLE
	{ SYS_FEATURE_INPUT, &INPUT_FEATURE },
#endif
	{ SYS_FEATURE_SERIAL, &SERIAL_FEATURE },
	{ SYS_FEATURE_IO, &IO_FEATURE },
	{ SYS_FEATURE_PERF, &PERF_FEATURE },
	{ SYS_FEATURE_RF, &RF_FEATURE },
	{ SYS_FEATURE_STORE, &STORE_FEATURE },
	{ SYS_FEATURE_LIGHT, &LIGHT_FEATURE },
	{ SYS_FEATURE_LAUNCH, &LAUNCH_FEATURE },
	{ SYS_FEATURE_MEMORY, &MEMORY_FEATURE },
	{ SYS_FEATURE_ZONE, &ZONE_FEATURE },
	{ SYS_FEATURE_THEME, &THEME_FEATURE },
#if MON_ENABLE
	{ SYS_FEATURE_MENU, &MENU_FEATURE },
#endif
#if !INPUT_ENABLE
	{ 0u, 0 },                            /* nothing more: SYS_Feature answers NULL for an id that is not here */
#endif
};

const void *SYS_Feature(uint16_t id, uint16_t min_rev)
{
	for (unsigned i = 0; i < sizeof FEATURES / sizeof FEATURES[0]; i++)
		if (FEATURES[i].table && FEATURES[i].id == id)
			return table_rev(FEATURES[i].table) >= min_rev ? FEATURES[i].table : 0;
	return 0;
}
