# App API: owner decisions and open blockers

## Storage capacity extension (proposed)

Revision 2 of `StorageFeature_t` appends `capacity()` without moving `load` or
`save`. The existing two 4 KB sectors can each hold a 4076-byte payload and the
20-byte header. No new allocation or permanent RAM is needed. Revision 1 callers
and existing 256-byte records remain supported. CRC validation, alternating
copies, foreground ownership and the per-app five-second write limit remain.
This extends the settings-only decision below for compact offline datasets.
Saves remain synchronous; hardware latency and audio acceptance are pending.
See [the app API](MAKE-APPS.md) for discovery and downgrade behavior.


The app interface is being turned from "held by discipline" into "held by checks" (see `CLAUDE.md`/`AGENTS.md`,
`docs/MAKE-APPS.md`, and the goal file the work follows). Most of it is mechanical. These are the places where a
decision is the owner's, not the code's. Sections 1-5 keep the options; section 10 records the owner's decisions. Until
a measurement exists, the code keeps its safe refusal.

## 1. Where an app's own settings go, and how many bytes (decided 2026-12-04: E; see section 10)

`APP_Load` / `APP_Save`, per app, are written as the storage feature table (`StorageFeature_t` at
`SYS_FEATURE_STORE`, `src/app/appdata.c`): where the bytes live and how many each app may keep was the owner's call,
and section 10 decides it.

| Option | Room | Wear | Notes |
| --- | --- | --- | --- |
| A. `VM` (JieLi SDK state, `0x94000`–`0xFE000`) | ~400 KB, shared with the SDK's records | 4 KB sectors, the same as the shelf | Never erased by us; a new key in it must not collide with a stock one, and a power cut in the middle must not lose the pairings, FM presets or volume |
| B. `PRCT` | no | — | **No**: it holds the app area, the voice prompts, the resource files and the per-radio record, not the RF calibration (that is on the external flash at `0xF000`). Rule 6 of `AGENTS.md` forbids it |
| C. The external flash's `STORE_LO` block (0xA800, `STORE_Put`) | a few sectors today | 4 KB sectors | Its own area, away from channels; `STORE_Put` is one value at a time and has no journal |
| D. A part of the app's own RAM kept while the radio is on | 0 | none | Nothing survives a power cycle; the apps that need that already have it (`APP_Background`, `gFindHub`) |
| E. The shelf's cache area (the external flash, per app) | the app's own sectors | 4 KB sectors, as the copies | The cache writes go round so that no sector wears first ("minimize flash wear", Sean 2026-12-03); app data would follow the same rule |

Recommendation: **C or E, per app, 256 bytes at most**, written only when the app asks and not more than once every
few seconds, with the shelf's wear rule (a ring over two sectors per app). The owner picked E in section 10.

**What the tree does.** A record is at most 256 bytes, in the two 4 KB sectors after the app's image, a sequence number
and a CRC over the payload, with the newest valid record winning. Each save writes the sector that does not hold the
newest record, so a power cut in the middle leaves the one before it. A save is refused if it would be the second one
inside 5 s **for that app**: its last save is a place in a `.ram2` table keyed by the app's id (4 bytes a place, its
deadline in whole seconds; `s_data` is 276 bytes in all), cleared when the power goes, so one app's save does not spend
another's 5 s, opening an app again does not reset its own, and only the power going clears them. A background tick never writes. Removing the app erases
both sectors with the rest of its own. It is `StorageFeature_t` (`load`, `save`) behind `SYS_Feature(SYS_FEATURE_STORE,
1)`, so adding storage needed no new function slot. A system without the table answers NULL and the app runs without
storage. Only apps on the external flash have these sectors. Built-in apps get 0 from both calls. Tests: `tests/appdata_host.py`
(in `make check`) and `node tests/appdata_emu.mjs` (the KEYS example's count across a restart, and its sectors erased
with it).

## 2. Who decides the band an app may transmit on (decided 2026-12-04: core; see section 10)

The core keeps every refusal check and the amateur-band limit (rule 5 of `AGENTS.md`). The plan's `APP_RF` card flag
would let an app *narrow* that, never widen it. The owner decided in section 10: hard-coded in the core, the flag only
narrows. `RF_Request`/`RF_Key` are written and enforce it.

## 3. The watchdog timeout (decided 2026-12-04: no invented number; measurement still open)

The plan wants a PA-off check that a hung app cannot get round. What is done today (`app/apptx.c`, `APPTX_Guard`) is
called from the system's tick, so it covers an app that ends a transmission without `RADIO_EndTx`, but not one that
never returns from its own `tick()`. How long the watchdog then takes, and whether that is short enough, is **not
measured**; nobody should write a number for it until it is.

## 4. Which pins an app may have (decided 2026-12-04: PC6 only; see section 10)

Only **PC6** is measured free (`docs/RE-NOTES.md`). The allow table is written and holds PC6 alone
(`src/app/io.c`, `SYS_FEATURE_IO`); every other pin stays refused, and a person has to measure a pin before it is
added. `EXTFLASH_Program` is not limited to an app range: the flash has no per-app region the core could check against,
so it stays an unguarded export (as the goal allows when no argument-preserving range exists), and `MAKE-APPS.md`
says so.

## 5. Whether `SYSTEM_WatchdogClear` stays exported (decided 2026-12-04: stay frozen; see section 10)

It is in the table today. The plan lists it as frozen and unsupported: there for the apps built with it, not to be
used by new ones, and not removed (removing an entry is a major bump). The owner decided in section 10 to keep it
exported, frozen and unsupported.

## 6. Two readings taken while doing the work (settled 2026-12-04)

- **The TX ceiling** (`app/apptx.c`): the app's own transmissions only. 15 s × TX TIMEOUT while TX TIMEOUT is 1–3,
  otherwise 60 s (`APPTX_CEILING_MS`). The first version counted every keyed transmission, and that cut the radio's
  own voice PTT at 60 s with TX TIMEOUT 4–12, where 60–180 s is the setting's promise; `app.c` now says whether what
  is keyed is the app's (`s_app || s_bg`, and not PTT, the tail or the PTT-ID code), so PTT, DTMF, the tail and a
  call tone are the TX TIMEOUT's business alone, as before.
- **What the ceiling counts**: keyed time, not broadcast time. An FM broadcast (FM RADIO's transmitter, off by
  default) is not cut after 60 s; the Morse key (`FMTX_Key`) is. That is what the plan asked for ("app-owned TX and
  FMTX only").

## 7. The input claim (settled 2026-12-04, one gap)

`SYS_Feature(SYS_FEATURE_INPUT, 1)` hands an app `InputFeature_t` (`app/input.h`): the keypad and both PTTs as one bit
each, levels, edges with a millisecond count, and claims. The readings taken while doing it:

- **One owner: the open app.** A claim is refused while any of its contacts is claimed, and while no app is open: an
  app claims what it needs when it opens and releases on `leave()`. The core releases everything when the app goes,
  whatever the app did — and `INPUT_Open`/`INPUT_Reset` take the app, so only its own leaving or eviction ends its
  claims: an app evicted in the background no longer clears the contacts of the one in front (the first version had
  `APP_Evicted` clear them, and a second audit found it). An app that goes to the background gives its contacts back
  there: a background app has none, and `app_leave` resets them whatever the background swap did. A background app's
  tick is inside `INPUT_Foreground(false)`, so it cannot claim or release the open app's contacts. An app's edges are
  only the changes since it opened (they are numbered, and the app is told from which number): the first version showed
  a new app the pressed key that opened it, and KEYS counted it.
- **PTT is muted after the app, not after the core.** A PTT held while the app goes stays "not the radio's" until it
  has been let go (`INPUT_Reset`), which is what the plan asked ("a held contact does not become PTT after EXIT").
  Keys are not muted: a key held at EXIT is delivered to what comes next, as any key is.
- **16 edges.** A reader slower than 16 changes loses the oldest ones, never the newest. An app that needs every edge
  reads every tick (10 ms).
- **The power switch is not a contact.** Its bit exists (`INPUT_POWER`) only to be refused, and it is not in
  `INPUT_ALL`. **EXIT is a contact that cannot be claimed**, so an app cannot trap a person in it; a claimed key is
  taken out of the core's own handling (the F prefix and the beeps included), not just out of `key()`.
- **Where it is checked.** `tests/input_host.c` (the table's calls, the core's handling of a claimed key and PTT,
  and whose leave ends a claim), `tests/feature_host.py` (the sizes pinned, and the example compiles against an app's
  real headers), and `node tests/input_emu.mjs`: KEYS on the shelf in the built image, opened with the `=` key — an
  unclaimed UP is drawn as an edge *and* as a key, a claimed MENU as an edge only, EXIT still leaves, and a new
  opening counts from 0. The emulator presses the PTT switches through the port hook `PTT` (PA4 and PA12 held low), so
  the same test holds PTT-A and PTT-B in KEYS (counted, and the radio stays on the app's screen, on receive) and
  PTT-A in HEARD, which claims nothing (the PTT closes the app, as it always did). The held-through-EXIT mute is in
  `tests/input_host.c`: the emulator sees a PTT press and the app, but never a voice transmission to check it against.
- **A system without the feature is a build switch.** `ENABLE_INPUT=0` leaves `src/app/input.c` out of the image and
  leaves `SYS_Feature` there, answering NULL for the input feature (`features.mk`, `src/module/feature.c`). So a system
  that has `SYS_Feature` but lacks a feature exists and is tested: `tests/featureoff_host.py` (in `make check`),
  `tests/stamp_host.py` (an app stamped 209 installs on a system at 209 and the release before `SYS_Feature`, 208,
  refuses it, as it must) and `node tests/featureoff_emu.mjs` (KEYS installs, draws NO FEATURE, takes keys through
  `key()` only, and PTT is the radio's again).
- **The install rule stays the loader's** (`api_major == API_MAJOR && api_count <= API_COUNT`). For modules built by
  Make, `tools/modstamp.py` records 209 when `SYS_Feature` is the newest entry used. The web builder keeps the full
  `API_COUNT` from `module.ld`. The KEYS emulator test compares that stamp with the system built from the same
  checkout. Switching off input leaves the API unchanged. An older system can have `SYS_Feature` and still refuse
  a web-built app that carries a higher count.

## Question for the owner: the apps repo's card data

`node tests/userapp_host.mjs` fails 30 cards (`FAIL  APRS: "APRS", Digital`, `FAIL  AUDIO LINK: "Audio link",
Hardware mod`, ...) before and after this work: run on `67669a8` (the commit before the first API commit) and on the
current tree, against the same `../UV-5R-Mini-Apps` checkout, both print the same 30 lines (`diff` of the FAIL lines is
empty). They come from the apps repo's card data against `web/lib/appinfo.js`, not from this work, and they feed the
old-apps test's card checks. Should the apps repo's cards be repaired?

## 8. Guarded RF: the questions phase 4 had to answer (written before it; each now has a shipped default)

These were the open questions before the RF table existed. Phase 4 answered each with the safe default recorded in
section 9; the owner's decisions are now recorded in section 10. None blocks the code that ships now; where a decision
widens a default, the implementation follows the decision. The answers to 1-6 are in section 10: power 10.8, pins
10.10, timing 10.11, RAM 10.3, sidetone/p3 10.2, and real-time 10.3.

1. **Power.** May an app ask for a power level at all? The radio has one calibrated power per band (the stock table),
   and no per-app calibration exists. Until the owner says otherwise the default is to refuse any `power` argument
   except "the channel's calibrated power" (the same one `RADIO_TX` uses), so nothing uncalibrated is keyed. Decision
   10.8: channel power only; no calibration table follows.
2. **Pins.** Does the RF path need any app-selectable pin, or only the BK4819 bus and PA the core already owns? Default:
   no pin is app-selectable; the IO allow table stays PC6 alone. Decision 10.10: PC6 only; a pin beyond it needs a
   measured free/reachable entry and direction.
3. **Timing.** The CW build's model is 4 ms ramp down, 1 ms dead time, 5 ms RX settle (10 ms plus overhead). Decision
   10.11: those are provisional, a bounded wait is 20 ms, and a dummy-load key/unkey must confirm them.
4. **RAM.** The image has no free bss: phase 3b's 15 bytes overflowed it by 16 before the state was packed. An RF
   session (handle, deadline, overlay, tone) needs a budget. Decision 10.3: reuse the measured 28-byte RF state; add no
   new `.bss`; the remaining `.ram2` bytes are not a session budget.
5. **Sidetone.** `FMRX_Beep`, `FMRX_BeepTick` and `FMRX_BeepCancel` are not exported; only `FMRX_BeepPrepare` is
   (`docs/APP-API-PLAN.md`, plan item 2). The goal names `FMRX_BeepCancel` as "the CW build's version", which is in
   the owner's p3 zip, not in this tree. Decision 10.2: keep the internal cancel; export the beep trio only with the
   p3 port.
6. **Real-time session.** The core would defer display, Bluetooth and serial parsing and hold `gSystemRest` off while
   an app holds the radio. Decision 10.3: foreground `APP_RF` only, 20/10/5 ms deferrals, 5 ms edge-to-tick, 16 ms
   service; never during programming or update.

## 9. What phase 4 ships, and the two deviations (2026-12-04)

**The RF capability is in the module image, not a flags bit.** `ModHead_t.flags` has no free bit (all eight are
assigned), and you ruled out changing the shared struct or `zero`. So an app declares `#define APP_RF "..."`, and the
page builder writes `R` `F` `0` at offset 44 of the built header (`ModHead_t.modes`, 20 bytes that an app offering no
modes leaves empty; `web/lib/userapp.js`, `putRf`). The core's one predicate is `MODULES_RfAllowed(def)`
(`src/module/loader.c`), which reads exactly those bytes (`!(flags & MOD_F_MODE) && modes[0..1] == "RF"`). Every RF
grant consults it. Consequences: an RF app cannot also use `APP_MODE` or `APP_MODES` (the page builder refuses both,
because the header has one modes area); **external builders must write the marker on
rebuild** (an app built before this has no grant); an app built by the repo's own `modules.mk` would need the same
three bytes written into its header. Nothing in `ModHead_t` changed, `zero` is untouched, `API_MAJOR` is still 1.

**Sidetone cancel naming.** The goal names `FMRX_BeepCancel`, which was not exported in this tree (only
`FMRX_BeepPrepare` was; the CW build's cancel is in the owner's p3 zip). It now exists as an internal function
(`src/platform/jl_sdk/fmrx.c`), and `RADIO_BeepCancel` (`src/radio/radio.c`) calls it together with `beep_end()`, so
neither the BK4819 countdown/tone nor the MCU-DAC beep resumes after the app asks it to stop. That is
the cancel the app sees; no residue, and no BK4819 register escapes.

**What ships refused (the implemented defaults).** `RF_Request` refuses: an app whose image does not declare APP_RF;
any `power` but `RF_POWER_CALIBRATED` (0, the channel's own calibrated power — no per-app calibration exists); any
`mode` but `RF_MODE_AS_IS` (0) and every receive-overlay mode but USB/700 Hz; `max_ms` 0 or over `APPTX_CEILING_MS`; a
frequency the radio's TX lock/calibration/path refuses; a core that has the radio (programming, an update, a CHIRP
session, the remote's picture); a radio already keyed; a second request while one holds it; and an app that holds
PC6, the wire or the fast clock (`IO_Conflicting`). `RF_Session(true)` is accepted for the open, foreground APP_RF app: the core keeps the 2 ms loop, clears
`gSystemRest`, and defers the display to 20 ms, Bluetooth to 10 ms and serial parsing to 5 ms. It is refused while
programming, an update or the picture has the link (`CORE HAS RADIO`), and `RF_SessionActive` stops deferring while
one of those is running. Those are the requested figures, not measurements, and the 5 ms edge-to-tick / 16 ms service
budget is a design target. `RF_Prepare`, `RF_Key` (key **and** unkey), `RF_Release` and
`RF_Cancel` likewise refuse an app that is not the open, foreground APP_RF app. When the app leaves (including into the
background) `app_leave`/`APP_Evicted` call `RF_Reset`, which closes the session, ends a transmission and puts both VFO
fields back; `RF_Foreground(false)` only gates a background app's own calls while another app ticks, and does not touch
the foreground app's transmission. `RF_Sidetone` refuses while the radio is transmitting, parked or probing, where `RADIO_Beep`
would be silent. Every refusal sets `why()` (the last success sets `"OK"`); nothing is clamped.

**Inputs and follow-up after the phase-4 work.** The owner's decisions are in section 10; the items below keep the
exact implementation follow-up and the two external inputs that remain:

1. **p3 CW port.** The owner supplied `uv5r-mini-cw-1_0_15-p3-sean.zip` on 2026-12-05 and the port shipped: the core's
   `RADIO_CwPrepare`/`RADIO_CwKeyTx` (`radio.c`), `RF_MODE_CW` (RF table revision 2), `src/app/serialguard.c`, and the
   MORSE app's CW RADIO screen and keyer (UV-5R-Mini-Apps). The ported tests are `tests/radio_host.py` (the core),
   `tests/rf_host.py` (the mode), `tests/serialguard_host.py`, and `tests/cw_keyer_host.py` with `tests/cw_app_host.py`
   (the app). Nothing has been tried on a radio yet.
2. **Real-time session deferral.** Decision 10.3 sets 20/10/5 ms deferrals and 5 ms edge-to-tick; the implementation
   now exists (`S_SESSION`, `RF_SessionActive`, `RF_ServiceDue`, and the `main.c`/`app.c` loop changes). Plan section
   12's 5 ms contact / 16 ms service budget is still unmeasured on this board, so it remains a design budget, not a
   hardware claim.
3. **Receive overlay.** Decision 10.4 chooses USB/700 Hz, squelch open, `gVfo` unchanged, and suppression/restore of
   scan, dual watch, call takeover and key beeps. `RF_Overlay(RF_OVERLAY_USB)` now drives `RADIO_Overlay(true)`; the
   radio tunes its own 700 Hz offset without changing `gVfo`, saves and restores the monitor state, and `app.c` skips
   scan, dual watch and call takeover while it is on. `RF_Overlay(RF_OVERLAY_OFF)` and `RF_Reset` restore receive.
4. **Power.** Decision 10.8 chooses the channel's own calibrated power only. `RF_Request` already refuses every other
   `power`; no widening follows.
5. **RF timings on a radio.** Decision 10.11 accepts 4 ms ramp down, 1 ms dead and 5 ms settle as **provisional** and
   caps a bounded key/unkey wait at 20 ms. `RF_Key` enforces the 10 ms sum through `RF_GAP_MS` and a stub-clock host
   test; only a dummy-load measurement can confirm it. The timing box in `testing.md` stays unticked until then.
6. **FMTX and raw RADIO_StartTx ownership.** Decision 10.5 keeps them frozen and unsupported in API major 1; a later
   major may require `APP_RF`. `RADIO_StartTx` is covered by the phase-0 APPTX nets while the app reports its TX; raw
   `FMTX_*` is tracked by APPTX only when `APP_FMTX_ENABLE=1`, and this build sets it to 0, so here it is outside both
   the ownership gate and the ceiling. No code or export changes now.
7. **A tick that never returns.** A genuinely hung app (one stuck inside `tick()` for ever) also stops the core loop, so
   `RF_Tick` cannot end its RF session or put the PA off; `APPTX_Guard` has the same limit. Decisions 10.6 and 10.7 keep
   the watchdog timeout unmeasured, require a hardware PA-off default at reset/power-on and a PA-off assertion before
   `APP_Init`, and make no software claim for the hung case. The shipped RF deadline covers an app that stops using the
   session while the core still runs; the hung case stays an open bench item.
**Shipped without owner input (not blocked):** phase 5's full documentation coverage, with the 31 supported
exports named and the other 178 frozen, and `tests/api_scratch_host.py` walking the doc's append-only route; the RF
example `web/examples/rf.c`, whose page-built marker bytes are asserted at offset 44, with the card RF warning in
`web/lib/ours.js`; and the requested 4/1/5 ms rekey gap, enforced by `RF_Key` and host-tested with `gAppsUptimeMs`.
The apps repo's own card data remains outside this tree, but nothing here blocks it.

**Measured now:** the RF state is 28 bytes (`sizeof` 28; `s_rf` at 0x22458 in `.ram2`, zeroed by `RF_Init`). The
session/overlay state adds 24 bytes there (`s_service_last` 12, `s_overlay`/`s_overlay_monitor` padded to 8; both
initialized because `.ram2` is not cleared). `.bss` stays 0xd910; `.ram2` is 0x87b4 of its 0x88F0 (316 bytes left).

## 10. Owner decisions, recorded 2026-12-04

These are the owner's decisions for the questions above. They are policy decisions, not claims that the code below is
already written: where a decision needs a measurement, the safe refusal stays until that measurement exists. The
option records in sections 1-5 and the phase-4 history in sections 8-9 remain; this section is the decision record
where they differ.

| # | Decision | Chosen option | Why | What it gates |
| --- | --- | --- | --- | --- |
| 1 | App storage | **E, the shelf cache**, 256 bytes per app, two 4 KB sectors as a ring, sequence number plus CRC, newest valid record wins, at most one save every 5 s per app (each app's time is its own; leaving and reopening it does not reset it); removed with the app, no writes from a background tick | The shelf already rotates its 4 KB sectors, keeps app data away from `VM`/`PRCT` and the channel store, and matches the existing "minimize flash wear" rule; 256 bytes is enough for an app's settings | `StorageFeature_t` at `SYS_FEATURE_STORE` (6), `src/app/appdata.c`, `appdata.h` and the shelf's two data sectors; no new function slot, so `API_COUNT` stays 209. `tests/appdata_host.py` (in `make check`, including a second app's save not spending the first's 5 s) and `node tests/appdata_emu.mjs` |
| 2 | p3 CW port and sidetone | Port only from the owner's `uv5r-mini-cw-1_0_15-p3-sean.zip` (`source.patch` and its two bench documents); do not reconstruct p3 from this tree. The existing internal `RADIO_BeepCancel`/`FMRX_BeepCancel` path stays; do not export the beep trio before the port | The goal requires the real source and tests, not a guessed rewrite; the internal cancel already meets the app-visible cancel need | Shipped 2026-12-05: `RADIO_Cw*` in `radio.c`, `RF_MODE_CW` (revision 2), `src/app/serialguard.c`, MORSE's CW RADIO screen and keyer; the tests named above and `testing.md`; **a radio run is open** |
| 3 | Real-time session and RAM | Foreground `APP_RF` only: keep the 2 ms loop, defer display up to 20 ms, Bluetooth up to 10 ms and serial parsing up to 5 ms, guarantee input edge-to-tick latency of 5 ms and app service of 16 ms; never defer while programming or updating; end on release, leave or the TX ceiling. Reuse the existing 28-byte RF state and add no new `.bss`; the remaining `.ram2` bytes are not a session budget | The CW work needs bounded service; the plan's 5/16 ms target is the budget, not a measurement of this board. The RF state is already measured, so a second session buffer would spend RAM without a need | `RF_Session(true)` now opens `S_SESSION` and `RF_ServiceDue` supplies 20/10/5 ms service; the 5 ms edge-to-tick and 16 ms service figures are provisional requested targets |
| 4 | Receive overlay | USB with a 700 Hz beat, squelch held open, `gVfo` unchanged; suppress scan, dual watch, call takeover and key beeps, restore their previous states when it ends; no TX from the overlay; end on leave or release | A receive-only monitor that cannot alter the user's VFO or take over the receiver; suppression/restore is the least surprising behaviour | `RF_Overlay(RF_OVERLAY_USB)` now drives `RADIO_Overlay`; `gVfo` is unchanged, the monitor is restored and the core skips scan/dual-watch/call/key-beep work while it is on |
| 5 | Raw FMTX / `RADIO_StartTx` | **Frozen and unsupported in API major 1.** Keep the raw exports; require `APP_RF` only in a later major | Installed apps and FM RADIO use these v1 calls; removing or gating them now breaks the append-only API promise | `ENABLE_APP_FMTX=0`, `FMTX_*` and `RADIO_StartTx` in `modules.def`; no major-1 change |
| 6 | Watchdog timeout | Do **not** invent a number. Keep the bootloader watchdog timeout until it is measured; no software claim for a tick that never returns | The goal forbids changing the watchdog and no timeout is measured in this tree; `APPTX_Guard` only covers a core that is still running | The hung-tick claim and `testing.md`; **open bench blocker** |
| 7 | PA-off in a reset | The PA must be off by hardware default at reset/power-on; assert PA-off before `APP_Init`; do not claim the hung case until reset behavior is measured | A hung app must not leave the PA keyed; the PC6 boot guard proves an input, not the PA | Boot order and PA safety; **open bench blocker** for reset behavior |
| 8 | Power and calibration | **Channel power only**: an app may request the channel's existing calibrated power; no per-app levels until a measured calibration table exists | The radio has one calibrated power per band and no per-app calibration source | `RF_Request`, which already refuses every other `RF_POWER_CALIBRATED` value; no widening |
| 9 | Band policy | The **core owns the amateur-band limit**; `APP_RF` may narrow it, never widen it | Rule 5 of `AGENTS.md`; an app flag is not a licence decision | Every RF grant and `RADIO_TX` path; no widening |
| 10 | Free pins | **PC6 only**. Any additional pin needs a measured free/reachable table and direction before it enters the allow table | PC6 is the only measured free pin; every other pin is still a hardware fact | `IO_ALLOWED` in `src/app/io.c` and the pin test; no extra pin without a measurement |
| 11 | RF timing | Accept **4 ms ramp down, 1 ms dead time, 5 ms receive settle** as provisional; cap a bounded key/unkey wait at 20 ms; measure one key/unkey on a dummy load before calling it measured | The 4/1/5 ms figures are the p3 request, not this board's measurements | `RF_GAP_MS` (10 ms), the stub-clock host test and `testing.md`; **open bench blocker** for the real timing |
| 12 | Fast clock and performance constants | Keep `PERF_FAST_MEASURED=0`: the fast clock stays refused until the Timer 2 rate and delay-loop constant are measured on a board | No measured rate or constant exists; enabling it would turn arithmetic into an unverified hardware claim | `PERF_Set`/`PERF_Level` and the fast-clock build; **open bench blocker** |
| 13 | `SYSTEM_WatchdogClear` export | Keep it exported but **frozen and unsupported**; do not remove it from the v1 table | Removing an entry is a major bump and would break installed apps; the plan already marks it frozen | `modules.def` slot 102, `API_MAJOR` 1 and every app stamp; no removal |

**The only external blocker is now the bench measurements.** The PA-off write, the real-time session
and the receive overlay were implemented from these decisions on 2026-12-04; storage has no code path to attach to
without changing `API_COUNT`, so its layout is documented here and in `docs/APP-API-PLAN.md`. No follow-up item is
waiting for another owner choice.

- **p3 zip:** supplied and ported on 2026-12-05 (item 1 above); the CW path is host-tested only. What remains is on a
  radio: `testing.md`'s CW boxes.
- **Bench measurements:** the watchdog timeout and reset/PA-off behavior; one dummy-load RF key/unkey (to confirm or
  replace the provisional 4/1/5 ms); the Timer 2 rate and delay-loop constant; and any pin beyond PC6 before it can be
  allowed. No number above is a substitute for those measurements.

**2026-12-08, decision 10.8 widened by the owner:** an RF app may also ask for the radio's calibrated low or high level
(RF table revision 3). No other levels.
