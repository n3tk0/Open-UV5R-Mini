# Make your own app

You need Chrome or Edge. You don't need to install anything, and you don't need a radio until the app is ready to go into one.
Installing works on a radio for the site's apps; nobody has tried one of their own yet.

[app_api.h](app_api.h) lists everything an app can use in one file. It is generated from the headers
(`python tools/mkappapi.py`). This guide and that list are also pages of the website's wiki, made at every build.

## Your first app, step by step

1. Open the site's [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make) page. HELLO is in the editor.
2. Change the two words `HELLO!` into something else.
3. Click **Build**. The first time it downloads the compiler (21 MB). Mistakes are listed under the editor; click one to go to
   its line.
4. Connect the radio at the top of the page, by cable or Bluetooth.
5. Read the note, tick it and click **Build and install**.
6. Press MENU on the radio. It restarts, and the app is in MENU → APPS.

To change it, edit and install again: it goes in over the old one. To get rid of it, hold EXIT on it in the radio's menu, or use
Delete on the [Apps](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps) page.

Apps you have built are kept in your browser, under **Open**. Save the ones you like as files; that is also how you give one to a
friend.

## How an app is made

One C file is enough. It has four functions and one line that names them (bigger ones: [Several files, and C++](#several-files-and-c)):

```c
#include "app/userapp.h"

#define APP_VERSION "1.0"

static void         enter(void)      { }                  // it opens
static void         leave(void)      { }                  // it closes
static AppsResult_t key(KEY_Code_t k)                     // a key
{
	return k == KEY_ACT_EXIT ? APPS_EXIT : APPS_STAY;
}
static AppsResult_t tick(bool full)                       // about 100 times a second
{
	if (full) {
		Clear("MY APP", "");
		Print(4, "IT WORKS", COLOR_TEXT);
	}
	return APPS_STAY;
}

USER_APP("MY APP", enter, key, tick, leave, "EXIT   LEAVE");
```

| Part | What it does |
| --- | --- |
| `enter` | Runs when the app opens. Set your variables here. |
| `key` | Runs at each key press. Return `APPS_EXIT` to close the app, `APPS_STAY` to go on. **EXIT has to close it**, or only switching off will. |
| `tick` | Runs about every 10 ms. Draw here. `full` is true when the whole screen has to be drawn: at the start, and after a call or the help page was over it. |
| `leave` | Runs when the app closes. Put back what you changed in the radio. |
| `USER_APP` | The name in the menu (capitals, at most 12 characters), the functions, and the help page shown when the flashlight key is held. |
| `APP_VERSION` | What the menu and the Apps page show. 1.0 if you leave it out. |
| `USER_APP_RX` | Instead of `USER_APP`: the app has the receiver to itself, so a call doesn't come over it and dual watch waits. |
| `APP_WARN` | Optional, a sentence in quotes: shown on the app's card. |
| `APP_AUTHOR` | Optional, `"@octocat"`: who made the app, one GitHub username with an `@`, as in a CODEOWNERS file. The card links it to that profile. In `manifest.json`: `"author"`. |
| `APP_MOD` | Optional, a sentence (up to 400 characters): the change to the radio the app needs (a wire, a part). Such an app is in the section **Hardware mod**, and its card says so first, in red. |
| `APP_MOD_TRIED` | With `APP_MOD`: who tried it with the change on a radio, and when. Without it the card adds "Not yet tried with the change on a radio". In `manifest.json`: `mod`, `modTried`. |
| `APP_MODE` | Optional, `1`: the app offers a mode for MODULATION on the main screen (system 1.0.11; `#define APP_NEEDS "gAppMode"`). See below. |
| `APP_BT` | Optional, `1`: a Bluetooth app. It is listed under BLUETOOTH, and the system lends it the Bluetooth link (system 1.0.18). |
| `APP_SYSTEM` | Optional, `"1.0.18"` for example (manifest.json `"system"`): the oldest system the app builds for. The site leaves it out of older systems' lists. |
| `APP_NEEDS` | Optional, `"BT_AclSend"` for example: a system function older systems don't have. The page then says to update the radio first. |

Rules that matter:

- **Don't wait.** No loops that take longer than about 20 ms. Remember a time instead:
  `if (gAppsUptimeMs >= next) { next = gAppsUptimeMs + 500; ... }`. The radio restarts itself if a function doesn't come back for a
  few seconds.
- **Draw only what changed.** Drawing everything in every tick flickers. The examples use a `s_redraw` flag.
- **Variables are 0 again each time the app opens**, and all apps share the same 1,536 bytes for them.
- The app can have 16 KB, or 48 KB on the external flash of a newer system (the big run slot, [PATCH-UPDATE](PATCH-UPDATE.md)). Up to
  2 KB it takes half a flash sector, above that whole 4 KB sectors.
- The font has capitals, digits and signs. Small letters do not show.
- At most 10 apps of your own are in a radio at a time, if there is room.
- A system update keeps them; a full cable flash takes them out (as it does every app you added).

## Several files, and C++

A small app is one C file. For a bigger one press **Add a file** over the editor: each file has a tab, and mistakes say which file
they are in. The files are `.c`, `.cpp`, `.h` and `.hpp`, at most 24, all in one folder; `#include "draw.h"` finds the others. One of them has the
`USER_APP` line and the `APP_...` lines. Together they are optimised like one file, so splitting an app doesn't make it bigger. A name
that isn't `static` can be used from the other files.

C++ (C++17): rename the file to `.cpp`. Classes, templates, virtual functions, `constexpr`, lambdas and references work.

| Not there | Instead |
| --- | --- |
| `new`, `delete` | variables, or placement `new` into a variable (the BALL example). `delete` does nothing |
| `std::`, `<vector>`, `<string>` and the like | arrays |
| exceptions, `dynamic_cast`, `typeid` | |
| an object outside functions whose constructor has to run | `constexpr` constructors, plain structs, or make it in `enter`. The compiler stops at one |

`app/userapp.h` is ready for C++. Other headers of the radio are C: `extern "C" {` before their `#include`, `}` after. The same for a function from
one of your `.c` files that a `.cpp` file uses.

**Save as a file** makes one text of them all (`name.app.txt`, each file after a line `//@file name`), which **Open files** takes again. That button also takes
several files at once, with their `manifest.json` if there is one.

## What an app can use

There are three tiers. A **tier 1** call is a stable system function: it is in the tables below and keeps its meaning
across a major. A **tier 2** call is a feature table reached through `SYS_Feature` (input, serial, storage, pins, the clock, RF,
lights):
an app checks the pointer and can draw without it, but installation still needs a system whose entry exists (the optional import is not built yet), and members are only added at the end. A
**tier 3** call is frozen: it can be used, but how it behaves is not promised across a major. The tables
below are tier 1; "Features an app can do without" is tier 2; "Frozen calls" is tier 3. The calls in the tables of this section each have an example: the supported system functions and the helpers in
`app/userapp.h` first, then the feature-table members. The examples are fragments: the variables are your app's, except
where a block declares them. The frozen calls have no examples; their headers say what they take, and
[app_api.h](app_api.h) lists them all.


Everything in the list at the top of [`src/module/modules.def`](../src/module/modules.def); what each one takes is in its header
file in [`src/`](../src). Anything else gives "apps can't use this one". These will do for most:

### Screen

128 × 128 pixels; `0, 0` is the top left. The title bar is the top 11 rows.

| Call | What it does | Example |
| --- | --- | --- |
| `Clear(title, right)` | the screen empty, with a title bar; `right` is a short text at its right, or `""` | `Clear("MY APP", "1/2");` |
| `Print(row, text, color)` | a line of up to 21 characters on row 0 to 9; clears the rest of the line | `Print(2, "READY", COLOR_TEXT);` |
| `PrintBig(y, text, color)` | large text, 10 characters, at pixel row `y` | `PrintBig(40, "12:34", COLOR_ACCENT);` |
| `ST7735S_FillRect(x, y, w, h, color)` | a filled rectangle | `ST7735S_FillRect(0, 96, 128, 8, COLOR_BG);` |
| `UI_PrintString(text, x, y, color, background, size)` | text anywhere, size 1 to 4 | `UI_PrintString("HI", 4, 30, COLOR_TEXT, COLOR_BG, 2);` |
| `UI_TitleRight(text, color)` | changes the text at the right of the title bar | `UI_TitleRight("12:00", COLOR_DIM);` |

Write text as usual, in UTF-8: every text function reads it. Small letters are drawn as capitals. The fonts have ASCII
and the accented letters of Western Europe (Latin-1); anything else shows as `?`. An accented letter is two bytes in a
buffer and one column on the screen. To centre text, count its columns with
`FONT_Length()` (`ui/font.h`), not its bytes. A system from before this shows `?` for them.

Colours: `COLOR_TEXT`, `COLOR_DIM`, `COLOR_ACCENT`, `COLOR_INFO`, `COLOR_RX` (green), `COLOR_TX` (red), `COLOR_WARN` (yellow),
`COLOR_FAINT`, `COLOR_BG`, or your own with `RGB565(red, green, blue)`, 0 to 255 each.

### Text and numbers

| Call | What it does | Example |
| --- | --- | --- |
| `Put(b, "X ")` | copies a text to `b`; the result is its end, where the next one goes | `char line[22]; char *o = Put(line, "A ");` |
| `PutInt(o, 42)` | a number at `o` | `o = PutInt(o, 42);` |
| `APPS_FormatMhz(b, f)` | `"145.520"` from a frequency | `char mhz[12]; APPS_FormatMhz(mhz, 14552000);` |
| `Random(6)` | 0 to 5 | `int roll = 1 + Random(6);` |
| `TEXT_Start(&t, buf, max, kind)` | starts typing in `buf`; `kind` is `TEXT_CALL`, `TEXT_NAME` or `TEXT_FREE` ([`src/ui/textentry.h`](../src/ui/textentry.h)) | `TextEntry_t t; char name[9]; TEXT_Start(&t, name, 8, TEXT_NAME);` |
| `TEXT_Key(&t, k, now_ms)` | one key press: `TEXT_EDITING`, `TEXT_DONE` or `TEXT_CANCEL` | `if (TEXT_Key(&t, k, gAppsUptimeMs) == TEXT_DONE) ...` |
| `TEXT_Line(&t, out, cols)` | the last `cols` characters with a cursor while there is room, to show | `char shown[22]; TEXT_Line(&t, shown, 21);` |
| `memcpy(to, from, n)` | as in C | `memcpy(buf, "ABC", 4);` |
| `memset(to, v, n)` | as in C | `memset(buf, 0, sizeof buf);` |

There is no `printf`; `malloc` and `free` are the app's own heap (see [The app itself](#the-app-itself)).

### Keys

`KEY_ACT_MENU`, `KEY_ACT_UP`, `KEY_ACT_DOWN`, `KEY_ACT_EXIT`, `KEY_0` to `KEY_9`, `KEY_STAR`, `KEY_HASH`, `KEY_VM`, `KEY_AB`.

| Call | What it does | Example |
| --- | --- | --- |
| `KEY_Digit(k)` | 0 to 9, or -1 for another key | `int d = KEY_Digit(k); if (d >= 0) ...` |

### The help page

The last text of `USER_APP` is what the flashlight key held shows. The radio draws it as a table that UP and DOWN
scroll. Write it the same way in every app:

```c
USER_APP("MYAPP", enter, key, tick, leave,
         "MENU  START / STOP
"
         "UP/DN  TUNE
"
         "4 6  TRANSPOSE
"
         "HOLD 0  RESET
"
         "EXIT  LEAVE
"
         "NEEDS THE RX WIRE");
```

| Rule | Detail |
| --- | --- |
| One action a line | the key names, two spaces, what it does |
| Key names | `0` to `9`, ranges (`1-8`), `*` `#` `=` `F` `A/B` `V/M` `MENU` `EXIT` `UP` `DN` `DOWN` `UP/DN` `LAMP` `PTT`, with `HOLD` or `TAP` before them, `X2` for twice |
| Length | up to 11 characters of action fit on one row; longer ones wrap |
| Notes | a line that does not start with a key name goes across the table, up to 20 characters a row |
| Continuation | a line that starts with a space continues the one before it |

The radio adds `#` (F) and `LAMP` (light) at the end, then the BUTTON MAP buttons that open this app. Do not list them.

### Shortcuts for BUTTON MAP

An app can offer actions of its own to the radio's buttons:

```c
#define APP_SHORTCUTS "PLAY,STOP"     // up to 4 names in capitals, 1 to 12 characters each

static void enter(void)
{
	if (APP_Shortcut() == 1)          // 1: PLAY, 2: STOP, 0: opened another way
		start_playing();
}
```

BUTTON MAP then lists `YOURAPP`, `YOURAPP PLAY` and `YOURAPP STOP`. A button set to a shortcut opens the app, and
`APP_Shortcut()` says which one; call it once, in `enter()`. An app with `APP_MODE`, `APP_MODES` or `APP_RF` cannot
have shortcuts. A system from before this opens the app and gives 0.

### Time and sound

| Call | What it does | Example |
| --- | --- | --- |
| `gAppsUptimeMs` | milliseconds since power-on | `if (gAppsUptimeMs >= s_next) { s_next = gAppsUptimeMs + 500; ... }` |
| `RADIO_Beep(hz, ms)` | a beep | `RADIO_Beep(1200, 60);` |
| `RADIO_TxPitch(hz1, hz2)` | while the app transmits: two pitches on the channel, microphone out, heard on the speaker; 0 is silence on that one. Stays until `RADIO_EndTx` | `RADIO_TxPitch(440, 554);` |
| `BATTERY_Percent()` | 0 to 100 | `int pct = BATTERY_Percent();` |

### The receiver

Frequencies are in 10 Hz: `14552000` is 145.520 MHz. The level in dBm is `raw / 2 - 160`.

| Call | What it does | Example |
| --- | --- | --- |
| `RADIO_Rssi()` | the level on the radio's own frequency | `int dbm = RADIO_Rssi() / 2 - 160;` |
| `gVfo.freq` | that frequency (look, don't write) | `uint32_t f = gVfo.freq;` |
| `APP_TuneFreq(f)` | tunes the selected side; false if it can't | `if (!APP_TuneFreq(14552000)) ...` |
| `RADIO_Carrier()` | a signal is there, whether or not its tone matches | `if (RADIO_Carrier()) ...` |
| `RADIO_Apply()` | applies `gVfo` to the radio again (after a change to it, or after a mode app changed the chip's registers) | `RADIO_Apply();` |
| `RADIO_ProbeBegin()` | borrows the receiver, in `enter` | `RADIO_ProbeBegin();` |
| `RADIO_ProbeEnd()` | gives it back, in `leave` | `RADIO_ProbeEnd();` |
| `RADIO_ProbeRssi(f, 10000)` | borrowed: tunes to `f`, waits 10,000 µs, reads the level | `int raw = RADIO_ProbeRssi(14550000, 10000);` |
| `RADIO_ProbeListen(f)` | borrowed: plays `f`; 0 is silence | `RADIO_ProbeListen(14550000);` |
| `RADIO_ProbeLevel()` | the level where `RADIO_ProbeListen` tuned | `int raw = RADIO_ProbeLevel();` |
| `BK4819_SetFrequency(f)` | for an app that sets the chip itself: applies the radio's crystal trim (calibration byte `0xF216`, up to 4 parts in a million) to the frequency, then writes it to REG_38 and REG_39, the same two writes the system makes (the band and the rest of the tuning are the app's own) | `BK4819_SetFrequency(14550000);` |

### Transmitting

| Call | What it does | Example |
| --- | --- | --- |
| `RADIO_StartTx()` | keys the radio; false if it refuses | `if (RADIO_StartTx()) { ... }` |
| `RADIO_EndTx()` | ends it, back to receive | `RADIO_EndTx();` |
| `RADIO_TxRefusal()` | why it would refuse now, or 0 | `const char *why = RADIO_TxRefusal();` |

`RADIO_StartTx()` is false if the radio refuses, and `RADIO_TxRefusal()` says why; `RADIO_EndTx()` ends it. The TX lock counts for
apps too. Always end it in `leave`, and try it into a dummy load first. An app that writes the BK4819's registers itself gets
round those checks, so don't. You are the one who is on the air.

### The app itself

| Call | What it does | Example |
| --- | --- | --- |
| `APP_Background(bg)` | keeps the app going after EXIT: call it from `leave`; `bg` gets `true` each tick and `false` when Bluetooth or the scratch RAM needs the app to let go, then `true` again; a regular background app keeps at most 256 bytes, a mode app all of its RAM; false if the background can't start | `static void bg(bool run) { (void)run; } if (!APP_Background(bg)) ...` |
| `APP_Notify()` | there is news: the screen on, the green LED three times, the envelope in the top bar until it is opened, if it runs in the background | `APP_Notify();` |
| `APP_ModeSay(text, color)` | from a mode: one line (21 characters, in capitals) on the main screen's bottom for 8 s | `APP_ModeSay("TG 1201 FROM 4417", COLOR_INFO);` |
| `SCRATCH_Get(&len)` | the 16 KB scratch buffer and its length, from `app/scratch.h`; another app that asks ends a background app | `uint32_t len; uint8_t *buf = SCRATCH_Get(&len);` |
| `SYS_Feature(id, rev)` | the feature table for `id`, or 0; its members are in the table below | `const InputFeature_t *in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);` |
| `BT_AclSend(data, len, first)` | one Bluetooth ACL packet of up to 27 bytes (`#include "bt/bt.h"`): 1 on its way, 0 no room, -1 no link | `BT_AclSend((const uint8_t *)buf, 20, true);` |
| `BT_HciSend(type, packet, len)` | a standard HCI packet to the Bluetooth controller (`#include "bt/bt.h"`): type 1 a command, 2 ACL data; 0 taken, -1 no. For classic Bluetooth, with `BT_Raw(true)` and `gBtRaw.evt`/`gBtRaw.acl` for what comes back; only in a system built with `ENABLE_BT_CLASSIC` (`BT_Caps() & BT_CAP_CLASSIC`; docs/BLUETOOTH-CLASSIC.md) | `BT_HciSend(1, cmd, 4);` |
| `BT_ClassicLink(port, pump)` | an app's classic serial link for `BT_Send` and the programming over it, and a function the system's main loop calls on every pass (`bt/bt.h`); `BT_ClassicLink(0, 0)` ends it. Only in a system built with `ENABLE_BT_CLASSIC` | `BT_ClassicLink(0, pump);` |
| `APP_AtBoot(set)` | start this app in the background at power-on (one app at a time): 1 on, 0 off, -1 ask. Returns bit 0: on for this app; bit 1: this is that start, with no screen (`app/apps.h`). Waits while a home app is open |
| `FMRX_Mirror(f)` | a copy of the sound the radio makes, for an app that sends it elsewhere (`platform/jl_sdk/fmrx.h`): the function gets `src`, `x` and `n`: the FM radio's sound as `n` left and right pairs at 37 500 a second (`FMRX_MIRROR_FM`, in the FM interrupt) and the key beeps as `n` samples at 48 000 a second (`FMRX_MIRROR_BEEP`, from the main loop). `FMRX_Mirror(0)` ends it, and an app must do that when it leaves | `FMRX_Mirror(mirror_cb);` |
| `malloc(n)` | a block from the app's own heap (`APP_Malloc`), given back when the app closes; the declaration is in `bt/bt.h` | `char *p = malloc(64);` |
| `free(p)` | gives it back | `if (p) free(p);` |

### The feature tables, member by member

`SYS_Feature` gives one of these tables, or 0 where the system has not got it: check it, and let the app run without it.
Each member is called through the pointer, as the examples do. The tables are in `app/input.h`, `app/serial.h`,
`app/io.h` (IO and PERF), `app/rf.h` (RF), `app/appdata.h` (store), `app/light.h` (lights), `app/zone.h` (zones), `ui/theme.h` (theme) and `app/menu.h` (menu); `app/userapp.h` includes
all but `app/rf.h`, which an **APP_RF** app includes itself. The examples assume these, each 0 on a system without the table:

```c
#include "app/userapp.h"
#include "app/rf.h"    /* RfFeature_t */
#include "board.h"     /* PIN_WIRE */
const InputFeature_t   *in   = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT,  INPUT_FEATURE_REV);
const SerialFeature_t  *ser  = (const SerialFeature_t *)SYS_Feature(SYS_FEATURE_SERIAL, SERIAL_FEATURE_REV);
const IoFeature_t      *io   = (const IoFeature_t *)SYS_Feature(SYS_FEATURE_IO,     IO_FEATURE_REV);
const PerfFeature_t    *perf = (const PerfFeature_t *)SYS_Feature(SYS_FEATURE_PERF,   PERF_FEATURE_REV);
const RfFeature_t      *rf   = (const RfFeature_t *)SYS_Feature(SYS_FEATURE_RF,     RF_FEATURE_REV);
const StorageFeature_t *st   = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE,  APPDATA_FEATURE_REV);
const LightFeature_t   *light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, LIGHT_FEATURE_REV);
const LaunchFeature_t  *launch = (const LaunchFeature_t *)SYS_Feature(SYS_FEATURE_LAUNCH, LAUNCH_FEATURE_REV);
const MemoryFeature_t  *mem   = (const MemoryFeature_t *)SYS_Feature(SYS_FEATURE_MEMORY, MEMORY_FEATURE_REV);
const ZoneFeature_t    *zone  = (const ZoneFeature_t *)SYS_Feature(SYS_FEATURE_ZONE, ZONE_FEATURE_REV);
const ThemeFeature_t   *theme = (const ThemeFeature_t *)SYS_Feature(SYS_FEATURE_THEME, THEME_FEATURE_REV);
const MenuFeature_t    *menu  = (const MenuFeature_t *)SYS_Feature(SYS_FEATURE_MENU, MENU_FEATURE_REV);
```

The full behaviour of a table is under [Features an app can do without](#features-an-app-can-do-without).

| Table | Call | What it does | Example |
| --- | --- | --- | --- |
| `input` | `down` | every contact down now, one bit each | `if (in->down() & INPUT_PTT) ...` |
| `input` | `edges` | the changes since the last call, oldest first, up to `max` | `InputEdge_t e[4]; uint8_t n = in->edges(e, 4);` |
| `input` | `claim` | takes contacts from the radio; false if one is claimed already or no app is open | `in->claim(INPUT_PTT);` |
| `input` | `release` | gives them back | `in->release(INPUT_PTT);` |
| `serial` | `claim` | takes the cable as this app's session; false while programming, an update or the remote's picture is coming in | `if (ser->claim()) ...` |
| `serial` | `read` | the bytes since the claim or the last read | `uint8_t b[32]; uint16_t n = ser->read(b, sizeof b);` |
| `serial` | `write` | sends bytes; 0 when the session is not this app's | `ser->write((const uint8_t *)"AT\n", 3);` |
| `serial` | `release` | gives the cable back | `ser->release();` |
| `io` | `pin_claim` | takes PC6 (`PIN_WIRE`, `#include "board.h"`) as `IO_MODE_IN`, `IO_MODE_OUT_LO` or `IO_MODE_OUT_HI`; true if the app has it | `io->pin_claim(PIN_WIRE, IO_MODE_IN);` |
| `io` | `pin_read` | the pin's level | `bool high = io->pin_read(PIN_WIRE);` |
| `io` | `pin_write` | drives an output | `io->pin_write(PIN_WIRE, true);` |
| `io` | `pin_release` | puts it back to an input | `io->pin_release(PIN_WIRE);` |
| `io` | `analog_stream` | the wire into `ring` at `WIRE_RATE` (`driver/wire.h`), filled in the interrupt | `int16_t ring[32]; io->analog_stream(PIN_WIRE, WIRE_RATE, ring, 32);` |
| `io` | `analog_read` | the newest sample | `int16_t s = io->analog_read(PIN_WIRE);` |
| `io` | `analog_stop` | stops the stream | `io->analog_stop();` |
| `perf` | `set` | 0 the system's clock, 1 the FM receiver's 160 MHz (refused in the shipped build) | `perf->set(0);` |
| `perf` | `level` | the level now | `uint8_t l = perf->level();` |
| `rf` | `request` | a handle, or 0 refused (`why` says why) | `uint8_t h = rf->request(14550000, RF_POWER_CALIBRATED, RF_MODE_AS_IS, 60000);` |
| `rf` | `prepare` | retunes with the PA off, ready to key | `rf->prepare(h);` |
| `rf` | `key` | keys or unkeys; in `RF_MODE_CW` it is one mark | `rf->key(h, true);` |
| `rf` | `release` | puts the frequency back | `rf->release(h);` |
| `rf` | `session` | the open APP_RF app keeps the 2 ms loop | `rf->session(true);` |
| `rf` | `overlay` | `RF_OVERLAY_USB`: USB, 700 Hz, squelch open | `rf->overlay(RF_OVERLAY_USB);` |
| `rf` | `sidetone` | a beep with the mark | `rf->sidetone(700, 200);` |
| `rf` | `cancel` | stops it now | `rf->cancel();` |
| `rf` | `why` | the last reason: `"OK"` or the refusal | `const char *why = rf->why();` |
| `store` | `load` | how many bytes were read into `buf` from `key`; 0: nothing there or refused | `uint32_t kept; st->load(0x4B455953u, &kept, sizeof kept);` |
| `store` | `save` | how many bytes were written; 0: refused. The open app only, at most one save every 5 s | `st->save(0x4B455953u, &kept, sizeof kept);` |
| `light` | `flashlight` | on or off: PB6, the LAMP light | `light->flashlight(true);` |
| `light` | `backlight` | on or off: PB7, the LCD light | `light->backlight(false);` |
| `light` | `led` | red and green, each on or off (PR0, PB9) | `light->led(true, true);` |
| `light` | `level` | brightness 0 to 100 of `LIGHT_SCREEN`, `LIGHT_FLASHLIGHT`, `LIGHT_GREEN`; `LIGHT_RED` is on or off. Revision 2: check `size` | `light->level(LIGHT_GREEN, 25);` |
| `zone` | `get` | the side's zone (0 is A, 1 is B): 0 all channels, 1 to the count; 0 if the side is neither | `unsigned z = zone->get(0);` |
| `zone` | `set` | the selected side into that zone; false, and nothing changed, when there are no zones, the side shows a VFO, the number is past the count, or the zone has no filled channel | `zone->set(z);` |
| `theme` | `get` | the color of one role, `THEME_BG` to `THEME_WARN`, in the order of the `COLOR_*` macros; 0 for a role that is not there | `uint16_t bg = theme->get(THEME_BG);` |
| `theme` | `set` | all ten colors (`THEME_COUNT`) in `THEME_*` order; false, and nothing changed, when the count is not 10 or a color would be unreadable on `THEME_BG` | `uint16_t c[THEME_COUNT] = { COLOR_BG, COLOR_BAR, COLOR_TEXT, COLOR_DIM, COLOR_FAINT, COLOR_ACCENT, COLOR_INFO, COLOR_RX, COLOR_TX, COLOR_WARN }; theme->set(c, THEME_COUNT);` |
| `theme` | `reset` | the defaults, written over the record | `theme->reset();` |
| `menu` | `sections`, `row` | the settings, as the web page's settings tab lists them: the number of sections, and the id of the r-th setting of a section (-1 after the last) | `int id = menu->row(0, 0);` |
| `menu` | `get` | one setting as a `SetRow_t`: `name`, `value`, `kind` (`SETK_LIST`, `SETK_TEXT`, `SETK_NUM`, `SETK_DEC`, `SETK_STEP`), `a`, `b`; false if this radio has no such setting | `SetRow_t r; if (menu->get(id, &r)) ...` |
| `menu` | `option` | the k-th choice of a list setting, in `b` (24 bytes) | `char b[24]; menu->option(id, 2, b);` |
| `menu` | `put` | writes a setting: a list setting takes its number as text, `SETK_STEP` takes `"+"` or `"-"`. 0, or the reason it was refused. REGION, TX LOCK and HOME APP are always refused | `menu->put(id, "3");` |
| `menu` | `scan` | the main screen's scan on the selected side: 1 up, -1 down, 0 stop. It ends when the app closes | `menu->scan(1);` |
| `menu` | `scanning` | 0 not scanning, 1 scanning, 2 stopped on a signal | `if (menu->scanning()) ...` |
| `menu` | `is_home` | true when the open app is the home app | `bool home = menu->is_home();` |
| `menu` | `keylock` | the key lock: 1 lock, 0 unlock, -1 only read; gives whether it is on | `menu->keylock(1);` |
| `menu` | `open` | takes the person into the radio's own menu: the section by name (`"APPS"`, `"CHANNEL"`, `"SYSTEM"`, as the radio's menu names them) and a setting id from the menu's row list to start on, or -1 for the first row. Then return `APPS_EXIT` from the key handler: the app closes and the menu opens there, and leaving it goes on as from any menu (back to the home app, for a home app). Any app can use it. False, and nothing done, for an unknown section, a row that is not in the section, or REGION, TX LOCK and HOME APP. Check `menu->size >= 48` first | `if (menu->open("APPS", -1)) return APPS_EXIT;` |
| `menu` | `monitor` | the squelch open for as long as the key just pressed stays down. Call it from the key handler | `if (k == KEY_EQUALS) menu->monitor();` |

## The interface, and what a system promises

An app is not built with the system. It is linked against a table of fixed entries (`src/module/modules.def`, one
jump per function at a fixed address) and a radio runs it when its major number matches and the system has at least
as many entries as the app was built against (`src/module/loader.c`). That is what lets an app built last year run on
today's firmware.

### Never move, never remove

- `fn` and `var` lines are numbered by position. A new one goes at the **end** of its list; nothing in front of it
  moves. Removing one is the same as moving every one after it.
- `fn NAME=TARGET` renames the function inside the system only: the modules keep calling `NAME`. This is how a system
  function is renamed without breaking an app.
- A variable never shrinks: an app's code was built with the room it had.
- A new variable comes with a new function, in the same release. The loader counts functions only, so a `var` line
  records how many the system had when the variable appeared (`tools/api.baseline`), and a module that uses one says
  it needs at least that many: `tools/modstamp.py` stamps it. A variable added without a function could not be told
  from one that is not there at all, so `--release` refuses it.
- An app that leaves the firmware leaves a `gap` line where it was, so what follows keeps its place. The gap's id
  (in its comment) is retired: a new app does not take it.
- A function's arguments, or a struct an app sees (`Vfo_t`, `AppDef_t`, `Channel_t`, `BtLeStats_t`, `BtRaw_t` and
  the rest in `src/module/abi.h`), changing is a new **major**: every app has to be built again. The owner decides
  that, not a patch.

### What holds it

| Where | What it stops |
| --- | --- |
| `tools/api.baseline` | what the last release promised: every function and variable in order, every app slot. It is written only by `python tools/mkapi.py --release`, at release time |
| `python tools/mkapi.py --check` (in `make check`) | an entry moved, renamed, resized or removed, a new major, an app put where a gap was. Adding at the end passes and says the release step is due |
| `src/module/abi.h` (generated) | a field added, moved or resized in a struct an app sees — the size and every field's offset, so a swap of two members is caught too; `sizeof(Vfo_t) <= 64` against `var gVfo 64`. `tests/abi_host.py` adds a field to each one, swaps two members of the input structs, and expects the build to stop |
| `tests/input_host.py`, `tests/feature_host.py` (in `make check`) | a claimed contact that still reaches the radio, a claim that outlives its app, a table whose size or revision lies, an edge with the wrong time or order, and the example app not compiling |
| `tools/modstamp.py` (the build) | an app claiming more of the table than it calls. It used to be stamped with the whole `API_COUNT`, so an app that calls one function needed the newest system; now its header says the last entry it uses: the last function it calls, plus one, or the release a variable it uses appeared in. A name it cannot place stamps the whole `API_COUNT` |

Frozen, and able to hang the radio or damage what is stored if used wrongly: `SYSTEM_SetTicksPerSec`, `SYSTEM_WatchdogClear`, `EXTFLASH_Program`, `WIRE_*`, `ll_hci_*` and
`le_hci_send_acl_packet`. Where a service above does the job, use it. `RADIO_StartTx` skips the checks a guarded
transmission makes. No entry is ever removed (that would move everything after it).

### Features an app can do without

One capability is not always one table entry. A **feature** is a table of functions an app asks for by id and
revision, `SYS_Feature(id, min_rev)`, which returns a pointer or NULL. It grows without moving anything, and an app
can check for it and do without at run time — but what that takes to *install* is below.

| id | the table | what it is |
| --- | --- | --- |
| 1 | `InputFeature_t` (`app/input.h`) | the keypad and both PTTs as levels and edges, and claiming a contact |
| 2 | `SerialFeature_t` (`app/serial.h`) | the cable as a session for the open app: claim, read, write, release |
| 3 | `IoFeature_t` (`app/io.h`) | the pins the core says are free, the receive-audio wire (PC6) as a 24 kHz stream, and read |
| 4 | `PerfFeature_t` (`app/io.h`) | two fixed clock levels: 0 the system's, 1 the FM receiver's 160 MHz |
| 5 | `RfFeature_t` (`app/rf.h`) | guarded RF for an **APP_RF** app: request, prepare, key, release, session, overlay, sidetone, cancel, and `why()` for the last refusal |
| 6 | `StorageFeature_t` (`app/appdata.h`) | an app's own persistent record: load, save and capacity (revision 2) |
| 7 | `LightFeature_t` (`app/light.h`) | the flashlight, the LCD backlight and the red/green LEDs, driven directly |
| 8 | `LaunchFeature_t` (`app/launch.h`) | open another app and hand it a message |
| 9 | `MemoryFeature_t` (`app/memory.h`) | save and remove memory channels |
| 10 | `ZoneFeature_t` (`app/zone.h`) | which zone each side is in, and set the selected side's |
| 11 | `ThemeFeature_t` (`ui/theme.h`) | the screen's ten colors: read one, set them all, reset to the defaults; the channel name's font (revision 2) and the menus' font (revision 3) |

Every table starts with its own `size` and `rev` (both `uint16_t`), and members are only ever added at the end: an app
compares `f->size` with the end of the members it uses (the `offsetof` of the last one plus its size, as
`web/examples/keys.c` does), not with the whole of its own header, and asks for the oldest `rev` it can use. The sizes
an app reads are pinned by a static assert in the header, so the build stops if one changes.

**To install, the system needs the entry.** `SYS_Feature` is an ordinary system function, so an app that calls it is
stamped with a system that has it (209 entries when it was added; 210 now) and is refused by an older one before it runs:
its "ask and do without" code never gets the chance. An optional import (an app installed without the entry, and
`SYS_Feature` answering 0) is what the plan asks for and is not built yet; until it is, a feature-using app needs a
build whose system has the entry.

The input feature is why an app can treat PTT as a key. A **contact** is one bit (`INPUT_PTT_A`, `INPUT_PTT_B`, and the
keypad's own codes, `KEY_1` and so on); `down()` is a mask of what is down now, and `edges()` gives the changes since
the last call with a millisecond count that only grows. `claim()` takes contacts from the radio while the app is open:
a claimed PTT does not key the radio and does not close the app, a claimed key is not delivered to `key()`, and no
other claim can take them. Claims end when the app goes — EXIT, a call's MENU, eviction, the power switch, or into the
background, where it has no contacts at all — and only that app ends them: another app's eviction leaves them alone. A
PTT still held then is the radio's again only after it has been let go, so EXIT with a finger on PTT does not start a transmission.
The feature is the **open app's**. `app.c` calls `INPUT_Open` when one opens: claims from before end there, and an
app reads only the edges since it opened, so the key that opened it is not one of its own. A background app's tick has
nothing to claim or read. The power switch is not a contact at all, and neither it nor EXIT can be claimed: an app
always has a way out. A claimed key stops right there, before the core acts on it, so nothing else on the radio sees it
either. Edges carry the system's millisecond count (`gAppsUptimeMs`), the same one the rest of the interface uses. The top-level `key()` still gets every key nobody claimed.
The RF feature is the **radio itself**, for an app that declares `#define APP_RF "..."` in its source (the page
builder writes the capability marker into the app's header; an RF app cannot also use `APP_MODE` or `APP_MODES`, and an app built
outside this page must write `"RF\0"` at offset 44 of its header itself). Every entry is
refused unless the core's `MODULES_RfAllowed` sees that marker, and every grant also passes the radio's own checks.
`request(freq, power, mode, max_ms)` returns a handle (0 refused; `why()` says why) and **only** accepts the channel's
power (`0`, or `RF_POWER_LOW` / `RF_POWER_HIGH` from table revision 3), the radio's current mode (`0`) and at most `APPTX_CEILING_MS`; a frequency the TX lock,
calibration or path refuses; and it refuses a core that has the radio (programming, an update, the picture), a radio
already keyed, a second request and an app that holds PC6, the wire or the fast clock. `prepare(h)` retunes with the
PA off, `key(h, on)` keys and unkeys (a new mark inside the 4 + 1 + 5 ms gap after an unkey is refused with
`RADIO HELD`; `RF_GAP_MS` is 10), `release(h)` puts the frequency back; the app's own deadline, a link takeover,
leave, eviction and the power switch all end in receive. `session(true)` is for the open, foreground APP_RF app: the
core keeps the 2 ms loop and defers display to 20 ms, Bluetooth to 10 ms and serial parsing to 5 ms; those are the
requested figures, not measurements. `overlay(1)` is the receive overlay: USB with a 700 Hz beat and the squelch held
open, `gVfo` unchanged, with scan, dual watch, call takeover and key beeps suppressed and restored when the overlay
ends (`overlay(0)`, reset or leave). `sidetone(hz, ms)` is the beep with `cancel()` stopping it.
**CW is a mode of the request (table revision 2).** `request(freq, RF_POWER_CALIBRATED, RF_MODE_CW, max_ms)` asks for
the channel's own frequency and power as a CW carrier: `prepare(h)` puts the PA-off path up, `key(h, on)` is one mark
(the 4 ms ramp, 1 ms dead time and 5 ms settle are inside `RADIO_CwKeyTx`, and the radio is receiving again when it
returns), so an app prepares again in the gap before its next mark. The band, calibration and serial checks are the
radio's own (`RADIO_CwTxRefusalAt`), and `why()` carries that message itself: a channel whose calibration endpoint is
erased is refused (`NO CW: CALIB FF`) while voice still admits it, and cable bytes are refused as `SERIAL WAIT` (a
remote's command as `CABLE ACTIVE`) for either mode. A mark may take a
`sidetone` (the MCU's DAC; the BK4819's generator would go out on the carrier), and `cancel()` ends it at the falling
edge. MORSE's CW RADIO screen (`5` in the app, in UV-5R-Mini-Apps) is the worked example: it claims PTT-A and PTT-B as
paddles, keys the channel, and every run passes the same transmit gates as a voice PTT.

None of this is for MORSE alone. Any app gets:

- **Claiming both PTTs** (`claim(INPUT_PTT)`): their raw levels, without the voice filter. The app debounces them.
- **`APP_RF`**: the receiver is the app's, so a signal on its side does not take over. Dual watch resumes after 5 s
  with no signal, no CW session and `busy()` not set.

An open APP_RF app that
claims both PTT inputs pauses wired serial receive until it releases the claim. Bluetooth programming and update
checks still apply.
`RADIO_StartTx`/`RADIO_EndTx` and `FMTX_*` remain v1 raw calls: APP_RF does not gate them, because installed apps
(and FM RADIO) call them without it. The phase-0 APPTX nets end an app's raw TX on leave and at the ceiling; this
build's `APP_FMTX_ENABLE=0` means raw `FMTX_*` is not tracked by APPTX here. See DECISIONS 9.6 for the owner's
compatibility choice. The RF example is `web/examples/rf.c`: it takes `SYS_FEATURE_RF`, requests 145.500 MHz at the channel's calibrated power, shows `why()` when the core refuses, and MENU prepares and keys. A source with `#define APP_RF` gets the page builder's `"RF\0"` marker and its card shows an RF warning beside the `APP_MOD` hardware warning; `web/lib/ours.js` builds that flag from the same marker.

The serial feature is the **cable** as a session, for a serial tool on the K1 jack (not a second programming path).
The open app claims it, then `read()` gets the bytes that came since the claim or the last read and `write()` sends
its own. **Programming always comes first:** every byte still goes through the programming path, a CHIRP hello starts a
programming session and ends the app's claim at once, and only what programming did not take reaches the app. A claim
is refused while an update is coming in, the remote's picture is coming in or a programming session runs, and every
write checks the same three: an update's bytes are not the app's either.
Like the contacts, the session is the open app's: it ends when the app goes (EXIT, eviction, the power switch, an empty
battery) or into the background, and only that app ends it. A byte that comes while nothing is claimed is dropped. The
radio does not transmit while the cable is active, session or not. A debug build's monitor shares the cable: its `!`
commands are bytes like any other, so an open session sees them and the monitor sees the app's writes (a release build
has no monitor). `web/examples/serial.c` is the example: it shows what came and what it sent, MENU sends a line, and it
says `NO FEATURE` on a system without the table, else `NO SESSION` when the link is programming's or refused.

The storage feature keeps an app's own record in external flash. Revision 1 guarantees **256 bytes**;
revision 2 adds `capacity()` and permits up to **4076 bytes** in the same allocation.
It is `SYS_FEATURE_STORE`: `load(key, buf, len)` and `save(key, buf, len)`, both returning the bytes read or written (0:
nothing there, or refused). `key` is the app's own tag for the bytes, so an app that changes its layout can start again.
Only an app of the external flash has the two 4 KB sectors after its image; one built into the system gets 0 from both.
Each save writes the sector that does not hold the newest valid record, so a power cut in the middle leaves the one
before it; a sequence number and a CRC pick the newest, and at most one save happens every 5 s for each app
(opening the app again does not buy another, and one app's save does not spend another's). Nothing is saved while the app is in the background, and taking the app off the shelf erases its
sectors with the rest of it. A system without the table answers NULL and the app runs without storage: `web/examples/keys.c`
shows the count it keeps, or `NO STORE`.

For compatibility, request `SYS_FEATURE_STORE` revision **1**, check that `size` covers
`save`, then use 256 bytes unless `rev >= 2` and `size` covers `capacity`. Call
`capacity()` only in that case. It returns zero outside the owning foreground app
or when that app has no storage sectors. `APPDATA_MAX` stays 256 for existing source
code; the larger limit is `APPDATA_CAPACITY`. Existing compiled apps keep the same
load/save member offsets. A small load buffer receives only that many bytes.

The 4076-byte limit leaves 20 bytes for the existing sector header. There is no new
flash allocation or permanent RAM buffer. Calls are synchronous: save only changed
data at a quiet point, and measure reception/control latency on hardware before
frequent large saves. The five-second limit remains a ceiling, not a recommended
save interval. Downgrading to revision 1 firmware makes records larger than 256
bytes unreadable; reconnect to the data source or reset that app's saved data.
The key identifies one record format, not a collection of separately stored keys.

The pins feature is the **core's own table of free pins**, and it is short on purpose. Only **PC6** is measured free
(the receive-audio wire may be soldered to it); every other pin — the power hold and switch, both PTTs, the external
flash's select, the BK4819 bus, the LCD, the keypad — is refused, whether or not the build uses it. `claim(pin, mode)`
takes PC6 as an input with no pulls (mode 0) or an output low or high (1, 2); `read()` follows the pin, `write()` only
drives an output, and `release()` puts it back to an input. A claimed pin goes back to that input on leave, eviction
and the power switch too, so a bug in an app cannot leave a pin driving.
`analog_stream(pin, rate, ring, n)` is the wire: PC6, 24000 Hz, into the app's ring (it must hold a block of 32),
filled in the interrupt; `analog_read()` is the last sample, and `analog_stop()` stops it. It is refused if the wire is
already somebody's (FM, another app's `WIRE_*`) or if the app drives the pin. The battery is not an analog channel
here: it stays behind `BATTERY_*`. `PERF_Set(level)` is the clock: level 0 is the system's own, level 1 the FM
receiver's 160 MHz (`FMRX_ClockFast`) with the tick rate set for it. **Level 1 is refused in the shipped build**: the
rate its clock gives the timer is arithmetic (160 MHz / 64) and not a measurement, and the FM radio measures its own
(`bcast.c`); `PERF_FAST_MEASURED` in `io.c` turns it on once a person has measured it. With the level on, it is also
refused while a Bluetooth link is up, while programming, while an update runs and while the wire samples, because each
set the clock up for itself. Both go back on leave, and a programming session, an update or the remote's picture taking
the radio ends the app's pin, stream and clock at once (`IO_LinkTaken`). `web/examples/pin.c` is the example: it samples PC6, MENU switches it to a driven output, EXIT releases it, and a wire another user has says `NO WIRE`; its `APP_MOD` card says the pad is a hardware change.

### Lights

The lights feature is **direct control of the radio's lights**: the flashlight (PB6, the LAMP light), the LCD
backlight (PB7) and the two LEDs (red PR0, green PB9), through `SYS_FEATURE_LIGHT` (`LightFeature_t`). `flashlight(on)`
and `backlight(on)` each switch one on or off, and `led(red, green)` sets both LEDs in one call.

Revision 2 adds `level(light, percent)`, 0 (off) to 100 (full):

| `light` | Dimming |
| --- | --- |
| `LIGHT_SCREEN` | yes, in place of the BRIGHTNESS setting until the app closes |
| `LIGHT_FLASHLIGHT` | yes |
| `LIGHT_GREEN` | yes |
| `LIGHT_RED` | no: any level above 0 is full |

Ask for revision 1 and check `size` before calling `level`, so the app still runs on a system without it:

```c
#include <stddef.h>
#include "app/light.h"

const LightFeature_t *l = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, 1);
if (l && l->size >= offsetof(LightFeature_t, level) + sizeof l->level)
	l->level(LIGHT_GREEN, 25);
```

A dimmed light stays at its level until the app changes it or closes, even when the radio writes to it. The flashlight and
green LED dim on one NRF radio (2026-12-16).

The radio drives the LEDs itself too — red while transmitting, green while the squelch is open — so it can write them
back while an app holds one; set them again when it matters (FKEY does it every tick while the key is down).
`LIGHT_Reset` is the core's: when the app goes (EXIT, eviction, a call, sleep, the power switch) the flashlight and
both LEDs are off and the backlight goes back to the state the core's timer has (on if it was on), so an app cannot
leave it lit past that timer. `web/examples/fkey.c` is the example: it claims the F key, keeps both LEDs on while the
key is held, and puts them out when it is let go.

### Opening another app

`SYS_FEATURE_LAUNCH` (`LaunchFeature_t`, `app/launch.h`). `web/examples/launch.c` shows both sides.

- `open(name, msg, len)` asks for the app whose card says `name`, with up to 24 bytes for it. It is false if that
  app is not installed.
- `read(buf, max, from)`, in `enter()`, gives the length of the message, or -1 if no app opened this one. `from` gets
  the sender's name (17 bytes).

`open` only notes what to open. The app then returns `APPS_EXIT`, its `leave()` runs, and the system opens the other
app. EXIT in that app goes back to the radio, not to the sender. A message is read once.

### Memory channels

`SYS_FEATURE_MEMORY` (`MemoryFeature_t`, `app/memory.h`). `web/examples/memory.c` shows it. Read channels with
`CHANNEL_Load` and `CHANNEL_Next`.

- `save(n, ch)` writes slot `n` (0 to 998). `ch->scan` puts the channel in the channel scan.
- `remove(n)` empties it.

Both are false for a frequency that cannot be saved, on a system built without saving, and while the radio transmits
or is being programmed. Each call erases a flash sector: save when the user asks, not in a loop.

### Zones

`SYS_FEATURE_ZONE` (`ZoneFeature_t`, `app/zone.h`). The app reads the zone names and which channels are in each zone
from the flash itself. This table does not list them.

- `get(side)` is side 0 (A) or 1 (B). 0 means all channels, and 1 up to the count is that zone. Any other side reads as 0.
- `set(zone)` sets the selected side only, as MENU, SCAN, ZONE does. It is false, and changes nothing, when the radio
  has no zones, that side shows a VFO, `zone` is past the count, or the zone has no filled channel. When the side's
  channel is not in the zone, the side moves to the next filled member. The choice is saved the same way as the menu's.

Switch sides on the main screen before setting the other side.

### Screen colors

`SYS_FEATURE_THEME` (`ThemeFeature_t`, `ui/theme.h`). The system's screens draw with ten colors, and the table reads
and writes them.

- `get(role)` is one color, `THEME_BG`, `THEME_BAR`, `THEME_TEXT`, `THEME_DIM`, `THEME_FAINT`, `THEME_ACCENT`,
  `THEME_INFO`, `THEME_RX`, `THEME_TX` or `THEME_WARN`, in the order of the `COLOR_*` macros. Any other role is 0.
- `set(c, 10)` takes all ten, in that order, as RGB565. It is false, and changes nothing, when the count is not 10,
  when `TEXT`, `DIM`, `RX`, `TX`, `WARN`, `ACCENT` or `INFO` is too close to `BG` to read (the sum of the 8-bit red,
  green and blue differences: 300 for `TEXT`, 150 for `DIM`, 200 for the five others; `BAR` and `FAINT` have no
  minimum), when `TEXT` is not at least 90 brighter or darker than `ACCENT` (the menu's selected row) or 100 than `BAR`,
  or `DIM` 40 than `BAR` (brightness is 0.299 R + 0.587 G + 0.114 B), when it is called less than a second after the
  last write, or when the radio is transmitting, updating or being programmed. Each call erases and writes one flash
  sector, so set the colors when the person asks, not in a loop.
- `reset()` puts the defaults back, the same way. It changes the colors only: the font slot stays.
- `font_get()` is the active font slot: 0 for the built-in 5x7 font, 1 or 2 for an installed one.
- `font_set(slot)` chooses it, with the current colors. It is false, and changes nothing, for a slot other than 0, 1
  and 2, for a slot with no valid font, and under the same rules as `set`: less than a second after the last write,
  or while the radio is transmitting, updating or being programmed. Slot 0 is always allowed.
- `font_info(slot, name, w, h)` reads a slot's font without using it: its name (17 bytes, zero terminated), width in
  columns and height in rows. False for an empty slot and for a slot number other than 1 and 2. The radio draws a
  channel name in that font on the main screen when the whole name fits; a font is 1 to 15 columns and 1 to 14 rows,
  with 64 glyphs for `0x20` to `0x5F` and one bit a pixel.
- `sysfont_get()` is the SYSTEM font's slot (revision 3): the font every string drawn through `UI_PrintString` uses,
  the menus, the settings, the status bar, the lists and the big frequency. 0 for the built-in font, 1 or 2 for a slot.
  It is a setting of its own: the same slot may draw the channel name too.
- `sysfont_set(slot)` chooses it, with the current colors and fonts. Only a slot of at most 6 columns by 8 rows can be
  the system font, because every screen's layout assumes the built-in 6 x 8 cell; the glyph is drawn in its top left
  and the rest of the cell is background. False like `font_set`, and also for a slot whose font is larger.

The colors and the two font slots are kept in the radio's external flash and survive a restart. An app that was built into the system, or
installed from the page, keeps the colors it was written with: its own `COLOR_*` are the defaults, not the radio's.
Holding EXIT at power-on starts with the defaults and leaves the record alone.

### The home screen, and the settings

`SYS_FEATURE_MENU` (`MenuFeature_t`, `app/menu.h`). It lets an app be the radio's home screen, as a launcher is on a
phone, and gives it the settings and the scan to build a short menu of its own. SIMPLE HOME, in the apps repository,
is the example (`simplehome/simplehome.c`). [docs/HOME-APPS.md](HOME-APPS.md) has the design.

- **Becoming the home app.** `#define APP_HOME 1` in the source marks the app. On the Apps page such an app is listed in the section **Home screens**, whatever its category says. When it is opened and is not the home app,
  the system asks `SET AS HOME?`; MENU says yes and EXIT no. The app cannot set itself. MENU, SYSTEM, `HOME APP` changes
  it later, or goes back to `NORMAL`.
- **As the home screen.** It opens at power-on, and closing another app returns to it. If it returns `APPS_EXIT`,
  the radio's menu opens, and leaving the menu returns to the app. If the app is deleted or needs a newer system, the
  normal screen is back. `EXIT` held at power-on starts the normal screen for that run, whatever the app does.
- **The settings.** A setting is found by its name: walk `sections()` and `row(sec, r)`, read each with `get(id, &row)`,
  and keep the ids of the names the app wants. The ids do not change between versions. `put` is the same write the web
  page's settings tab does, so a value is checked and saved the same way.
- **Keys.** The home screen has no dual watch, A and B view or key shortcuts of its own: it has what the app draws and
  handles. PTT works as in other apps (`USER_APP_FULL` with `ptt_stays`). The key lock and the held `*` stay the system's:
  `keylock(1)` locks, the held `*` unlocks, and the padlock shows in the top bar.
- **Colors.** An installed app keeps its own `COLOR_*`; to follow the theme, read `theme->get(role)` at each redraw.
- **Check for the table.** An older system answers 0 for `SYS_FEATURE_MENU`: the app should still run, with fewer rows.

### What happens when an app goes

An app that keyed the radio and then left (EXIT, evicted from its place, the power switch, an empty battery) leaves
nothing on the air: the system ends the transmission, closes the FM transmitter and puts the PA off after its
`leave()` returns, whatever the app did or forgot. A transmission an app keyed also ends by itself at the ceiling:
15 s × TX TIMEOUT while that is 1–3, else 60 s, even with TX TIMEOUT off (`APPTX_CEILING_MS` in `src/app/apptx.h`).
The ceiling is the app's only: the radio's own voice PTT, a DTMF sequence, a repeater tail and a call tone follow the
TX TIMEOUT setting alone, exactly as before, so TX TIMEOUT 4–12 still allows 60–180 s. An FM broadcast is not keyed,
and is not cut.

## Examples

Under **Open** on the page, and in [`web/examples`](../web/examples):

| Example | Shows |
| --- | --- |
| HELLO | keys, text, a beep |
| DICE | drawing, random numbers, time without waiting |
| WATCH | borrowing the receiver, levels, bars |
| COIN | three files of C |
| BALL | C++: classes, virtual functions, a template |
| KEYS | the input feature: every contact as a level and as edges, PTT claimed so it does not key the radio, and the fallback when the feature is not there |
| FKEY | the F (#) key claimed: the radio's F modifier is off, both LEDs are on while it is held, and the screen says `# PRESSED` |
| SERIAL | the serial session: reads and writes the cable, MENU sends a line, and `NO SESSION` while programming has it |
| RF | the guarded radio: `APP_RF`, request, prepare, key, why |
| PIN | the one free pin, PC6: sample the wire, drive it from MENU, release on EXIT; an `APP_MOD` card because it needs the pad |

### Our apps

The apps of ours that are not part of the firmware are in **[UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps)**. The Apps page lists them
with the others. Good to read, too. The ideas come from other firmwares; the code is our own (what was looked at: their feature
lists and protocols only).

| App | What | Idea from |
| --- | --- | --- |
| GLASS | hundreds of MHz on one screen, peaks kept; MENU tunes there | PortaPack Mayhem (Looking Glass) |
| LEVEL | lowest, average and highest level; four readings kept to compare antennas | PortaPack Mayhem (Level) |
| SAT | FM satellites with the Doppler followed through a pass that starts when you press MENU; receive only | losehu's UV-K5 firmware |
| MDC ID | unit numbers of MDC1200 radios, with the BK4819's modem; receive only | RT-880 and UV-K5 firmwares |
| P25 | P25 Phase 1 through the receive-audio wire ([RX-WIRE.md](RX-WIRE.md)): finds control channels, follows each call to its voice channel, shows the talkgroup and who talks, plays the voice on the speaker (mbelib, ISC); receive only; in **Hardware mod** | scanners |
| NXDN | NXDN48 and NXDN96 through the receive-audio wire: finds control channels (memory channels or a 450-470 MHz sweep), follows calls, plays the voice on the speaker (AMBE+2 by mbelib, ISC); receive only; in **Hardware mod** | scanners, DSD |
| TONECALL | a tone burst of 1000, 1450, 1750 or 2100 Hz for repeaters; the TX lock counts | RT-890 and 1o11 UV-K5 firmwares |
| CALC | a calculator | PortaPack Mayhem, Flipper Zero |
| METRONOME | 30 to 240 beats a minute | PortaPack Mayhem, Flipper Zero |
| MINES | a game | many |
| BITCHAT | the Bitchat mesh over Bluetooth, between radios and phones: the public chat, private ones, passing messages on; needs system 1.0.7 ([BITCHAT.md](BITCHAT.md)) | [Bitchat](https://github.com/permissionlesstech/bitchat) |
| AES TEXT | **research only, for a dummy load**: encrypted text in servers and channels ([TEXT.md](TEXT.md)) | Discord |
| CW BEACON, ANTENNA, BREAKOUT, DODGE, REFLEX | were part of the firmware up to 1.0.7 | F4HWN's UV-K5 firmware (beacon, Breakout) |

BITCHAT and BREAKOUT were used on a radio; the others were not. `python tests/extra_host.py` checks MDC ID's decoder and SAT's sums; `node tests/userapp_host.mjs --emu`
opens and uses each in the emulator; `node tests/bitchat_host.mjs` plays phones, radios and the air for BITCHAT; `node tests/text_emu.mjs` uses AES TEXT in the emulator.

### How P25 reads P25

| What | How |
| --- | --- |
| The signal | the receive-audio wire ([RX-WIRE.md](RX-WIRE.md)): the radio chip's demodulated audio, read 24 000 times a second by the system (`WIRE_Start`, Timer 1's interrupt), so all four levels are there |
| The decoder | `c4fm.c`, the same as P25 FM's: the sync by correlation, the NID, the control channel's messages through their trellis code, voice frames, link control and encryption sync |
| The control channel | `tsbk.c`: the site says its bands (IDEN_UP), so each grant's channel number becomes a frequency without a list to type |
| In a simulation (`python tests/p25_host.py`) | 90 of 90 messages from 14 dB signal to noise up, upside down too, the network, site and four calls on the right frequencies; nothing from 20 s of noise |
| Voice | the frames go to a PC over the cable (`!app p`); the radio doesn't make the sound (ROADMAP 3.12). Encrypted calls are marked and not decoded |

Sites and talkgroup names go into `systems.h` in a copy of your own.

## When something goes wrong

| What you see | What it is |
| --- | --- |
| `apps can't use this one` | the function isn't in `modules.def`; look for another way, or open an issue |
| `... is in two of the files` | two files have a function or variable of that name: make it `static`, or keep one |
| `declaration requires a global constructor` | see [Several files, and C++](#several-files-and-c) |
| `too many variables` | more than 1,536 bytes; for big tables write `static const` (they stay in flash) |
| `no room for ...` | delete an app on the Apps page |
| `DELETE ...` when you open it | an app of the main flash is where this one runs: delete or move that one on the Apps page |
| `UPDATE THE SYSTEM`, `APP IS DAMAGED` when you open it | it needs a newer system / install it again |
| an app of the site is `in the way`, or yours is | two apps want the same place; delete one |
| `needs the newer system` | update the system on the Apps page |
| the app hangs the radio | switch it off and on, then delete the app. Apps only run while they are open |
| the radio doesn't start any more | hold PTT-A and `=` at power-on and do a full cable update ([TESTING](TESTING.md)). Installing an app can't write to that part |

Open **Details** under the buttons for the compiler's and the radio's own words.

## Is it safe?

The page only sends what you built. The radio asks before it writes, checks every byte, and can't write to the update mode, the
calibration or the settings while installing an app. But **an app that runs can do anything the firmware can**, and nobody has
looked at yours. Don't install one you can't read. NRF and NRFB radios take the same app; the page builds it for the
radio that is connected. On a system with room for apps in the external flash it goes there, on an older one into a free place of
the main flash.

## Share it, and install other people's

Put the `.c` (or `.cpp`) file in a public GitHub repository. Others paste its link on the [Apps page](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps)
under *Apps from other people*, and get a card for each app, with Install, Update, Delete and the code.

- Any `.c` or `.cpp` file with a `USER_APP` line is an app, in any folder; there is no list to keep. Up to 60 files (our own apps repository has no limit), GitHub only.
- An app of several files is a folder with a `manifest.json` that lists them, the one with `USER_APP` first: `"sources": ["big.cpp", "part.cpp", "part.hpp"]`.
- A folder of its own with a `manifest.json` next to the source works too: name, title, version, author, category, description and the like
  are in there instead of in the source ([the keys](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps#an-apps-folder)).
- The link can be one folder of one branch: `https://github.com/you/radio/tree/main/apps`.
- The first comment of the file is the text on the card: `// DICE: MENU rolls two dice.`
- **Raise `APP_VERSION` with every change.** Sync offers an update when the repository's version is higher than the one in the radio.
- A name one of the site's apps has can't be installed. Two repositories with the same name: the one added first counts.
- A link that fills in the box: `https://megathelegend.github.io/Open-UV5R-Mini/remote.html?add=you/apps#apps`.

The page reads GitHub straight from the browser and keeps what it found there. It looks again once a day, or when you press Sync.
GitHub allows 60 such requests an hour for one address; a repository takes two.

## Into the project

A good one can become one of ours: open a pull request in [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps). The few that belong in the
firmware itself go to `src/app/`, with a line in `modules.def` (`python tools/mkapi.py`), `features.mk`, `apps.h`, `loader.c` and
`web/lib/appinfo.js` (look at how HAM REF is done); the main flash has room for two small ones.

## For developers

`web/make.js` is the page, `web/lib/userapp.js` the build: it takes the compile and link commands of the WEATHER app from the
version's own Makefile and puts other files and another place in. An app of several files is one text with `//@file name` lines everywhere on the page
(`web/lib/appfiles.js`); they are compiled with `-flto`, and C++ with a small header of the page's own, so that it works with versions from before C++. Ids 30 to 39 (BUTTON MAP ends at 39) and then 64 to 95 are those of apps that
are not in a build; the page picks a free one and writes it into the header. With a shelf ([PATCH-UPDATE](PATCH-UPDATE.md)) it links
once, for the run slot. Without one it links twice, first for the size, and picks a place that no site app wants, then one of an app
that is off by default, then any free one. It builds against the newest version whose interface the radio has. `node tests/userapp_host.mjs` builds the
examples with the site's compiler (`--emu`: and puts one into the built image in the emulator); `node tests/input_emu.mjs`
opens KEYS in the emulator and checks what a claimed key does (`web/examples/keys.c`); `node tests/oldapps_emu.mjs`
builds every app of the apps repo and opens and leaves each one in the emulator, which is what a change to this
interface has to keep working. Repositories: `web/sources.js`,
`web/lib/repos.js` (`node tests/repos_host.mjs`), `web/lib/ownbuild.js`.

## In the background

An app that calls `APP_Background` is made for the big run slot (system 1.0.18), so another app opened meanwhile doesn't end it. `APP_Background(tick)`, called from `leave()`, keeps an app going after EXIT (a system after 1.0.5; `#define APP_NEEDS "APP_Background"`). The system calls `tick(true)` each
tick, and `tick(false)` once when the app has to let go of Bluetooth; `tick(true)` again afterwards. At most 256 bytes of the app's RAM are kept, and the
system puts them in place for each call, so nothing that runs at other times (Bluetooth's callbacks) may use the app's variables: they find theirs
through `gBtRaw.own`. Another app that calls `SCRATCH_Get` ends it; it is started again (`enter`, `leave`) once no app is open. Opened again, `enter()` finds
the RAM as it was. One app at a time; it returns false if it can't. `APP_Notify()` from there also shows the envelope. [BITCHAT](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/tree/main/bitchat) does all of this.

### A mode for MODULATION

An app with `#define APP_MODE 1` is offered in MODULATION after AUTO, FM, AM and USB, under its name. When a side is set to it, the
main screen shows the name instead of FM, and the system runs the app on that side's frequency.

One app can offer several modes: `#define APP_MODES "NXDN48,NXDN96"` (a system from 1.0.16, `#define APP_NEEDS "gAppModeIdx"`).
Each name is its own row in MODULATION. Up to 4 names in capitals, 12 characters at most each, 18 in all counting one more for
each. When the app starts as a mode, `gAppModeIdx` says which one was picked (0 for the first). The builder puts the names into
the module's header (`src/module/map.h`, `ModHead_t` modes), so the system can list them without loading the app. A channel keeps
the mode it was saved with, the VFO too.

1. `enter()` is called with `gAppMode` set to the frequency (10 Hz units; 0 when the app is opened the usual way). The radio is already
   tuned and stays the system's: get ready (`WIRE_Start` and the like) and return.
2. `leave()` follows at once: call `APP_Background(tick)` there. The app's RAM stays in place the whole time (there is no app on the
   screen), so interrupts may use it, and there is no 256-byte limit.
3. `tick(true)` comes each tick on the main screen; `tick(false)` once at the end: let go of everything and call `RADIO_Apply()` if you
   changed the chip's registers.

It ends when another app opens, the side, its mode or frequency changes, or the radio sends, scans or dual-watches, and starts again
within 3 s once that is over. Each side's mode is kept in the external flash.

There is no screen of its own while it runs: `APP_ModeSay(text, color)` puts one short line (21 characters, in capitals) on the main
screen's bottom for 8 s, as other radios show who talks or an APRS station. Say it once per thing heard, not on every frame:
`TG 1201 FROM 4417`, `GRP 3 ENCRYPTED`, `W1AW-9 12.3MI NE`, `MSG FROM W1AW-9` (with `APP_Notify()` for the envelope). Needs
`#define APP_NEEDS "APP_ModeSay"` (system 1.0.12). Anything the mode sends waits until the channel is clear (`RADIO_Carrier()`).

The same shape in every mode app: `vm_start()` from `enter()`, `vm_tick(run)` given to `APP_Background` in `leave()`, `vm_end()`
for `tick(false)`, `vm_regs()` every 250 ms for the chip registers the mode needs (the system may set them back), `vm_who()` for
the line. APRS (in this repository, `src/radio/aprs.c`), P25 and NXDN do this.

## Adding an API entry

The jump table is append-only. To add one:

1. Append a `fn NAME` line at the end of the `fn` list in `src/module/modules.def`; never insert it in the middle and never move an existing line. A rename is `fn NAME=TARGET`.
2. Put the function's implementation in `src/`, and add it to the app-facing list only if it is meant to be supported.
3. Run `python tools/mkapi.py --check`. A new entry passes and says "a release step is due"; a moved, renamed or removed one fails.
4. At release time run `python tools/mkapi.py --release`; nothing else writes `tools/api.baseline`.
5. Document it here, or list it as frozen below, and run `make check`.

## Frozen calls

These can be used by any app. What they do not have is a promise: their arguments or behaviour may change in a
later major version of the interface. The 179 names below are frozen; the other 36 exports, named above, are kept
as they are. No function is removed, and API_MAJOR is still 1.

- `APPS_PutInt`, `APP_AprsConf`, `APP_Channel`, `APP_ChannelMode`, `APP_ChannelName`, `APP_CopySave`
- `APP_Heard`, `APP_HeardClear`, `APP_HoldSaves`, `APP_OwnSide`, `APP_SetAprsConf`, `APP_SetChannelMode`
- `APP_Side`, `APP_Step`, `APP_TuneChannel`, `APP_TxRefused`, `APP_Vfo`, `AX25_BuildUi`
- `AX25_ParseCall`, `AX25_ToText`, `BATTERY_Millivolts`, `BATTERY_Raw`, `BK4819_CssScanRead`, `BK4819_CssScanStart`
- `BK4819_GetRSSI`, `BK4819_ReadRegister`, `BK4819_WriteRegister`, `BTPAIR_Enter`, `BTPAIR_Key`, `BTPAIR_Leave`
- `BTPAIR_Tick`, `BT_Backend`, `BT_Caps`, `BT_GetAddress`, `BT_Init`, `BT_IsAvailable`
- `BT_IsConnected`, `BT_LeAdvStart`, `BT_LeAdvStop`, `BT_LePoll`, `BT_LeScanStart`, `BT_LeScanStop`
- `BT_Send`, `CALIB_Present`, `CHANNEL_Load`, `CHANNEL_Next`, `CRASH_Restarted`, `CRASH_Safe`
- `FLASH_Read`, `FSKRX_Poll`, `FSKRX_Start`, `FSKRX_Stat`, `FSKRX_Stop`, `MON_BtReceive`
- `MON_Event`, `MON_Line`, `MORSE_DecReset`, `MORSE_DecTick`, `MORSE_DecWpm`, `MORSE_SendStart`
- `MORSE_SendTick`, `PROGRAM_BtReceive`, `PROGRAM_PollBt`, `RADIO_CwKey`, `RADIO_SendAfsk`, `RADIO_State`
- `RADIO_TxTone`, `RADIO_TxToneOff`, `RADIO_TxToneSilence`, `SYSTEM_DelayMs`, `SYSTEM_DelayUs`, `SYSTEM_Ms`
- `SYSTEM_Raw`, `SYSTEM_TicksPerSec`, `TEXT_End`, `TEXT_ModeName`, `TONE_Format`, `TONE_FromCtcss`
- `TONE_FromDcsWord`, `TONE_Kind`, `TXLOCK_Mode`, `TXLOCK_ModeName`, `TXLOCK_Region`, `TXLOCK_RegionName`
- `UI_FormatDec`, `UI_FormatFreq`, `UI_FormatHex`, `UI_GameCell`, `UI_GameFrame`, `UI_GameScore`
- `UI_InfoDraw`, `UI_MenuDraw`, `UI_MeterDraw`, `UI_PrintPadded`, `UI_SpectrumBar`, `UI_SpectrumFrame`
- `UI_SpectrumPeak`, `UI_TitleBar`, `VERSION_Build`, `RADIO_StepAt`, `RADIO_StepN`, `FSKRX_Inverted`
- `FSKRX_Raw`, `FSKRX_SetSync`, `BTLE_Reports`, `ST7735S_SetWindow`, `ST7735S_PushPixel`, `ST7735S_End`
- `APP_TimerSet`, `APP_TimerGet`, `EXTFLASH_Read`, `BK4819_TakeFlags`, `NAME_Set`, `STORE_Put`, `ll_hci_create_conn`
- `ll_hci_create_conn_cancel`, `ll_hci_disconnect`, `BT_Raw`, `CRYPT_Sha256`, `CRYPT_Hmac`, `CRYPT_EdKey`
- `CRYPT_EdSign`, `CRYPT_EdCheck`, `CRYPT_X25519`, `CRYPT_Seal`, `CRYPT_Open`, `FMRX_Open`
- `FMRX_Close`, `FMRX_Tune`, `FMRX_Rssi`, `FMRX_SetVolume`, `FMRX_BeepPrepare`, `FMRX_Tap`
- `WIRE_Stop`, `WIRE_On`, `WIRE_Count`, `WIRE_Filled`, `FMRX_PcmStart`, `FMRX_PcmPut`
- `FMRX_PcmQueued`, `FMRX_PcmStop`, `AUDIO_Start`, `AUDIO_Stop`, `AUDIO_On`, `MODULES_Head`
- `MODULES_Row`, `SCAN_Active`, `SHELF_Free`, `TASKS_Mem`, `TASKS_Go`, `APP_FmKhz`
- `APP_FmVolume`, `APP_SetFm`, `BCAST_ClockCheck`, `FMDIAG_Last`, `FMDIAG_Live`, `FMDIAG_Open`
- `FMRX_Stereo`, `FMRX_ToneFill`, `FMRX_TooFast`, `RDS_CallSign`, `RDS_Info`, `RDS_Poll`
- `RDS_PtyName`, `UI_FmDraw`, `UI_RdsDraw`, `FMTX_Close`, `FMTX_Key`, `FMTX_Open`
- `FMTX_RateHz`, `FMTX_Second`, `FMTX_SetAudio`, `FMTX_SetPower`, `FMTX_Tune`
- `SYSTEM_SetTicksPerSec`, `SYSTEM_WatchdogClear`, `EXTFLASH_Program`, `WIRE_Start`
- `ll_hci_create_conn`, `ll_hci_create_conn_cancel`, `ll_hci_disconnect`, `le_hci_send_acl_packet`
