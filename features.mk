# Open-UV5R-Mini: which features go into the firmware (as egzumer's UV-K5 Makefile does).
# 1 = built in, 0 = left out. Change a line and run make again: everything that uses it is rebuilt.
# One build without editing this file:  make ENABLE_CHIRP=0 TOOLCHAIN=...

# Programming with CHIRP over the cable in normal mode (src/app/program.c). Off: the cable UART is never set up in
# normal mode (the update mode, PTT-A + = at power-on, always has it).
ENABLE_CHIRP        ?= 1

# Start-up check of the CHIRP cable set-up: T1 BOOT, then W1 FIXED with the cable UART on (shows only if the screen
# survives it), then the CHIRP CABLE pin-check result; about 7 s. Only with ENABLE_CHIRP. Turn off once confirmed.
ENABLE_SCREEN_TEST  ?= 0

# Saving channel, VFO and settings changes to the external flash (src/store/settings.c). Off: the image has no
# external-flash erase or program code at all, and CHIRP uploads are refused.
ENABLE_SAVE         ?= 1

# Transmitting. Off: PTT never keys the transmitter. On: only in the bands allowed by default (AGENTS.md rule 5).
ENABLE_TX           ?= 1

# The LCD and external flash through SPI1's hardware and DMA, as stock (src/driver/spi1.c). It checks itself at
# power-on (the flash ID read through it) and falls back to bit-banging. Off: always bit-banged, as before.
ENABLE_LCD_SPI      ?= 1

# Region-specific transmit modes (src/radio/txlock.h): the REGION item (US, EU/UK, AU) and the TX LOCK modes that
# depend on it (GMRS, PMR446, UHF CB, and each region's amateur band edges). Off: nothing region specific in the
# image; TX LOCK offers only LOCKED, HAM (144-146 and 430-440 MHz, common to all ITU regions) and UNLOCKED.
ENABLE_REGIONS      ?= 1

# Lock the image to one region: 0 = chosen in the menu's REGION item; 1 US, 2 EU/UK, 3 AU (needs ENABLE_REGIONS=1).
REGION              ?= 0

# The UNLOCKED transmit mode (anywhere the radio has a transmit path). Off: the image cannot transmit outside the
# bands of the other modes. The default mode is always HAM.
ENABLE_TX_UNLOCK    ?= 1

# The key test (src/app/keytest.c): menu item KEY TEST, and VM, A/B or the flashlight key held at power-on. It shows
# raw key codes, PTT inputs and chip registers, for finding hardware. Off: not in the image, and the menu items
# after it move up one number.
ENABLE_KEYTEST      ?= 0

# The apps that are part of the system: SYSTEM INFO, WEATHER, HEARD and the FM radio. Every other app is in
# github.com/MegaTheLEGEND/UV-5R-Mini-Apps and is installed from the Apps page (Sean, 2026-12-03); these switches stay 0.
override ENABLE_APP_SPECTRUM := 0
override ENABLE_APP_METER := 0
override ENABLE_APP_CHANNELS := 0
override ENABLE_APP_APRS := 0
override ENABLE_APP_SUBGHZ := 0
override ENABLE_APP_MORSE := 0
override ENABLE_APP_HAMREF := 0
override ENABLE_APP_FCOPY := 0
override ENABLE_APP_SNAKE := 0
override ENABLE_APP_BTSCAN := 0
override ENABLE_APP_BTBEACON := 0
override ENABLE_APP_BTSERIAL := 0
override ENABLE_APP_BTCHIRP := 0
override ENABLE_APP_BTINFO := 0
override ENABLE_APP_WATERFALL := 0
override ENABLE_APP_FREQLIST := 0
override ENABLE_APP_MARINE := 0
override ENABLE_APP_TIMER := 0
override ENABLE_APP_TEXT := 0
override ENABLE_APP_FINDHUB := 0
# The built-in apps, one switch each. Off: the app's file is left out.
# System info: battery, calibration, flash, channels, TX lock, uptime, build (src/app/sysinfo.c). In MENU -> ABOUT (key 1),
# not the APPS list.
ENABLE_APP_SYSINFO  ?= 1
# WEATHER: the NOAA / Canadian weather radio channels, receive only (src/app/weather.c).
ENABLE_APP_WEATHER  ?= 1
# HEARD: the last receptions, with how long and how long ago (src/app/heard.c).
ENABLE_APP_HEARD    ?= 1
# FM broadcast radio, 64-108 MHz through the speaker (src/app/fmradio.c, src/platform/jl_sdk/fmrx.c). Needs JieLi's
# FM and DAC libraries from their public SDK in build/sdk/ (sh tools/sdk/fm_libs.sh <sdk clone>); without them it is
# left out with a warning. The image then holds JieLi's closed (Apache-2.0) library code: docs/THIRD-PARTY.md.
ENABLE_APP_FM       ?= 1
ifeq ($(ENABLE_APP_FM),1)
ifeq ($(wildcard build/sdk/cpu.a build/sdk/media.a),)
$(warning ENABLE_APP_FM: build/sdk/cpu.a and media.a not found (tools/sdk/fm_libs.sh); the FM radio is left out)
override ENABLE_APP_FM := 0
endif
endif
# FM broadcast TRANSMIT in the FM RADIO app (0 there): carrier, tone or a Morse ID on 87.5-108 MHz from the MCU's own
# FM block (src/platform/jl_sdk/fmtx.c, JieLi's fm_emitter). Its only output pin on this board is PB11 (the power
# switch sense) with no antenna: a few metres. Works on a radio (2026-11-29). No mic: the MCU gets only its loudness. Needs ENABLE_APP_FM.
ENABLE_APP_FMTX     ?= 0
ifneq ($(ENABLE_APP_FM),1)
override ENABLE_APP_FMTX := 0
endif

# The BLE backend: Bluetooth Low Energy scanning and advertising on JieLi's own controller library, run from our
# main loop (src/platform/jl_sdk/bt_le.c, bt_glue.c), only while a Bluetooth app uses it. Needs build/sdk/btctrler.a
# (sh tools/sdk/fm_libs.sh <sdk clone>) and the FM radio's glue (ENABLE_APP_FM); without them the build has no
# Bluetooth (src/bt/bt_none.c) and the Bluetooth apps say so. Closed (Apache-2.0) library code: docs/THIRD-PARTY.md.
ENABLE_BT_LE        ?= 1
# Only paired phones and PCs may use the Bluetooth serial link (BT SERIAL, BT CHIRP, installing apps over Bluetooth):
# an unpaired one is refused and has to pair, which works only in pairing mode (5 in those apps) until a phone has
# paired. 0 = pairing is offered but not needed.
ENABLE_BT_PAIRED_ONLY ?= 1
# Classic Bluetooth, for apps that use headphones, speakers (AUDIO LINK) or a serial port: the controller and a way for
# apps to send it standard HCI (BT_HciSend). About 25 KB of the system's room. It starts only when an app asks for it
# (docs/BLUETOOTH-CLASSIC.md). Needs ENABLE_BT_LE.
ENABLE_BT_CLASSIC   ?= 0
ifeq ($(ENABLE_BT_LE),1)
ifneq ($(ENABLE_APP_FM),1)
$(warning ENABLE_BT_LE needs ENABLE_APP_FM (its glue and libraries); Bluetooth is left out)
override ENABLE_BT_LE := 0
else ifeq ($(wildcard build/sdk/btctrler.a),)
$(warning ENABLE_BT_LE: build/sdk/btctrler.a not found (tools/sdk/fm_libs.sh); Bluetooth is left out)
override ENABLE_BT_LE := 0
endif
endif
ifneq ($(ENABLE_BT_LE),1)
override ENABLE_BT_CLASSIC := 0
endif

# Debugging aids for bring-up: the FM app's debug lines (step trace, heartbeat, live counters), the FM cable monitor
# and the FM log on the cable UART. Crash readouts (screen and cable) stay in either way. Off for normal use.
ENABLE_DEBUGGING    ?= 0
# Remote control: the radio's screen text, state and keys from a PC or phone (web/remote.html, tools/radiomon.py),
# over the cable and over Bluetooth once BT SERIAL's REMOTE is on (src/app/monitor.c). Reads, key presses, settings and the power-on picture;
# ENABLE_DEBUGGING adds memory and register writes.
ENABLE_REMOTE       ?= 1
# Receive priority: a call while an app is open plays and takes over the app's top bar, the app stays open (one that has
# the receiver checks the side once a second, a few ms each, and waits while the call lasts). Never during cable programming or transmitting.
ENABLE_RX_PRIORITY  ?= 1
# Morse heard on receive read live on the main screen, on the bottom line as DTMF ("CW ..."; src/radio/morse.c).
ENABLE_CW_DECODE    ?= 1
# scanning looks only at the level until something is there, as OneOfEleven's fast scan on the UV-K5 (app.c, scan_hop)
ENABLE_FAST_SCAN    ?= 1

# The input feature (src/app/input.c): the open app reads the keypad and both PTTs as levels and timestamped edges, and
# claims a contact so the core leaves it alone (src/app/input.h, SYS_Feature id 1). Off: src/app/input.c is not built and
# SYS_Feature stays in the image, answering NULL, so an app that uses it still installs and works with key() only.
ENABLE_INPUT        ?= 1

# Optional 16-character channel names with single-line 9x12 scrolling. Uses the built-in 9x12 font;
# a selected 9x12 NAME slot takes priority. Existing apps and CHIRP retain their 12-character interface.
ENABLE_CHANNEL_NAMES16 ?= 0

# PTT-A and PTT-B read from each other's pins, for a radio wired the other way round (hardware V1.0 came out so,
# issue 62). The update mode is not changed: it keeps reading PA4.
ENABLE_SWAP_PTT     ?= 0

FEATURE_FLAGS := -DCHANNEL_NAMES16=$(ENABLE_CHANNEL_NAMES16) -DINPUT_ENABLE=$(ENABLE_INPUT) -DPROGRAM_ENABLE=$(ENABLE_CHIRP) -DPROGRAM_SCREEN_TEST=$(ENABLE_SCREEN_TEST) \
                 -DSETTINGS_ENABLE_SAVE=$(ENABLE_SAVE) -DRADIO_ENABLE_TX=$(ENABLE_TX) -DLCD_HW_SPI=$(ENABLE_LCD_SPI) \
                 -DTXLOCK_REGIONS=$(ENABLE_REGIONS) -DTXLOCK_REGION=$(REGION) -DTXLOCK_UNLOCK=$(ENABLE_TX_UNLOCK) \
                 -DKEYTEST_ENABLE=$(ENABLE_KEYTEST) \
                 -DAPP_SPECTRUM_ENABLE=$(ENABLE_APP_SPECTRUM) -DAPP_METER_ENABLE=$(ENABLE_APP_METER) \
                 -DAPP_CHANNELS_ENABLE=$(ENABLE_APP_CHANNELS) -DAPP_SYSINFO_ENABLE=$(ENABLE_APP_SYSINFO) \
                 -DAPP_SNAKE_ENABLE=$(ENABLE_APP_SNAKE) -DAPP_FM_ENABLE=$(ENABLE_APP_FM) -DAPP_FMTX_ENABLE=$(ENABLE_APP_FMTX) \
                 -DAPP_APRS_ENABLE=$(ENABLE_APP_APRS) -DAPP_SUBGHZ_ENABLE=$(ENABLE_APP_SUBGHZ) -DAPP_MORSE_ENABLE=$(ENABLE_APP_MORSE) -DAPP_FCOPY_ENABLE=$(ENABLE_APP_FCOPY) -DAPP_WEATHER_ENABLE=$(ENABLE_APP_WEATHER) -DAPP_HEARD_ENABLE=$(ENABLE_APP_HEARD) \
                 -DAPP_WATERFALL_ENABLE=$(ENABLE_APP_WATERFALL) -DAPP_FREQLIST_ENABLE=$(ENABLE_APP_FREQLIST) -DAPP_MARINE_ENABLE=$(ENABLE_APP_MARINE) \
                 -DAPP_TIMER_ENABLE=$(ENABLE_APP_TIMER) -DAPP_HAMREF_ENABLE=$(ENABLE_APP_HAMREF) \
                 -DAPP_BTSCAN_ENABLE=$(ENABLE_APP_BTSCAN) -DAPP_BTINFO_ENABLE=$(ENABLE_APP_BTINFO) \
                 -DAPP_BTBEACON_ENABLE=$(ENABLE_APP_BTBEACON) -DAPP_FINDHUB_ENABLE=$(ENABLE_APP_FINDHUB) -DAPP_TEXT_ENABLE=$(ENABLE_APP_TEXT) -DAPP_BTSERIAL_ENABLE=$(ENABLE_APP_BTSERIAL) \
                 -DAPP_BTCHIRP_ENABLE=$(ENABLE_APP_BTCHIRP) -DBT_LE_ENABLE=$(ENABLE_BT_LE) -DBT_CLASSIC_ENABLE=$(ENABLE_BT_CLASSIC) -DBT_PAIRED_ONLY=$(ENABLE_BT_PAIRED_ONLY) \
                 -DDEBUGGING=$(ENABLE_DEBUGGING) -DRX_PRIORITY=$(ENABLE_RX_PRIORITY) -DCW_DECODE=$(ENABLE_CW_DECODE) -DFAST_SCAN=$(ENABLE_FAST_SCAN) -DREMOTE_ENABLE=$(ENABLE_REMOTE) -DSWAP_PTT=$(ENABLE_SWAP_PTT)
# CHIRP over the BLE serial link (the BT CHIRP app of the apps repo): the BLE backend and CHIRP programming
ifeq ($(ENABLE_BT_LE)$(ENABLE_CHIRP),11)
FEATURE_FLAGS += -DPROGRAM_BT=1
endif
