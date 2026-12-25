# Open-UV5R-Mini: the firmware's sources (paths from the repo root), for the open build (Makefile) and the
# Bluetooth edition built inside JieLi's SDK (tools/sdk/open_uv5r.mk, which leaves out src/main.c, src/start.S and
# src/bt/bt_none.c and adds src/platform/jl_sdk/). Include features.mk first: the ENABLE_ switches leave files out.
# src/variant/nrf.c is the kind of radio (NRF); the Makefile links src/variant/nrfb.c in its place for NRFB.

FW_SRC := src/main.c src/board.c src/variant/nrf.c src/app/app.c src/app/apptx.c src/app/input.c src/app/serial.c src/app/serialguard.c src/app/io.c src/app/light.c src/app/launch.c src/app/home.c src/app/rf.c src/app/appdata.c src/app/tot.c src/module/feature.c src/radio/radio.c src/radio/txlock.c src/store/calib.c src/store/channels.c src/store/zones.c src/radio/tones.c src/store/settings.c src/store/name.c src/app/battery.c src/app/flat.c src/radio/scan.c src/radio/scanskip.c src/radio/dualwatch.c src/radio/vox.c src/radio/dtmfseq.c src/radio/morse.c src/app/keytest.c src/app/program.c src/app/version.c src/update/update.c src/update/update_radio.c \
       src/driver/uart.c src/bt/bt_none.c src/driver/gpio.c src/driver/system.c src/driver/bk4819.c src/driver/st7735s.c src/driver/keyboard.c \
       src/driver/flash.c src/driver/io.c src/driver/backlight.c src/driver/ledpwm.c src/driver/adc.c src/driver/wire.c src/driver/mem.c src/driver/extflash.c src/driver/spi1.c src/driver/crypt.c \
       src/driver/irq.c src/driver/crash.c \
       src/ui/font.c src/ui/helper.c src/ui/theme.c src/ui/userfont.c src/ui/textentry.c src/ui/icons.c src/ui/screen_main.c src/ui/screen_menu.c src/ui/screen_help.c \
       src/app/apps.c src/app/spectrum.c src/app/meter.c src/app/chbook.c src/app/sysinfo.c src/app/snake.c \
       src/app/fmradio.c src/app/fmdiag.c src/app/bcast.c src/platform/jl_sdk/fmrx.c src/platform/jl_sdk/fm_glue.c src/radio/rds.c \
       src/ui/screen_apps.c src/ui/status.c \
       src/app/monitor.c src/app/monpic.c src/app/remset.c src/app/aprs.c src/radio/ax25.c src/radio/aprs.c src/radio/fskrx.c \
       src/app/subghz.c src/radio/ook.c \
       src/app/weather.c src/app/heard.c src/app/morseapp.c \
       src/app/fcopy.c \
       src/bt/le_adv.c src/app/btscan.c src/app/btinfo.c src/app/btbeacon.c src/app/btserial.c src/app/btchirp.c src/app/btpair.c \
       src/app/scratch.c src/app/audiolink.c src/module/loader.c src/module/shelf.c src/patch/patch.c src/app/updater.c src/app/taskman.c src/app/tasksys.c
FW_ASM := src/start.S src/update/handover.S

FW_SRC += src/ui/font6x6.c src/ui/font9x12.c

ifeq ($(ENABLE_KEYTEST),0)
FW_SRC := $(filter-out src/app/keytest.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_SPECTRUM),0)
FW_SRC := $(filter-out src/app/spectrum.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_METER),0)
FW_SRC := $(filter-out src/app/meter.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_CHANNELS),0)
FW_SRC := $(filter-out src/app/chbook.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_SYSINFO),0)
FW_SRC := $(filter-out src/app/sysinfo.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_APRS),0)
FW_SRC := $(filter-out src/app/aprs.c src/radio/aprs.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_FCOPY),0)
FW_SRC := $(filter-out src/app/fcopy.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_WEATHER),0)
FW_SRC := $(filter-out src/app/weather.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_HEARD),0)
FW_SRC := $(filter-out src/app/heard.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_MORSE),0)
FW_SRC := $(filter-out src/app/morseapp.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_SUBGHZ),0)
FW_SRC := $(filter-out src/app/subghz.c src/radio/ook.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_BTSCAN),0)
FW_SRC := $(filter-out src/app/btscan.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_BTINFO),0)
FW_SRC := $(filter-out src/app/btinfo.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_BTBEACON),0)
FW_SRC := $(filter-out src/app/btbeacon.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_BTSERIAL),0)
FW_SRC := $(filter-out src/app/btserial.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_BTCHIRP),0)
FW_SRC := $(filter-out src/app/btchirp.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_SNAKE),0)
FW_SRC := $(filter-out src/app/snake.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_WATERFALL),0)
FW_SRC := $(filter-out src/app/waterfall.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_FREQLIST),0)
FW_SRC := $(filter-out src/app/freqlist.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_MARINE),0)
FW_SRC := $(filter-out src/app/marine.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_TIMER),0)
FW_SRC := $(filter-out src/app/timer.c,$(FW_SRC))
endif
ifeq ($(ENABLE_APP_HAMREF),0)
FW_SRC := $(filter-out src/app/hamref.c,$(FW_SRC))
endif
# The input feature: off, no app can reach the contacts (module/feature.c answers NULL for it)
ifeq ($(ENABLE_INPUT),0)
FW_SRC := $(filter-out src/app/input.c,$(FW_SRC))
endif
# Bluetooth: the BLE backend on JieLi's controller instead of the stubs
ifeq ($(ENABLE_BT_LE),1)
FW_SRC := $(filter-out src/bt/bt_none.c,$(FW_SRC)) src/platform/jl_sdk/bt_le.c src/platform/jl_sdk/bt_ctl.c src/platform/jl_sdk/bt_stub.c src/bt/ssp.c src/platform/jl_sdk/bt_glue.c src/bt/gatt.c src/bt/smp.c
endif
ifeq ($(ENABLE_APP_FMTX),1)
FW_SRC += src/platform/jl_sdk/fmtx.c
endif
# FM: our FM files only with ENABLE_APP_FM
ifeq ($(ENABLE_APP_FM),0)
FW_SRC := $(filter-out src/app/fmradio.c src/app/fmdiag.c src/app/bcast.c src/platform/jl_sdk/fmrx.c src/platform/jl_sdk/fm_glue.c src/radio/rds.c,$(FW_SRC))
endif
