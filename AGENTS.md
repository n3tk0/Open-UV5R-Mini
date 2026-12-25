# Guide for AI agents (Claude Code and others)

Read this before you change anything. It's the context a human contributor builds up over weeks.

## The project in five lines

- Open firmware for the **Baofeng UV-5R Mini** in C, built only with open tools: our own code, plus third-party
  code (open or proprietary) whose licence lets us use and redistribute it ([docs/THIRD-PARTY.md](docs/THIRD-PARTY.md)).
- MCU: **JieLi AC695N**, a **pi32v2** core (not ARM), with built-in Bluetooth. RF chip: **Beken BK4819**, the same
  chip as the Quansheng UV-K5. LCD: ST7735S, 128×128.
- The stock firmware is used only as a **reference** for how the hardware works. The repo has tools to read it: an
  unpacker, a disassembler, a lifter to C, and an emulator.
- Two kinds of radio, both `Hardware:V1.7`: **NRF** (stock V0.27, the main target) and **NRFB** (stock V0.04). They
  have the same board but a different flash layout.
- Status: it runs daily on one NRF radio; releases on a web page that builds, flashes and updates. What has been tried on a radio and what is left:
  [docs/ROADMAP.md](docs/ROADMAP.md), [testing.md](testing.md).

## Rules (don't break these)

1. **Never commit Baofeng's code or anything derived from it.** That includes the stock `.ufw` and anything
   unpacked from it, disassembly, lifted C, AI rewrites of lifted C, and patched images. These all live in
   `firmware/` and `build/`, which are git-ignored. Don't force-add them. Addresses, register values, pin maps and
   descriptions of behaviour are facts and are fine in docs and code comments.
2. **Third-party code only when its licence allows it.** Open source or proprietary (e.g. a chip vendor's SDK or
   libraries) is fine if its licence lets us use, modify as needed, and redistribute it in this repo and in built
   images. Before adding any: read the licence, keep its headers, licence file and NOTICE, and add a row to
   [docs/THIRD-PARTY.md](docs/THIRD-PARTY.md). No licence, unclear licence, or "internal use only" means no. Stock
   firmware code is never in this group: Baofeng grants no licence, so read the lifted C to learn what the hardware
   needs, then write your own implementation; don't paste or translate it.
3. **Never flash anything to a radio for the user, and don't tell them a build is safe to flash.**
   - Our builds run on one radio. That proves nothing about the next build or another radio.
   - `tools/mkufw.py` refuses images without an update mode (stock's or ours); don't work around it.
   - A radio running an app that crashes before its update check can't be reflashed with the cable
     ([docs/TESTING.md](docs/TESTING.md)).
4. **Never cross the two kinds.** Nothing made for NRF goes on NRFB, or the other way round. The RF calibration
   (external flash `0xF000`) is the same on both, but the SoC's `VM` areas and the update loader's slot sit 4 KB apart.
5. **Transmit only in legal bands.** Frequency changes widen receive; transmit stays limited to the amateur bands
   by default.
6. **Never erase or write the RF calibration, `PRCT` outside the app area, or `VM`.**
   - The RF calibration is on the external SPI flash at `0xF000` (`0xF000`-`0xF21F` is read, `src/store/calib.c`). It
     is read once at power-on and never written; the driver's fence (`src/driver/extflash.c`, `fenced()`) allows no
     write there.
   - `PRCT` (SoC flash `0x1000`, `0x93000` long on NRF, `0x94000` on NRFB) holds the app area that Open writes, and
     nothing else of it is ours. Never erase or write the rest: the voice prompts, the resource files (`cfg_tool.bin`,
     `eq_cfg_hw.bin`, the BLE name and SDK tuning), the header, and the 32-byte per-radio record at its end (`0x93FE0`
     NRF, `0x94FE0` NRFB). The update loader's slot is the one exception (it is in `VM`, below).
   - `VM` holds JieLi SDK state (Bluetooth pairings, FM presets, volume). Never erase it, except the update
     loader's own slot at its top, which the update mode handles.

## Quickstart

Needs: Python 3.10+, git, MSYS2 `make` and a host `gcc` (for tests), and for target builds
[pi32v2-isa](https://github.com/jvitkauskas/pi32v2-isa) cloned next to this repo plus its pi32v2-llvm toolchain.

```
# 1. Stock file: the user downloads it (links in README.md, "Which radio") into firmware/. Don't download it unasked.
python tools/setup.py                                  # checks SHA-256, unpacks into build/stock/ (and build/stock-nrfb/)

# 2. Read the stock code
python tools/disasm.py build/stock/unpacked/app.bin --isa ../pi32v2-isa      # build/app.dis, build/xrefs.txt
python tools/lift/lift.py                                                     # build/lift/lifted.c (~2.5 min first time)

# 3. Build our firmware
make check                                             # host tests; needs build/site for the RF marker, no pi32v2 toolchain
make TOOLCHAIN=<path>/pi32v2-llvm/bin                  # firmware.bin
make ufw TOOLCHAIN=...                                 # build/open-uv5r-mini.ufw, with the stock loader
make ufw-nrfb TOOLCHAIN=... ENABLE_DEBUGGING=1         # the debug build: it must link
                                                       # (needs stock V0.04; with only V0.05: make ufw-nrfb05)
```

**Watch the size of the system image.** Before you commit a firmware change, `make ufw-nrfb ENABLE_DEBUGGING=1` must link, with
every feature that is on by default left on. Layout 4 (2026-12-07) gave the system about 102 KB of room: measured on
`2a5bd54`, `system-nrfb.bin` is 209,136 bytes (NRF 209,072) out of 311,296, 102,160 free (NRF 102,224). The debug build
has the same size as release.

- The JieLi libraries must be in `build/sdk/` (`tools/sdk/`). Without them FM and Bluetooth are left out, and a build
  that is too big appears to fit. A new git worktree does not have them.
- The size is that of `build/fw/system-nrfb.bin`, out of 311,296 bytes (`0x4C000`, the assert in `src/module/image.ld`).
  The free space is also `0x01E52000 - __image_end` (`llvm-nm build/fw/firmware-nrfb.elf`). New features belong in apps
  unless they cannot; say in a pull request how many bytes it adds.
- Never switch a feature off to make a change fit.
- RAM did not grow: the `.bss` region is still full.

Features are switched in `features.mk` (CHIRP, the start-up screen test, saving, transmit): 1 in, 0 out, as in
egzumer's UV-K5 firmware. One build without editing it: `make ENABLE_CHIRP=0 TOOLCHAIN=...`. Changing a switch
rebuilds everything that uses it. The full how-to for people: [docs/BUILDING.md](docs/BUILDING.md).

For NRFB: `tools/disasm.py build/stock-nrfb/unpacked/app.bin … -o build/nrfb/app.dis --xrefs build/nrfb/xrefs.txt`,
then `tools/lift/lift.py --variant nrfb`.

## Where things are

| Path | What |
| --- | --- |
| `src/` | All radio firmware. `driver/` chips; `radio/` radio core (`radio.c`), tones, scan, dual watch; `store/` calibration, channels, settings; `app/` keys and main loop (`app.c`); `ui/` screens (`screen_main.c`), font, generated icons, the typing service (`textentry.c`); `variant/` the two kinds of radio (`nrf.c` or `nrfb.c`, chosen at link time: no `#if` for the kind elsewhere); `core/` what runs first and is never patched, with `update/`, the cable update mode (both safety-critical); `module/` the parts of the image, the app modules and their interface (`modules.def`); `patch/` system patches; `bsp/`, `bt/` (Bluetooth API, BLE advertising parser, GATT server, pairing); `platform/jl_sdk/` (glue for JieLi's FM and Bluetooth libraries); start-up `main.c`, `board.c`, `start.S`, `firmware.ld`. Rules and naming: [docs/LAYOUT.md](docs/LAYOUT.md) |
| `assets/` | Icons as pixel-art text (`assets/icons/<group>_<name>.txt`); `python tools/mkassets.py` makes `src/ui/icons.c`. Never edit the generated C |
| `tools/` | `setup.py`, `jl_ufw_unpack.py`, `disasm.py`, `mkufw.py`, `ufwcheck.py`, `flashcheck.py`, `uv5r_flasher.py` (has an emulated radio), `ufwpatch.py`, `build_matching.py`, `variant_diff.py`, `symbols.txt` (names for stock addresses); radio at run time: `radiomon.py` + `radio_mcp.py` (remote control, debug builds), `radio_update.py` (apps and system patches into a running radio), `mkpatch.py`, `mkapi.py` (from `src/module/modules.def`), `ble_serial.py` (BLE serial link to TCP, for CHIRP), `cable_bridge.py` (the cable on another computer), `subget.py`, `sdr_ook.py`; `sdk/` (JieLi libraries into `build/sdk/`) |
| `tools/lift/` | Lifter (stock → C), `insn_test.py`, `func_test.py` (checks against the stock code), `local_rewrite.py` (readable C with a local model) |
| `emu/` | CPU and hardware emulator running the real stock app |
| `tests/` | PC tests, e.g. `update_host.py` runs our update mode against the real flasher host |
| `docs/` | Read [ROADMAP](docs/ROADMAP.md) first, then [RE-NOTES](docs/RE-NOTES.md) (pins, chips, findings), [LIFTER](docs/LIFTER.md), [EMULATOR](docs/EMULATOR.md), [UPDATE-MODE](docs/UPDATE-MODE.md), [PATCH-UPDATE](docs/PATCH-UPDATE.md), [TESTING](docs/TESTING.md), [FIRMWARE](docs/FIRMWARE.md) |

## Key facts you'll need

- **Addresses.** The stock app runs at `0x01E00100` (flash is mapped at `0x01E00000`). Stock functions are named
  `sub_XXXXXXXX` by address; `tools/symbols.txt` has the known names.
- **Lifted C.** It works on a CPU state `S` (`S.r[0..15]`, `S.sp`, `S.rets`) with `rd8/16/32`, `wr8/16/32` and
  `lift_call(addr)`. Arguments go in `r0..r3` and the result comes back in `r0`.
- **The update mode is entered with PTT-A + `=` at power-on.** The cable UART is routed to the USB pins: RX 61 (D+),
  TX 62 (D−).
- **Pins** (BK4819, LCD, keypad, PTT, power) are in [docs/RE-NOTES.md](docs/RE-NOTES.md). Register-level notes
  for each driver are in the driver's header comment.
- **Flash layout (NRF):**

  | Area | Where |
  | --- | --- |
  | App | flash `0x4100` (`flash.bin` `0x3100`; `flash.bin` sits at flash `0x1000`), ~479 KB, full; ours is in parts: core, system, apps, patch stage (`src/module/map.h`) |
  | `PRCT` (the app area and other stock data, the per-radio record at its end; no RF calibration) | to `0x94000` |
  | `VM` (JieLi SDK state; the update loader's slot at its top) | `0x94000`–`0xFE000` |
  | `BTIF` | `0xFE000` |
  | `key_mac` | `0xFF000` |

  NRFB is shifted 4 KB. The RF calibration is not in this table: it is on the external flash at `0xF000` on both kinds.

## How to work out what the hardware needs

1. Find the stock function: search `build/app.dis` for a string or register, or use `tools/symbols.txt`, or
   `build/lift/functions.json` (calls and strings for each function).
2. Read its lifted C in `build/lift/lifted.c`. If `build/readable/sub_XXXXXXXX.c` exists, it's a tested readable
   version.
3. To see it run: `python emu/uv5r_emu.py --isa ../pi32v2-isa --steps N` (`--watch LO-HI` prints SFR writes with
   the pc). The scripts in `emu/` show how to run one stock routine and record what it writes.
4. Write the facts (pins, register values, sequence) into docs/RE-NOTES.md or the driver comment, citing the stock
   address, e.g. "(stock `sub_01E46F3E`)". Then write our code.

## Checks before you commit

- `make check` (also checks the generated icons are up to date), and `make TOOLCHAIN=…` if you touched firmware code; `make ufw-nrfb TOOLCHAIN=… ENABLE_DEBUGGING=1` too (Quickstart); the RAM region is full (`__bss_end` = 0x22000), so new static state needs something moved out first.
- Screen or icons changed: `python tests/ui_preview.py`, then look at `build/ui/*.png`; `--screenshots` also refreshes `docs/screenshots/` (the README pictures).
- Patch code, the updater, the loader or `web/lib/updater.js`, `patch.js` changed: `python tests/patch_host.py`, `python tests/updater_host.py` (Windows and Linux), `node tests/update_emu.mjs` (apps put into the built image in the emulator, some minutes), apps of the external flash (`src/module/shelf.c`): `node tests/shelf_emu.mjs` and `node tests/appdata_emu.mjs` (an app's own 256 bytes: saved, loaded after a restart, erased with the app; both need `build/site`), `node tests/appsarea_emu.mjs` (an apps area another firmware left data in: the scan, a copy, the erase and its refusals), `python emu/boot_chain.py --isa ../pi32v2-isa` (also `--patch`, `--held`). An app uses a system function for the first time: add it at the end of its list in `src/module/modules.def`, run `python tools/mkapi.py`. An app's source changed: raise its version in `src/module/modules.def` (`make check` says so), run `python tools/mkapi.py`, and say what is new in `web/lib/appinfo.js` (`news: { '1.1': '...' }`). Something new for people in the system: a line in `web/lib/news.js`.
- A pull request that changes a file in `.github/protected-paths.txt` (the core, the updater, flash write limits) fails
  the Guard check until the owner adds the label `core-change-approved`. Do not add that label yourself. Write limits of
  the external flash changed: `python tests/extflash_fence_host.py`.
- Nothing but the full cable update may write the core (`src/core/`, `src/update/`): keep `tests/flasher_guard.py` passing.
- Update mode or flasher changed: `python tests/update_host.py` (and `--radio nrfb` after `make ufw-nrfb`); UART driver (`src/driver/uart.c`) changed: `python tests/uart_host.py`; radio core changed: `python tests/radio_host.py`; the frequency trim (`BK4819_SetFrequency` in `src/driver/bk4819.c`, `rx_arm` in `src/app/textcore.c`): `python tests/trim_wire_host.py`; the app RF session (`src/app/rf.c`, `rf.h`) changed: `python tests/rf_host.py`, `python tests/rf_cleanup_host.py`; CW keying (`RADIO_Cw*` in `src/radio/radio.c`, `RF_MODE_CW` in `src/app/rf.c`, `src/app/serialguard.c`) changed: `python tests/radio_host.py`, `python tests/rf_host.py`, `python tests/cw_chain_host.py` (the two real layers in one run), `python tests/serialguard_host.py`, and the MORSE app's CW screen and keyer (UV-5R-Mini-Apps): `python tests/cw_app_host.py`, `python tests/cw_keyer_host.py` (both skip without the apps checkout) and `node tests/cw_emu.mjs` (MORSE → EXIT in the built image; needs `build/site`); stock settings reader or writer changed: `python tests/settings_host.py`; the wire sampler or the ADC (`src/driver/wire.c`, `adc.c`): `python tests/analog_host.py` (the pause/fill accounting) and `python tests/adc_host.py` (ADC_Sum's pause/resume caller; both in `make check`), `python emu/boot_chain.py --isa ../pi32v2-isa`, and P25 on a radio with the wire ([docs/RX-WIRE.md](docs/RX-WIRE.md)); VOX (`vox_tick` in `app.c`): `python tests/vox_host.py` (in `make check`); a partly typed entry, BUTTON MAP actions and the deferred channel write (`app.c`): `python tests/app_keys_host.py`; the shelf and the loader (`src/module/shelf.c`, `loader.c`): `python tests/shelf_host.py`; the app audio pump (`fmrx.c`): `python tests/pcm_host.py`; a failed write while programming: `python tests/program_fail_host.py` (all four in `make check`); the tone words (`BK4819_ToneWord`): `python tests/toneword_host.py` (in `make check`); RDS decoder (`src/radio/rds.c`) changed: `python tests/rds_host.py`; AX.25, APRS or the AFSK demodulator (`src/radio/ax25.c`, `aprs.c`, `afsk.c`) changed: `python tests/aprs_host.py`; OOK decoder (`src/radio/ook.c`) changed: `python tests/ook_host.py`, `python tests/cpuook_host.py`; Morse code (`src/radio/morse.c`) changed: `python tests/morse_host.py`; AUDIO LINK (`src/app/audiolink.c`, `web/lib/audio.js`): `python tests/audiolink_host.py`; the heap (`fm_glue.c` malloc, `FMGLUE_HeapReset`): the gcc line at the top of `tests/heap_host.c`; calls over an open app or TIMER in the background (`call_tick`, `timer_tick` in `app.c`, `src/ui/status.c`): `node tests/call_emu.mjs` (the built image in the emulator, half a minute); sleep and battery save (`sleep_tick`): `node tests/sleep_emu.mjs`; the power switch (the fade, and a restart when it is switched on again during it, `app.c` near `BACKLIGHT_FadeOut`): `node tests/poweroff_emu.mjs`; the empty battery (`src/app/flat.c`, `flat_tick`): `node tests/flat_emu.mjs` (some minutes); BUTTON MAP (`key_action`, `s_key_act`): `node tests/keys_emu.mjs`; WATCH MODE and the one-VFO screen: `node tests/watch_emu.mjs`; tones sent while transmitting (`RADIO_TxTone`, `RADIO_Roger`, `ptt_id_*` and `tx_release` in `app.c`, `FMRX_Tone2`): `python tests/radio_host.py` and `node tests/tone_emu.mjs` (PTT-ID, roger and the DAC sidetone in the built image); the key help (`src/ui/screen_help.c`, `HELP_MAIN`): `python tests/help_host.py` (in `make check`) and `node tests/help_emu.mjs`; app shortcuts and `RADIO_TxPitch`: `node tests/shortcut_emu.mjs` (needs `build/site`); `tools/cable_bridge.py`: `python tests/cable_bridge_host.py` (on Linux too); PC INSTALL (`gUpdAuto`, `auto_ok` in `updater.c`): `node tests/pcinst_emu.mjs`; frequency entry and limits: `node tests/range_emu.mjs`; settings that follow the channel (`channel_keep` in `app.c`): `node tests/chset_emu.mjs`; FIND HUB (`find_tick` in `src/app/app.c`; its app source is in UV-5R-Mini-Apps): `node tests/findhub_emu.mjs` (two minutes; build with `ENABLE_APP_FINDHUB=1`); the emulator's speed-ups (`emu/fastcore.py`): `EMU_CHECK=1 python emu/boot_chain.py --isa ../pi32v2-isa --ticks 30`; apps in the background, the calling tone (`bg_run`, `call_app` in `app.c`, BITCHAT): `node tests/bg_emu.mjs` (needs `build/site`); modes of apps (`mode_tick` in `app.c`, MODULATION, `APP_MODES`): `node tests/mode_emu.mjs`; FREQ COPY (its app source is in UV-5R-Mini-Apps; tested by `tests/fcopy_host.py`) changed: `python tests/fcopy_host.py`; charge detection (`BATTERY_Watch` in `src/app/battery.c`): `gcc -std=c11 -Isrc -o build/charge_host tests/charge_host.c && build/charge_host`; TEXT, AES TEXT and the radio's name (`src/app/textcore.c`, UV-5R-Mini-Apps', `src/radio/txt*.c`, `src/driver/aes.c`, `src/store/name.c`): `python tests/txt_host.py`, `node tests/text_emu.mjs` (needs `build/site`); settings over the link (`src/app/remset.c`, the `SETLIST_` part of `app.c`, `web/lib/settings.js`): `node tests/settings_emu.mjs` (the built image in the emulator; `--picture` adds the power-on picture, slow); the remote's picture (`src/app/monpic.c`, `web/lib/remote.js`) changed: `python tests/monpic_host.py` (needs node); BLE advertising parser, device list, GATT server or pairing (`src/bt/le_adv.c`, `gatt.c`, `smp.c`) changed: `python tests/btle_host.py`; the link's speed and queue (`bt_le.c`): the gcc line at the top of `tests/btrate_host.c`, run it; BLE backend (`src/platform/jl_sdk/bt_le.c`, `bt_glue.c`) changed: `python emu/bt_ours.py --isa ../pi32v2-isa --quiet --adv --serial` (the start must reach step 6); classic Bluetooth host side (`src/bt/spp.c`, `btc.c`) changed: `python tests/spp_host.py`; typing service (`src/ui/textentry.c`) changed: `python tests/textentry_host.py`; CHIRP programming (`src/app/program.c`) changed: `python tests/chirp_host.py` (needs a CHIRP checkout); flasher guard or update-mode marker changed: `python tests/flasher_guard.py`; the loader's area walk or the dump doctor (`tools/jl_chain.py`, `tools/uv5r_dump_doctor.py`, `EmuRadio(loader_check=...)`): `python tests/dump_doctor_host.py` (in `make check`); SDK build's C library (`tools/sdk/libc`) changed: `python tests/sdk_libc_host.py` (runs in WSL on Windows).
- Web builder (`web/`), the Makefile or `features.mk` changed: `python tests/web_make_host.py`; `web/lib/ufw.js`: `python tests/web_ufw_host.py`; `web/lib/flasher.js`: `python tests/web_flasher_host.py`; the app list, cards or `web/tools/mkmarket.mjs`: `python tests/updater_host.py` and a look at the page; people's own apps (`web/make.js`, `web/lib/userapp.js`, `src/app/userapp.h`, `web/examples`): `node tests/userapp_host.mjs` (needs `build/site`; `--emu` too), the RF example through the page builder alone: `node tests/rf_example_host.mjs` and the pin example: `node tests/pin_example_host.mjs` (both need `build/site`), and the pin example's behavior: `python tests/pin_host.py` (in `make check`); apps from repositories (`web/lib/repos.js`): `node tests/repos_host.mjs`; our apps outside the build (github.com/MegaTheLEGEND/UV-5R-Mini-Apps, cloned next to this repository or in `UV5R_APPS`; raise `APP_VERSION` there): the same and `python tests/extra_host.py`, P25 (`p25/`): `python tests/p25_host.py`, NXDN (`nxdn/`): `python tests/nxdn_host.py`, P25 FM (`p25fm/`): `python tests/c4fm_host.py`, BITCHAT: `node tests/bitchat_host.mjs`, the apps' cryptography (`src/driver/crypt.c`): `node tests/crypt_host.mjs`, `ONLY=crypt node tests/userapp_host.mjs --emu`; the WebAssembly toolchain: `python tests/web_build_host.py` ([docs/WEB-FLASHER.md](docs/WEB-FLASHER.md)).
- Lifter changed: `python tools/lift/insn_test.py` (0 must disagree) and
  `python tools/lift/func_test.py --steps 3000000` (all must match).
- Module interface (`src/module/modules.def`, `src/module/abi.h`, `tools/mkapi.py`, `tools/modstamp.py`) changed:
  `python tests/api_baseline_host.py`, `python tests/abi_host.py`, `python tests/stamp_host.py`,
  `python tests/api_doc_host.py`, `python tests/api_scratch_host.py` (all in `make check`); a feature table an app reads is in `api.baseline` too
  (`table NAME ID REV MEMBERS SIZE`) and can only grow, and a new entry at the end of a list also needs
  `python tools/mkapi.py --release` at release time, and a new **variable** needs a new function in the same release
  (the release step refuses one without: the loader counts functions, and a variable's count says when it appeared).
- An app's `leave()` or the transmit ceiling (`src/app/apptx.c`) changed: `python tests/leave_host.py` (in
  `make check`); what counts as the app's transmission is in `app.c` (`app_tx`), and the cases for the radio's own
  transmissions (PTT, DTMF, the tail, a call tone) are there too. `node tests/leave_emu.mjs` is the same net in the
  emulated image: CW BEACON puts the chip in transmit (register 0x52) and EXIT leaves with the radio receiving (needs
  `build/site`).
- The feature tables or the input claim (`src/module/feature.c`, `src/module/feature.h`, `src/app/input.c`,
  `src/app/input.h`, `src/app/appdata.c`, `src/app/appdata.h`, `features.mk`) changed: `python tests/input_host.py`,
  `python tests/feature_host.py`, `python tests/appdata_host.py` (all in `make check`; the second also compiles
  `web/examples/keys.c` against the real headers), `node tests/input_emu.mjs` (KEYS in
  the built image in the emulator: a claimed key against an unclaimed one; needs `build/site`); with the feature switched
  out, `python tests/featureoff_host.py` (in `make check`) and `node tests/featureoff_emu.mjs --dir build/fw-off`
  (build that image first: `make BUILD=build/fw-off ENABLE_INPUT=0`; KEYS installs anyway and runs with `key()` only). `ENABLE_INPUT=0` leaves `src/app/input.c` out
  of the image and `SYS_Feature` there answering NULL for it, so an app that uses it can be tried on such a system. A
  table that gains a member keeps its old members where they are, raises its revision and grows its size: an app reads
  only what its `size` covers.
- The serial session (`src/app/serial.c`, `src/app/serial.h`, `SYS_FEATURE_SERIAL`, the `SERIAL_Feed`/`PROGRAM_Busy`
  side of `src/app/program.c`) changed: `python tests/serial_session_host.py` (in `make check`), `node
  tests/serial_emu.mjs` (SERIAL in the built image in the emulator: bytes in, a line out, EXIT, and a CHIRP hello over
  an open session starting programming; needs `build/site`), and with the programming path itself `python
  tests/chirp_host.py`, `python tests/uart_host.py` and `python tests/cable_bridge_host.py` (that one needs pyserial).
  The cable's own bytes are programming's first: `PROGRAM_PollBytes` feeds the app only what is not a hello.
- The pins, the analog wire or the clock for an app (`src/app/io.c`, `src/app/io.h`, `SYS_FEATURE_IO`/`SYS_FEATURE_PERF`,
  the `IO_*` calls in `src/app/app.c`) changed: `python tests/io_host.py` (in `make check`; it compiles io.c for the PC
  and includes the mutation: PB10 in the allow table must fail the pin table).
- The app interface itself changed (a new `fn`/`var`, a shared header an app sees, the loader's rules): the apps of the
  apps repo still build and run: `node tests/oldapps_emu.mjs` (every app, opened from BUTTON MAP and left on EXIT, in
  the emulator; needs `build/site`; a few minutes).
- `git status`: nothing from `build/` or `firmware/` staged.

## Contributing

- Small commits, one subject each. Messages look like `area: what changed` (e.g. `tools/lift: …`, `update mode: …`,
  `docs: …`). Work on a branch and open a pull request.
- Keep `testing.md` up to date in the same change: anything new or rewritten that a person must try on a radio or phone
  gets a box; tick only what a person has tried.
- Update the docs in the same change: the ROADMAP row's status, and the findings in RE-NOTES. Docs are short, plain
  English, with a table where it helps.
- Say what was tested and how: on the PC, in the emulator, or on a radio. Never write "works on a radio" unless a
  person tried it on one.
- Good first tasks: any **todo** row in [docs/ROADMAP.md](docs/ROADMAP.md) or [docs/K5-FEATURES.md](docs/K5-FEATURES.md).

## Pitfalls seen so far

- Windows with Git Bash: in Python heredocs, `\\n` and `\\d` get turned into the wrong characters. Write scripts to a
  file instead.
- Long steps: a first disassembly or lift takes ~2 minutes, and `func_test.py` several. Run them in the background
  rather than in a loop.
- `build/lift/lifted.c` is ~20 MB. Search it; don't read it whole.
- Don't leave a bare `python -` (or any command reading stdin) running: it waits for ever.
- A cable update that stops while the flasher's `radio:` lines still say `step 1` to `step 5` (before `Hand-over`): the
  radio has only read into RAM so far. Its first flash write is step 6 (`UPDATE_StoreLoader`, `src/update/update.c`), so
  switching it off and on starts the old firmware (seen once on NRFB V0.05, 2026-12-10), and it can be flashed again.
  From step 6 on, and above all after `Hand-over` (the loader erases the app area), don't switch it off. Leaving it on
  and running the flasher again probably recovers it, as the flasher first listens for a loader part-way through an
  update, but that has not been tried ([UPDATE-MODE](docs/UPDATE-MODE.md)).
- Emulator: a fast VFO scan redraws the main screen only when it stops on something, and `RX <frequency>` (a signal on
  one frequency) did not stop it in our tries (2026-12-10). Check a scan with `RX 1`, then `RX 0`, and read where it
  stopped.

## Writing style

Write plainly and without performance. The reader should get the facts quickly and not notice the writing.

- Use short, complete sentences with a measured, matter-of-fact tone.
- Do not use em-dashes or other punctuation for effect. Use a comma, a colon or a full stop.
- Do not use rhetorical devices: "It's not X, it's Y", "that's the kicker", "here's the thing", or a question that the next sentence answers.
- Do not use punchy one-line paragraphs, dramatic framing, or adjectives that carry no information ("visibly", "quietly", "surprisingly").
- Do not try to sound cool, witty, edgy, enthusiastic or familiar. No slang, no banter, no emojis unless explicitly requested.
- Do not adopt a personality or imitate the reader's conversational style.
- Do not flatter the reader, praise the question, or thank them for asking.
- Do not write about the writing ("in this section I will...") and do not narrate your own process unless the reader needs it to follow a fact.
- State each fact once. Do not restate it in other words to give it weight.
- Prefer a heading and a short list to a long paragraph. Use a table only when comparing facts row by row.
- In a summary, a commit message or a pull request, say what changed and why. Leave out comments about what did not change or experiments that were tried before creating the final version.
- Say what was tested and how, and say plainly what was not tested.

Use words to convey information rather than to persuade:

Not this: "The menu no longer flickers, which is exactly the kind of thing you want to see."
This: "The menu no longer flickers. It paints over the previous page instead of clearing the screen."
