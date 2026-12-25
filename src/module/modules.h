/* made by tools/mkapi.py from modules.def: do not edit */
#ifndef MODULE_MODULES_H
#define MODULE_MODULES_H

#define API_MAJOR 1u
#define API_COUNT 216u
enum {
	MOD_WEATHER = 1,
	MOD_HEARD = 2,
	MOD_FMRADIO = 0,
	MOD_SYSINFO = 18,
	MOD_TASKS = 40,
};
#define MOD_RAM        0x0002A900u   /* the modules' RAM: the shared area, then each one's own */
#define MOD_RAM_SHARED 0x600u
#define MOD_RAM_END    0x0002BDC0u

#endif
