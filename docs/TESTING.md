# Flashing a radio, and getting back

**Flashing firmware can leave a radio unusable. You do it at your own risk.** Our firmware runs on one radio (NRF, stock
V0.27 before). No build is known to be safe to flash.

What nobody has tried on a radio yet is listed in [testing.md](../testing.md).

## Before the first time

1. **Know your radio.** Hold **8** while switching on: `5RMINI NRF` (stock V0.27) or `5RMINI NRFB` (stock V0.04). Files for one
   never go on the other. NRFB has run on one radio so far ([issue 1](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/issues/1): it starts, CALIB OK).
2. **Make a full backup.** The radio's calibration and its voice prompts are in no stock file; the radio has the only copy. The
   internal flash is read with the [rescue route](#the-rescue-route), the external one with [tools/jl_extflash](../tools/jl_extflash/README.md).
3. **Be ready to open the case.** The cable update mode is part of the app. If an app crashes before it gets there, only the rescue
   route is left.
4. Charge the battery. Keep the cable in and the battery on until the radio restarts.

## Ways to flash

| Way | For | How |
| --- | --- | --- |
| Web flasher | most people | <https://megathelegend.github.io/Open-UV5R-Mini/flash.html>, Chrome or Edge ([WEB-FLASHER.md](WEB-FLASHER.md)) |
| `tools/uv5r_flasher.py` | your own build, NRF only | [BUILDING.md](BUILDING.md), section 6. Has an emulated radio to practise on |
| Apps page | a radio that already runs our firmware (1.0.3 or newer) | apps and system updates over the cable or Bluetooth ([PATCH-UPDATE.md](PATCH-UPDATE.md)) |
| Rescue route | a radio that doesn't start | below |

The first two use the cable update mode: switch off, hold **PTT-A** and **=**, switch on, let go at `UPDATE...`. Stock and our
firmware enter it the same way. The radio drives the session: it reads the image at 9600 baud, stores the update loader that comes
with it, and hands over to that loader, which erases and writes `0x4000`–`0x7C000` ([UPDATE-MODE.md](UPDATE-MODE.md)).

The stock `.ufw` has no loader (its `ota.bin` is blank), so it can't be flashed as it is. The web page and `make ufw` add the one
from MM9PDY's to-stock patch. Before anything is sent, the container, the CRCs, the loader, the flash area, the stock bytes outside
the app and the update mode in the app are checked.

On a radio (one, NRF, 2026-11-22 and 2026-11-27): our firmware put on and stock put back with the cable, several times each way.
Unplug the rescue wires' ESP32 first: it loads the cable's lines.

## When something goes wrong

| What happened | What to do |
| --- | --- |
| The update stopped part-way | leave the cable in, take the battery out and put it back, switch on with **no keys** (the screen stays dark: the loader waits), flash the same file again. It goes on at 9600 |
| "Failed to open port" | another program has the cable: `radiomon.py serve`, CHIRP, a flasher |
| You want stock back | the web page's *stock* choice, **Stock** in `uv5r_flasher.py`, or Codeplug Studio's *Back to stock* |
| It starts, then crashes | hold PTT-A + `=` at power-on: the update mode comes before the rest of the firmware |
| It doesn't start, and PTT-A + `=` shows nothing | the rescue route |

### Crashes

The watchdog stays on and the main loop clears it, so a hang restarts the radio. The bottom line then says `RESTARTED`, or
`CRASH E1 01E0ABCD` (vector, address) for an exception. After two restarts in a row within 20 s of power-on the next start is a
**SAFE START**: the power-on picture, the beeps' DAC, broadcast FM in the VFO and Bluetooth don't start by themselves.

**Safe mode:** hold EXIT while you switch on. It is a safe start with receive and transmit off (also the FM radio), the
default colors, no home app or boot app, and no app mode (MODULATION). To get out of a mode that restarts the radio
(issue 186), set MODULATION to FM there. Menu settings are saved and apply at the next normal start.

## The rescue route

The AC695N has a factory programming mode in its mask ROM that needs no app. On this radio it takes an open case: the K-plug
reaches only USB D−, and the battery's USB-C port only charges.

1. Wire the pads `G M P` (ground, D−, D+; [measured](RE-NOTES.md#measured-with-a-multimeter-v16-board-battery-out)) to a USB
   cable straight into the PC, not a hub. Leave `V` unconnected. Unplug the K1 cable.
2. An ESP32 sends the key that starts the mode: [tools/jl_usbkey](../tools/jl_usbkey/README.md).
3. Read or write the flash with kagaimiq's [jl-uboot-tool](https://github.com/kagaimiq/jl-uboot-tool), one sector at a time.
   A full backup step by step: [DUMP.md](DUMP.md).

Done on one radio (2026-11-21): a full read, a test sector written and read back, and all 256 sectors restored from a backup,
equal byte for byte. There is no chip to clip a programmer onto: the flash is inside the AC695N's package.

`make flashimg BACKUP=<your internal backup>` makes a whole-flash image of our build for this route; only the app area differs
from the backup.
