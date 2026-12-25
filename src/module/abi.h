/* made by tools/mkapi.py from modules.def: do not edit */
/* What an app sees of the system's memory. A field added, moved or resized breaks every app built against
 * the old layout, so the build stops here instead (tools/mkapi.py, docs/MAKE-APPS.md). The numbers are
 * pi32v2 ones: the check is for the modules' own compiler and for a 32-bit host build (tests/abi_host.py). */
#ifndef MODULE_ABI_H
#define MODULE_ABI_H

#include <stddef.h>
#include <stdint.h>
#include "app/appdata.h"
#include "app/apps.h"
#include "app/input.h"
#include "app/io.h"
#include "app/launch.h"
#include "app/light.h"
#include "app/memory.h"
#include "app/menu.h"
#include "app/rf.h"
#include "app/serial.h"
#include "app/zone.h"
#include "bt/bt.h"
#include "module/loader.h"
#include "module/map.h"
#include "platform/jl_sdk/bt_le.h"
#include "radio/radio.h"
#include "store/channels.h"
#include "ui/textentry.h"
#include "ui/theme.h"

/* a struct an app is given: the size and every field's place, on a radio */
_Static_assert(sizeof(void *) != 4 || (sizeof(Vfo_t) == 28 && offsetof(Vfo_t, freq) == 0 && offsetof(Vfo_t, step) == 4 && offsetof(Vfo_t, squelch) == 5 && offsetof(Vfo_t, volume) == 6 && offsetof(Vfo_t, narrow) == 7 && offsetof(Vfo_t, mod) == 8 && offsetof(Vfo_t, rx_tone) == 12 && offsetof(Vfo_t, tx_tone) == 14 && offsetof(Vfo_t, power) == 16 && offsetof(Vfo_t, tx_freq) == 20 && offsetof(Vfo_t, rx_only) == 24 && offsetof(Vfo_t, ptt_id) == 25 && offsetof(Vfo_t, wfm) == 26),
               "Vfo_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(Channel_t) == 36 && offsetof(Channel_t, rx) == 0 && offsetof(Channel_t, tx) == 4 && offsetof(Channel_t, rx_tone) == 8 && offsetof(Channel_t, tx_tone) == 10 && offsetof(Channel_t, low_power) == 12 && offsetof(Channel_t, narrow) == 13 && offsetof(Channel_t, scan) == 14 && offsetof(Channel_t, ptt_id) == 15 && offsetof(Channel_t, has_ext) == 16 && offsetof(Channel_t, mode) == 17 && offsetof(Channel_t, mod) == 18 && offsetof(Channel_t, step) == 19 && offsetof(Channel_t, squelch) == 20 && offsetof(Channel_t, name) == 21 && offsetof(Channel_t, mode_idx) == 34),
               "Channel_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(BtLeStats_t) == 136 && offsetof(BtLeStats_t, step) == 0 && offsetof(BtLeStats_t, last_event) == 1 && offsetof(BtLeStats_t, last_sub) == 2 && offsetof(BtLeStats_t, starts) == 4 && offsetof(BtLeStats_t, events) == 8 && offsetof(BtLeStats_t, msgs) == 12 && offsetof(BtLeStats_t, msgs_other) == 16 && offsetof(BtLeStats_t, conns) == 20 && offsetof(BtLeStats_t, acl_in) == 24 && offsetof(BtLeStats_t, acl_out) == 28 && offsetof(BtLeStats_t, acl_dropped) == 32 && offsetof(BtLeStats_t, log_n) == 36 && offsetof(BtLeStats_t, log) == 40),
               "BtLeStats_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(ModHead_t) == 64 && offsetof(ModHead_t, magic) == 0 && offsetof(ModHead_t, api_major) == 4 && offsetof(ModHead_t, api_count) == 6 && offsetof(ModHead_t, def) == 8 && offsetof(ModHead_t, size) == 12 && offsetof(ModHead_t, data_load) == 16 && offsetof(ModHead_t, data_start) == 20 && offsetof(ModHead_t, data_end) == 24 && offsetof(ModHead_t, bss_end) == 28 && offsetof(ModHead_t, id) == 32 && offsetof(ModHead_t, flags) == 33 && offsetof(ModHead_t, units) == 34 && offsetof(ModHead_t, zero) == 35 && offsetof(ModHead_t, layout) == 36 && offsetof(ModHead_t, ver) == 40 && offsetof(ModHead_t, relocs) == 42 && offsetof(ModHead_t, modes) == 44),
               "ModHead_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(Reception_t) == 16 && offsetof(Reception_t, freq) == 0 && offsetof(Reception_t, end) == 4 && offsetof(Reception_t, len_ms) == 8 && offsetof(Reception_t, ch) == 12 && offsetof(Reception_t, side) == 14),
               "Reception_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(AppTimer_t) == 16 && offsetof(AppTimer_t, from) == 0 && offsetof(AppTimer_t, sum) == 4 && offsetof(AppTimer_t, total) == 8 && offsetof(AppTimer_t, on) == 12 && offsetof(AppTimer_t, again) == 13),
               "AppTimer_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(AppDef_t) == 32 && offsetof(AppDef_t, name) == 0 && offsetof(AppDef_t, enter) == 4 && offsetof(AppDef_t, key) == 8 && offsetof(AppDef_t, tick) == 12 && offsetof(AppDef_t, leave) == 16 && offsetof(AppDef_t, ptt_tunes) == 20 && offsetof(AppDef_t, ptt_stays) == 21 && offsetof(AppDef_t, help) == 24 && offsetof(AppDef_t, busy) == 28),
               "AppDef_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(InputFeature_t) == 20 && offsetof(InputFeature_t, size) == 0 && offsetof(InputFeature_t, rev) == 2 && offsetof(InputFeature_t, down) == 4 && offsetof(InputFeature_t, edges) == 8 && offsetof(InputFeature_t, claim) == 12 && offsetof(InputFeature_t, release) == 16),
               "InputFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(InputEdge_t) == 8 && offsetof(InputEdge_t, contact) == 0 && offsetof(InputEdge_t, down) == 1 && offsetof(InputEdge_t, ms) == 4),
               "InputEdge_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(SerialFeature_t) == 20 && offsetof(SerialFeature_t, size) == 0 && offsetof(SerialFeature_t, rev) == 2 && offsetof(SerialFeature_t, claim) == 4 && offsetof(SerialFeature_t, read) == 8 && offsetof(SerialFeature_t, write) == 12 && offsetof(SerialFeature_t, release) == 16),
               "SerialFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(IoFeature_t) == 32 && offsetof(IoFeature_t, size) == 0 && offsetof(IoFeature_t, rev) == 2 && offsetof(IoFeature_t, pin_claim) == 4 && offsetof(IoFeature_t, pin_read) == 8 && offsetof(IoFeature_t, pin_write) == 12 && offsetof(IoFeature_t, pin_release) == 16 && offsetof(IoFeature_t, analog_stream) == 20 && offsetof(IoFeature_t, analog_read) == 24 && offsetof(IoFeature_t, analog_stop) == 28),
               "IoFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(PerfFeature_t) == 12 && offsetof(PerfFeature_t, size) == 0 && offsetof(PerfFeature_t, rev) == 2 && offsetof(PerfFeature_t, set) == 4 && offsetof(PerfFeature_t, level) == 8),
               "PerfFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(RfFeature_t) == 40 && offsetof(RfFeature_t, size) == 0 && offsetof(RfFeature_t, rev) == 2 && offsetof(RfFeature_t, request) == 4 && offsetof(RfFeature_t, prepare) == 8 && offsetof(RfFeature_t, key) == 12 && offsetof(RfFeature_t, release) == 16 && offsetof(RfFeature_t, session) == 20 && offsetof(RfFeature_t, overlay) == 24 && offsetof(RfFeature_t, sidetone) == 28 && offsetof(RfFeature_t, cancel) == 32 && offsetof(RfFeature_t, why) == 36),
               "RfFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(StorageFeature_t) == 16 && offsetof(StorageFeature_t, size) == 0 && offsetof(StorageFeature_t, rev) == 2 && offsetof(StorageFeature_t, load) == 4 && offsetof(StorageFeature_t, save) == 8 && offsetof(StorageFeature_t, capacity) == 12),
               "StorageFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(LightFeature_t) == 20 && offsetof(LightFeature_t, size) == 0 && offsetof(LightFeature_t, rev) == 2 && offsetof(LightFeature_t, flashlight) == 4 && offsetof(LightFeature_t, backlight) == 8 && offsetof(LightFeature_t, led) == 12 && offsetof(LightFeature_t, level) == 16),
               "LightFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(LaunchFeature_t) == 12 && offsetof(LaunchFeature_t, size) == 0 && offsetof(LaunchFeature_t, rev) == 2 && offsetof(LaunchFeature_t, open) == 4 && offsetof(LaunchFeature_t, read) == 8),
               "LaunchFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(MemoryFeature_t) == 12 && offsetof(MemoryFeature_t, size) == 0 && offsetof(MemoryFeature_t, rev) == 2 && offsetof(MemoryFeature_t, save) == 4 && offsetof(MemoryFeature_t, remove) == 8),
               "MemoryFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(ZoneFeature_t) == 12 && offsetof(ZoneFeature_t, size) == 0 && offsetof(ZoneFeature_t, rev) == 2 && offsetof(ZoneFeature_t, get) == 4 && offsetof(ZoneFeature_t, set) == 8),
               "ZoneFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(SetRow_t) == 52 && offsetof(SetRow_t, name) == 0 && offsetof(SetRow_t, value) == 4 && offsetof(SetRow_t, kind) == 8 && offsetof(SetRow_t, a) == 12 && offsetof(SetRow_t, b) == 16 && offsetof(SetRow_t, buf) == 20),
               "SetRow_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(MenuFeature_t) == 52 && offsetof(MenuFeature_t, size) == 0 && offsetof(MenuFeature_t, rev) == 2 && offsetof(MenuFeature_t, sections) == 4 && offsetof(MenuFeature_t, row) == 8 && offsetof(MenuFeature_t, get) == 12 && offsetof(MenuFeature_t, option) == 16 && offsetof(MenuFeature_t, put) == 20 && offsetof(MenuFeature_t, scan) == 24 && offsetof(MenuFeature_t, scanning) == 28 && offsetof(MenuFeature_t, is_home) == 32 && offsetof(MenuFeature_t, keylock) == 36 && offsetof(MenuFeature_t, monitor) == 40 && offsetof(MenuFeature_t, open) == 44 && offsetof(MenuFeature_t, dtmf) == 48),
               "MenuFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(ThemeFeature_t) == 36 && offsetof(ThemeFeature_t, size) == 0 && offsetof(ThemeFeature_t, rev) == 2 && offsetof(ThemeFeature_t, get) == 4 && offsetof(ThemeFeature_t, set) == 8 && offsetof(ThemeFeature_t, reset) == 12 && offsetof(ThemeFeature_t, font_get) == 16 && offsetof(ThemeFeature_t, font_set) == 20 && offsetof(ThemeFeature_t, font_info) == 24 && offsetof(ThemeFeature_t, sysfont_get) == 28 && offsetof(ThemeFeature_t, sysfont_set) == 32),
               "ThemeFeature_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(ModRow_t) == 16 && offsetof(ModRow_t, def) == 0 && offsetof(ModRow_t, name) == 4 && offsetof(ModRow_t, ver) == 8 && offsetof(ModRow_t, size) == 10 && offsetof(ModRow_t, id) == 12 && offsetof(ModRow_t, flags) == 13 && offsetof(ModRow_t, shelf) == 14),
               "ModRow_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(TextEntry_t) == 16 && offsetof(TextEntry_t, buf) == 0 && offsetof(TextEntry_t, max) == 4 && offsetof(TextEntry_t, len) == 5 && offsetof(TextEntry_t, kind) == 6 && offsetof(TextEntry_t, numbers) == 7 && offsetof(TextEntry_t, tap_key) == 8 && offsetof(TextEntry_t, tap_i) == 9 && offsetof(TextEntry_t, tap_ms) == 12),
               "TextEntry_t changed: an app built against the old one reads it wrong");
_Static_assert(sizeof(void *) != 4 || (sizeof(BtRaw_t) == 24 && offsetof(BtRaw_t, acl) == 0 && offsetof(BtRaw_t, adv) == 4 && offsetof(BtRaw_t, adv_len) == 8 && offsetof(BtRaw_t, addr) == 9 && offsetof(BtRaw_t, links) == 10 && offsetof(BtRaw_t, ver) == 11 && offsetof(BtRaw_t, spare) == 12 && offsetof(BtRaw_t, evt) == 16 && offsetof(BtRaw_t, own) == 20),
               "BtRaw_t changed: an app built against the old one reads it wrong");

_Static_assert(sizeof(Vfo_t) <= 64, "Vfo_t must fit var gVfo in modules.def");
_Static_assert(sizeof(BtLeStats_t) <= 192, "BtLeStats_t must fit var gBtLe in modules.def");
_Static_assert(sizeof(void *) != 4 || sizeof(BtRaw_t) <= 24, "BtRaw_t must fit var gBtRaw in modules.def");

#endif
