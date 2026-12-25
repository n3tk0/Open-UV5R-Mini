# Making a full backup (flash dump) of your radio

Do this **before** you put any custom firmware on a UV-5R Mini, ours or anyone else's. A dump is the only copy of what
makes your radio yours:

- the stock firmware exactly as your radio has it (Baofeng publishes only some versions),
- the voice prompts and the per-radio data written at the factory (internal flash `0x7C000`–`0x94000`),
- the calibration (external flash `0xF000`), your channels and settings.

With a dump you can always put the radio back exactly as it was, even if an update goes wrong and the radio won't start
(the [rescue route](TESTING.md#the-rescue-route)). Without one, a radio that loses its stock firmware may have no way back.


What works today, tried on one NRF V0.27 radio (2026-11-21): two full reads identical, and a full restore from the dump.
There is no cable-only way yet. The K1 cable reaches only one USB wire, so the case has to be opened.

## What you need

| Thing | Why |
| --- | --- |
| A small screwdriver, a soldering iron, thin wire | to reach three pads on the board |
| An old USB cable you can cut | its wires go to the radio's pads and the PC |
| An ESP32 dev board (3.3 V, never a 5 V Arduino) and two resistors, 220 Ω to 1 kΩ (220 Ω on the radio it was tried on) | it sends the key that starts the chip's download mode ([tools/jl_usbkey](../tools/jl_usbkey/README.md)) |
| A Windows PC with Python 3 and PlatformIO | to run the tools; Linux works too |
| kagaimiq's [jl-uboot-tool](https://github.com/kagaimiq/jl-uboot-tool), cloned next to this repository | it reads the flash |

## Steps

### 1. Wire it (once)

1. Battery out. Open the case.
2. Find the pads `G`, `M`, `P` and `V` ([where they are](RE-NOTES.md#measured-with-a-multimeter-v16-board-battery-out)).
3. Solder the USB cable: black to `G`, white to `M` (D−), green to `P` (D+). Tape off the red wire. **Leave `V` unconnected**:
   the battery powers the chip.
4. Solder the ESP32: GND to `G`, GPIO26 to `M` and GPIO25 to `P`, each through its resistor.
5. Battery back in. The case can stay open while you work.

### 2. Program the ESP32 (once)

```powershell
cd tools/jl_usbkey
pio run -t upload
```

### 3. Start the download mode

1. Unplug the K1 cable if it is in. Plug the radio's USB cable straight into the PC, not a hub.
2. Radio off.
3. Press **BOOT** on the ESP32. Its blue LED lights.
4. Switch the radio on within 5 seconds. The screen stays dark.
5. In Windows Device Manager, a disk named `BR23 UBOOT1.00` appears. If you see "Unknown USB Device" instead, the radio
   started normally: switch it off and try again.

Find its disk number (the tools need it). In PowerShell:

```powershell
Get-CimInstance Win32_DiskDrive | Where-Object { $_.PNPDeviceID -like '*BR23*' } | Select-Object DeviceID
```

It prints something like `\\.\PHYSICALDRIVE3`. Use **your** number below. Picking the wrong disk reads the wrong
drive, so check it.

### 4. Read the internal flash (1 MB) twice

In an **administrator** PowerShell, from this repository's folder:

```powershell
python ..\jl-uboot-tool\jluboottool.py --device \\.\PHYSICALDRIVE3 "read 0 0x100000 firmware/backups/internal-a.bin" "read 0 0x100000 firmware/backups/internal-b.bin"
```

About a minute. Then check that the two reads are the same:

```powershell
Get-FileHash firmware/backups/internal-a.bin, firmware/backups/internal-b.bin
```

The two hashes must match. If they don't, read again: the USB link dropped (a hub, a loose wire).

### 5. Read the external flash (2 MB)

The external chip holds the channels, settings and calibration. Switch the radio off and back into the download mode
(step 3): this read needs a fresh start, before jl-uboot-tool has run. Then build and run the reader as its
[README](../tools/jl_extflash/README.md) says:

```powershell
python tools/jl_extflash/extflash.py --device \\.\PHYSICALDRIVE3 -o firmware/backups/external.bin
```

About 20 seconds. Do it twice and compare the hashes as above.

### 6. Done

Switch the radio off and on: it starts normally. Copy the files from `firmware/backups/` somewhere safe as well (a USB
stick, your own private storage).

## Checking a dump

- [tools/uv5r_dump_doctor.py](DUMP-DOCTOR.md) does steps 3-4 and the checks below in a GUI, and then makes a full
  flash image that matches this radio (error 0x88 on NRFB V0.05).

- `internal-a.bin` is exactly 1 048 576 bytes, `external.bin` 2 097 152.
- On an NRF V0.27 radio, flash `0x1000`–`0x7C000` is byte for byte the stock file's `flash.bin`
  ([RE-NOTES](RE-NOTES.md#rom-usb-download-mode-works-read-and-write)).
- `python tests/settings_host.py` reads your settings from the dump if you have one.

## Putting it back

Only if you need to: the same mode, jl-uboot-tool writes it back one 4 KB sector at a time, and each is read back and
compared. That restored one radio byte for byte (2026-11-21). The commands are in jl-uboot-tool's README. Restore only a dump
from the **same radio**: another radio's calibration would be wrong for yours.

## Without opening the radio

Not a full dump, but worth having:

- **CHIRP** (Download from radio) saves your channels and settings, with stock firmware or ours.
- With our firmware, the [Tools page](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#tools) reads the power-on
  picture.

Neither keeps the stock firmware or the voice prompts.
