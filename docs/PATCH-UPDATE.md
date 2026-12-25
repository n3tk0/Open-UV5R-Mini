# Updates in parts: apps and system patches

Single apps, or the whole system as a patch, go into a **running** radio over the cable (115200) or Bluetooth, without
PTT-A + `=`. The full cable update stays as it is: for the first install, for another flash layout, for going back to
stock and for repair.

**Status:** apps and system updates have gone into one radio this way (Sean's, since 2026-11-29, layout 3). The shelf is tested on the PC and in the
emulator only. What is left to try: [testing.md](../testing.md).

## Changing switches

On the Apps page, under System, **Radio options** shows the `features.mk` switches of the chosen version, ticked as the
radio was built (from the code in its build name, or this browser's own build of it). **Save and send** builds that
version with the choices and sends what changed, as Update system does. It lists what the flash page's Features
section lists (`web/lib/switches.js` draws both); apps are added and removed on the Apps page itself.

## The image's parts

All in the stock app slot, `src/module/map.h`. Flash address = address − `0x01E00000` + `0x4000`
(`flash.bin`, with the app area at its `0x3000`, sits at flash `0x1000`).

| Part | Address | Room | Written by |
| --- | --- | --- | --- |
| Core | `0x01E00100`–`0x01E06000` | 24 KB (13 KB used) | the full cable update only |
| System | `0x01E06000`–`0x01E52000` | 304 KB | the core, from a patch |
| App modules | `0x01E52000`–`0x01E69000` | 92 KB in 46 units of 2 KB, 16 KB of it the run slot | the running system |
| … its run slot | `0x01E56000`–`0x01E5A000` | 16 KB: the app of the external flash that was opened last | the running system |
| Journal | `0x01E69000` | 4 KB | both |
| Spare sector | `0x01E6A000` | 4 KB | the core |
| Big run slot | `0x01E6B000`–`0x01E77000` | 48 KB | the running system |
| Stage (the patch waits here) | external flash `0x0CA000`–`0x100000` | 216 KB, after a marker sector at `0x0C9000` | the running system |

This is layout 4. Layout 3 had a 204 KB system and its stage in the chip's flash. A radio goes from 3 to 4 with one full
cable update. Apps in the external flash built for layout 3 keep working if they carry their list of addresses
(1.0.19 and later); the radio moves them as it copies them in. Not tried on a radio.

- **The core** (`src/core/`) runs first at power-on: PTT-A + `=` → the cable update mode; then a waiting patch; then
  the system, if its header is good and it is this kind of radio's. Otherwise the update mode. The update mode is in
  the core **and nowhere else**, and nothing in the radio can write the core: `WRITABLE` in `src/driver/flash.c` leaves
  it out in both builds, `fl_ours` in the core a second time, and `tests/flasher_guard.py` checks it.
- **The system**: radio, screens, drivers, the FM radio. Linked for `0x01E06000`, with a header (`OUS1`: layout, kind,
  entry, interface version, build name).
- **App modules**: each app is linked alone for its own place, with a header (`MOD1`). The loader
  (`src/module/loader.c`) finds them at power-on. An app that isn't there isn't in the menu.
- **Deleting an app.** EXIT held on an app in the APPS or BLUETOOTH menu asks `DELETE?`; MENU deletes it
  (`UPD_Delete`), from the main flash or the external flash, without a restart. A built-in app goes too: it is only
  the copy the image carries, and what the system needs of it (FM RADIO's receiver, RDS and the VFO's WFM) is in
  the system.
- **Getting one back.** A full cable update puts the built-in apps back; so does **Install** on the Apps page, then **Apply**, when the chosen version has it as an app (FM RADIO is one); or over the cable alone, `python tools/radio_update.py apps --port COM5 --image build/fw/firmware.bin --only "FM RADIO"` (the radio asks, MENU, then it restarts).

A small app takes one unit and may share its 4 KB flash sector with one other small app; a bigger one has whole sectors.
Writing a small app rewrites its sector with the neighbour's bytes as they were. A power cut in that moment can lose
both small apps, never leave half of one. Small apps fill the room from the start, big ones from the end, so a new app
at the end of `modules.def` moves none of the others.

### The shelf: apps in the external flash

The apps of a build are in the main flash. Apps put in later go into the external flash (`src/module/shelf.c`), so that the main
flash keeps room for the system and new built-in apps. (Sean asked, 2026-11-30.)

| | |
| --- | --- |
| Where | `0x100000`–`0x200000`, 4 KB sectors. Blank on the radio whose dump was looked at; if it isn't, the radio says `memory in use` and leaves it alone until its owner erases it (below) |
| First sector | `UV5R-MINI APPS1`: it is ours |
| An app | whole sectors: a page with its header (`ShelfHead_t`, written last, with a CRC), then the image as a module |
| How many | 32, 1020 KB |
| Kept for other things | `0xC9000`–`0x100000`, 220 KB, for data of features to come |

**An area that isn't ours.** Another firmware can leave data there. One NRFB radio had 30 sectors of it (2026-12-21): another
firmware's overlay modules (`OVL2` at the start of each, 32 KB apart from `0x140000`), and its settings and FM presets near
`0x1A7000`. Open never writes the area without its mark, so such a radio says `memory in use` for every app. Its owner can
erase it (`SHELF_Clear`):

- When an install says `memory in use`, the Apps page says in plain words that old data from another firmware is in the
  way, and has **Erase the old data** behind a warning and a tick box. `tools/radio_update.py scan`, `save FILE` (a copy,
  for the curious: nothing writes it back) and `clear` are the same for the command line.
- The radio asks on its own screen, ERASE, with a warning. Only MENU pressed on that screen allows it: not a yes to an update
  before it, not PC INSTALL, not a key sent over the link.
- The radio erases only the sectors in use, and only when there are as many as the page saw (`changed: look again`).
- It refuses a chip without the expected ID (`no memory`), and one whose used sectors show the first megabyte again
  (`memory wraps`): on such a chip the erase would hit the channels, the settings and the calibration.
- The mark is written last. With the power gone part-way, the area is still not ours, and the erase can be done again.
- It can't be undone. On a radio that never had another firmware, the data could be the stock firmware's.

The CPU can't run code from there. Opening an app copies it into the **run slot** and runs it from that, in well under a second by the
flash's data sheet; it stays there, so the same app again costs nothing. Every such app is linked for the slot (`MOD_F_RUN`) and uses
the RAM the apps share, so all of them fit, one at a time. An app that goes on in the background (BITCHAT) is ended when another one
needs the slot, and started again when no app is open.

- An update keeps the app's data sectors (the same number and name).
- The old copy of an app goes only after the new one is whole: with the power gone at any step one of them is there. The
  exception is an update that only fits over the old copy: the old one goes first. When there is no room even then, the
  update is refused and the old app stays.
- The image's CRC is checked before it is copied, and again as the CPU sees it.
- After the copy the CPU's cache is told to forget the slot (`FLASH_DropCache`, [RE-NOTES](RE-NOTES.md)).
- In the menu, BUTTON MAP (ids up to 39) and TASK MANAGER (with a `+`) they are like the others.
- An app of the main flash that still sits in the slot, from before there was one, stays and works, and the others say `DELETE NAME`.
  The Apps page moves ours out of there (**Move**).

**Big apps.** An app over 16 KB (up to 48 KB) runs from the **big run slot**: the first 48 KB of the stage (`MAP_BIG`). The page links it
for that place when it doesn't fit the run slot; the radio tells the slots apart by the size alone. Built-in apps sit right after the
run slot, so it couldn't simply grow, and the stage is empty except while a system patch is on its way.

- It comes in a page at a time, straight into the external flash (`SHELF_Begin`, `SHELF_Page`, `SHELF_End`): the RAM buffer takes 16 KB.
  The CRC is checked as it is in the external flash, then its header is written; the old copy goes after that, as above.
- `sys` (a system patch arriving) first ends whatever runs from the slots, since it erases the stage.
- It isn't opened while the journal holds a patch that is neither done nor given up (`UPDATE WAITING`): the core's copier reads the stage then.
- Systems from before say `@shelf` without `big=` and `blen=`; the page then says the app needs a newer system.

**Anywhere (1.0.19).** The run slots became a cache: every 4 KB sector of the modules area that no app of the main flash uses, and
the big slot while no patch needs it. An app can run from any of them.

- The page links an app for its run slot as before, but keeps the linker's relocations (`--emit-relocs`). It appends the places
  whose address changes when the app moves: an address of the app itself (in a word, or loaded by `li.u32`), and a call out to
  the system. Each is one word: the offset, with the ELF type in the top byte. Their number is in the header's `relocs` (`web/lib/userapp.js` `withRelocs`).
- The radio changes those places as it copies the app in (`module/shelf.c`), and then writes a stamp after it: which app, the CRC of
  the copy, and a count. At power-on the loader finds the copies again, so an app is written to the main flash only when no good
  copy of it is there.
- A new copy goes to the first free place after the last one written. The writes go round the whole cache, so no sector wears
  out first. When there is no free place, it goes where it pushes out the fewest apps, and the ones unused longest. An app going on
  in the background is never pushed out.
- Apps built before 1.0.19 have no list and run only where they were linked. Installing one again from the Apps page makes it movable.
- `@shelf` says `cache=1`.

**A whole system must fit the stage.** A system patch that can't build on the radio's old system carries all of it, deflated. In 1.0.19 that grew past the 140 KB stage, so TASK MANAGER became a module of the main flash (`app/taskman.c`, id 40; its system part is `app/tasksys.c`) and more files are built with `-Oz` (the Makefile's `SMALL`). `tests/updater_host.py` checks it. **2026-12-05: over again** — the whole system deflates to 147,231 bytes in a release build (147,597 with the debug switches) against the 143,360-byte stage, so a radio running an unknown build needs the full cable update. A patch from the image a radio ran a day earlier was 25,115 bytes and fits.

**The page rebuilds the system it is patching.** The pages kept the images this browser built (`web/lib/buildcache.js`) and nothing else, so a radio flashed elsewhere (a release, another browser) had to be sent the whole system, and the full cable update was the only way in. `runningSystem()` (`web/apps.js`) now builds the version the radio's build name names, with that version's `features.mk`, and uses it as the base when its system checksum is the one the radio reports. The same sources and compiler stand behind a page-built and a rebuilt image, so the two agree; a dirty build, another switch set or anything the site cannot name still falls back to the whole system. A page build is named after both, `v1.0.21-web-4f2a9c1d` (versions.js `buildName`), the last part the compiler's id: a radio built by a compiler this site does not publish says so in its name, and `runningSystem()` then says which one it is missing instead of building a near-copy that cannot be patched. The name is part of the image (`gSysBuild`, the `.syshead.build` section), so the rebuild is built with the radio's own name, not today's: a radio flashed before names carried the compiler (`v1.0.21-web`) is rebuilt as `v1.0.21-web`, or the one string would change the checksum (d80b348: `d80b348-web` is `FB692963`, `d80b348-web-9269a36c` is `83062D51`). Measured 2026-12-05: v1.0.21 to the newest commit is a 30,138-byte patch against the 143,360-byte stage (51 sectors, every one of them changed).
The name also carries the switches, `-c<hex>`: one bit per switch in `features.mk` order, two for `REGION`, each the value the build was given (the default when it was not changed) (`web/lib/cfg.js`; the Makefile computes the same code in `CFG_HEX`, so a build made with `make` names its switches too). A radio flashed from another browser or another computer is therefore rebuilt with its own switch values, not this page's defaults. A radio whose name predates the code (`v1.0.21-web`) still falls back to the version's `features.mk`.

### When the whole system won't fit

Whole-system patch, release build, 2026-12-05. The packer is already the page's `cheapest`, and the window is `PATCH_WINDOW` (8 KB) in the core, so the deflate can't be made smaller.

| Build | Bytes | vs the stage |
| --- | --- | --- |
| as built | 147,231 | +3,871 |
| `--icf=all` | 147,105 | +3,745 |
| `-Oz` on every file | 146,907 | +3,547 |
| both | 146,661 | +3,301 |
| LTO, the app/UI/radio/module code | 147,483 | +4,123 |
| LTO, all but the timing-critical drivers (1) | 147,216 | +3,856 |
| LTO, everything | 143,062 | -298 |

(1) `driver/system.c` (the calibrated delay loop), `driver/wire.c`, `driver/st7735s.c` (bit-banged), `platform/jl_sdk/fmrx.c`, `fm_glue.c`.
The three LTO rows also grow `.bss` (+16, +160 and +48 bytes as the linker reports): none of them links with the RAM as it is.

Only the last fits, and only by recompiling the bit-banged drivers and the calibrated delay loop into their callers; it leaves 298 bytes. So there is no safe cut. Nor is there 6 KB that isn't a feature: the FM radio is `fmrx` 4,583 + `fm_glue` 1,798 + `rds` 3,628, the apps' crypto `crypt` 6,648, the updater 8,753, the remote's `monpic`+`remset`+`monitor` 7,112.

**Change instead, in order:**

1. The release check patches from the released images. The page patches from the image a radio runs, rebuilding that version when its own cache has no copy of it; an unknown build keeps the cable update that already exists. (The check is `tools/devtool.py`'s strict build, which is not in this repo. The rule itself is `tools/mkpatch.py`'s `make`: it refuses a patch over `STAGE_LEN`; `tests/updater_host.py` runs the whole-system path.)
2. A layout 4 with a 176,128-byte stage:
   - The modules area ends at `0x01E4A000`, with the 33 `gap` lines gone from `modules.def` (with them the area is exactly full and `tools/mkapi.py` refuses a smaller one): 34 units, weather, heard and sysinfo before the 16 KB run slot, taskman and fmradio after it (`0x01E47000`, `0x01E48000`), and 17 free units (34 KB) for the cache. The journal and the spare sector take `0x01E4A000` and `0x01E4B000`; the stage is `0x01E4C000`–`0x01E77000` (+32 KB), its big-run slot `0x01E4C000`–`0x01E58000`.
   - The 32 KB above `0x01E4A000` is the journal (4 KB), the spare sector (4 KB) and the stage's first 24 KB; the old journal and spare are stage too. With the gaps gone, an old main-flash app has no place kept for it: the first patch or a cache write takes it (all of them are in the apps repo). The system then fits with 28,897 to spare.
   - If the old apps must keep their places: the journal and the spare sector in the core's unused tail (`0x01E04000`, `0x01E05000`; the core ends at `0x01E0355C`) give a stage of 151,552 (`0x01E52000`–`0x01E77000`), 4,321 to spare, with the core's write guard reaching those two sectors and no further.
   - Either way `map.h` changes in the core too, `tools/mkpatch.py`'s `STAGE_LEN` follows it and `tools/mkapi.py` places the apps again: one full cable update for every radio.

### The interface between system and apps

`src/module/modules.def` lists the functions and variables an app may use, and each app's units and RAM;
`tools/mkapi.py` makes the rest (`make check` sees that it is up to date). Functions go through a table of 4-byte jumps
at `0x01E06080`, variables sit at fixed RAM addresses (`0x14000`), so an app built today runs on a later system with
the same **major** number. Add new lines at the end; raise `major` when an argument or a shared struct changes.

Every app has a version (`1.0`) in `modules.def` and in its header. The Apps page and TASK MANAGER show it, and an update
is a higher number, not other bytes: two compilers make different bytes from the same source, and a radio was asked for
the same update again and again (Sean, 2026-11-28). `src/module/appver.txt` has each app's version with a checksum of its
source; `make check` fails when the source changes and the number doesn't. Apps from before there were numbers (0) are
compared by bytes, and not at all when the radio's system is as new as the site's version.

Apps with nothing to remember share one RAM area, cleared when the app opens; the others have a few bytes of their own.
All of it is at `0x2A900`–`0x2BDC0`.

## Does the bootloader allow it?

Yes, by its code. Stock's `uboot.boot` was decrypted (key `0xFFFF`, one bank, loaded at `0x4000`, its data CRC
matches) and read: `sub_00004D8A` checks the flash header's CRC16, the `app_dir_head` entry and the 30-byte entry of
`app_area_head` (flash `0x3000`), takes the run address from it and jumps. **It never checks the app's data CRC.** So
the slot's bytes may change; flash `0x3000` (the head) is never rewritten.

## What happens

1. The page or tool asks what is in the radio (`!up info`) and compares.
2. `!up ask` puts **UPDATE AVAILABLE** on the radio's screen. Nothing is written until MENU is pressed **on the radio**
   (the key matrix is read; keys sent over the link don't count) with the battery at 20 % or more. No transmitting
   during it.
   The page sends what is new with it: `web/lib/news.js` for the system (by date), `news` in `web/lib/appinfo.js` for an app
   (by version).
   PC INSTALL (hidden menu, power on with `=` held; ASK unless changed) set to APPS: over the cable, an app for the
   external flash goes in without MENU. Then any program on a PC with the cable in can put an app on the radio, and an
   app is code that runs with everything the radio can do. APPS+SYS lets in the system and apps of the chip's flash too
   (a bad system can need the full cable update; the core and its update mode are never written). Deleting and
   Bluetooth are always asked; with APPS so are the system and the chip's apps. Only the radio's own keys change the setting; it is not in the Tools tab.
   The radio's screen stays on from the question to the restart (a question nobody answers: 2 minutes).
3. An app: received whole in RAM, CRC and header checked, then it is written and read back, the header page
   last. A power cut leaves at worst no such app (nor its neighbour in the same sector).
4. The system: the patch goes to the stage; the radio unpacks it once without writing and checks that the result is
   exactly the new system; only `!up done` writes the journal. Then the radio restarts.
   Apps that need the new system may come in the same go: they wait for it, and the loader looks at each again at
   power-on. So the system and every app are one MENU press and one restart.
5. The core checks it all again, then makes one 4 KB sector at a time: into the spare sector, mark, into place, mark.
   A power cut anywhere goes on at the next power-on.

If a patch can't be finished (flash worn out), the radio shows UPDATE FAILED and starts the cable update mode.

A new system that starts and then crashes: hold PTT-A + `=` at power-on and do a full cable update.

## The patch

Raw deflate, 8 KB window (`src/patch/patch.h`). Steps, one sector each: new bytes, copies from the old system, and
copies with differences (most calls only shift a little). Copies may only read sectors not replaced yet. The whole
system without the old one was about 131 KB when this was written; on 2026-12-05 it is over the stage (the paragraph
above).

| Change (real builds, PC) | Size |
| --- | --- |
| One app changed | that app, 1 to 9 KB |
| One number in the system | about 0.3 KB |
| One extra call | about 5 KB |
| Several features | 15 to 25 KB |
| Whole system, old build not known | over the stage on 2026-12-05 (the paragraph above): the updater refuses it and the full cable update is needed |

## The commands

On the remote's link (`src/app/monitor.c`), in builds with `ENABLE_REMOTE`. Every command ends with `@ok` or `@err`;
`@up ...` before it says why. Numbers are hex.

| Command | What |
| --- | --- |
| `!up info` | `@sys kind= layout= api= sum= end= stage= batt= build=`, then `@mod ADDR ID SIZE CRC NAME` and `@ver ID VERSION` (`0102` = 1.2) for each app; with an external flash `@shelf run= len= free= of= max=` (free and of: 4 KB sectors) and `@xapp ID VERSION SIZE CRC SECTORS NAME` for each app there |
| `!up ask SYS N LABEL` | the question on the radio's screen; a label `DELETE NAME` or `DELETE APPS` makes it about deleting |
| `!up note TEXT` | after `ask`: one more line of what is new, shown under the question (UP and DOWN scroll) |
| `!up state` | `@up idle`, `ask`, `go`, `no` or `busy` |
| `!up mod ADDR LEN CRC` | an app comes |
| `!up sys LEN CRC OLD NEW STEPS KIND LAYOUT` | a system patch comes |
| `!up d OFFSET BASE64=CCCC` | data, with the low half of its CRC32; `@up want OFFSET` after a lost or damaged line |
| `!up end` | check it, and write it if it is an app |
| `!up rm ADDR` | take an app out; it leaves the list only once the flash is seen to be empty there |
| `!up xmod LEN CRC` / `!up xrm ID` | an app for the external flash comes / take one out of it |
| `!up xscan` | the apps area: `@xscan ours`, or `@xscan used=N` and `@xmap` (64 hex digits, a bit for each sector in use, the first sector in the top bit) |
| `!up xread ADDR [LINES]` | the apps area only: up to 16 lines `@xr ADDR BASE64` of 96 bytes |
| `!up xclear N` | after `ask` with a label `ERASE ...` and MENU on the radio: erase the N sectors in use, then write the mark |
| `!up look` | for a radio where writes do not stick: `@flash` (chip id, status, controller registers) and an `@unit` line wherever the flash, the memory window and the app list disagree (`tools/radio_update.py look`), `@diff` where they differ in the system or an app, `@try` what two unused sectors hold |
| `!up try` | after MENU on the radio: erase and write those two sectors, with the flash's answers |
| `!up done` / `!up bye` | restart with it / forget it |

## Using it

- **Web page**: the Apps page ([WEB-FLASHER](WEB-FLASHER.md)). On connecting, if the site has a newer
  version than the radio's build, or updates for its apps, the radio shows the question. The page keeps the systems it built in the browser,
  so a later update from one of them sends only what changed, with the same switches.
- **PC**: `python tools/radio_update.py info|apps|system|all|remove --port COM5 --image build/fw/firmware.bin
  [--from OLD.bin]`. Over Bluetooth, `tools/ble_serial.py` and `--port socket://localhost:PORT`.
- **The cable on another computer**: `tools/cable_bridge.py` (its first lines say how), then `--port socket://localhost:5006`.
- **Bluetooth**: BLUETOOTH on in the radio's menu, so the link is there on every screen.
- **On the radio**: deleting an app is done as **Deleting an app** above says (the radio's own MENU key;
  battery at 20 % or more). The menu shows each app's version under OPEN.
- **A whole system that would not fit** is packed again with the slower packer (`cheapest` in `web/lib/patch.js`, 1 % smaller;
  `mkpatch.py` uses it through node). If it still does not fit: more `-Oz` (Makefile `SMALL`) or less code.
- **On the radio**: SYSTEM → TASK MANAGER shows memory, flash, what runs and the apps.

## What keeps it safe

| Danger | Guard |
| --- | --- |
| Wrong kind (NRF / NRFB) | in the image, the patch and the core; refused by tool and radio |
| Patch for another system | the old system's checksum must match |
| App for a newer system | refused (interface number and count) |
| App over another one, in flash or RAM | refused |
| Bad link | each line has a check and is sent again when it doesn't match; CRC over everything, and the whole piece again (3 times) when that fails |
| Power cut | see above; every point was cut in `tests/patch_host.py` |
| The update mode | not in reach of any of it |
| RF calibration (external flash) and settings | outside every window |

Lines go one at a time. Sean's radio refused every app with `crc` (2026-11-28): the senders were 2 or 3 lines ahead, the
radio's receiver is restarted after each answer (`UART_Send`), and a restart while bytes come in loses one; the lines had no
check of their own then.

## Checks

| Test | What |
| --- | --- |
| `python tests/patch_host.py` | the real copier with power cut at every erase and write, damaged patches, outside writes |
| `python tests/updater_host.py` | the real updater with the PC tool and the page's code over a bad link |
| `python emu/boot_chain.py --isa ../pi32v2-isa [--patch] [--held]` | core, patch, system and main loop in the emulator |
| `python tests/flasher_guard.py`, `python tests/update_host.py` | the update mode and what may be written |

## Limits

- The core changes only with a full cable update. So does the layout (`MAP_LAYOUT`).
- The apps are the same for both kinds of radio; the system is not.
- The Apps page rebuilds a system with the radio's own switches, read from the build name (`-c<hex>`); only a radio from before names carried them falls back to the version's `features.mk`, so a switch set away from the defaults needs one full cable update.
- An app that is at another place in the new version is taken out first, then put in. If it lands on an app that isn't
  being updated, the tool refuses and says which.
- **Layouts 1 and 2** (builds before 2026-11-29) wrote 4 KB too low. The core and the updater now check that the flash and the memory window agree
  (`PATCH_MapWrong`) and write nothing if not. From them to layout 3: one full cable update; the page and `radio_update.py` change nothing on an older one.
