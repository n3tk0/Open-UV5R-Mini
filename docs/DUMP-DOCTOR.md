# Dump doctor: flash from a dump of the radio (error 0x88)

`tools/uv5r_dump_doctor.py` is a GUI that takes a radio from a case-open backup to a full cable flash whose last
check is expected to pass on that radio. It is meant for NRFB V0.05 radios, which often end a full flash in `0x88`
([NRFB05-RECOVERY](NRFB05-RECOVERY.md)), and works the same way for the other kinds.

**Status (2026-12-25):** tested on the PC only, against synthetic flash images and the emulated radio
(`tests/dump_doctor_host.py`). Not tried on a radio. The loader model comes from the 1.1.2 loader's disassembly.

```powershell
python tools/uv5r_dump_doctor.py            # GUI, Bulgarian or English
python tools/uv5r_dump_doctor.py analyze firmware/backups/internal-a.bin --stock firmware/stock-nrfb-v0.05-hw1.7.ufw
python tools/uv5r_dump_doctor.py build --dump firmware/backups/internal-a.bin --stock firmware/stock-nrfb-v0.05-hw1.7.ufw `
    --firmware build/open-uv5r-mini-nrfb-v0.05.ufw -o build/matched.ufw --emu
```

## Steps in the GUI

| Tab | What it does |
| --- | --- |
| 1. ESP32 | Shows the wiring for the chosen board ([jl_usbkey](../tools/jl_usbkey/README.md): ESP32 dev module, ESP32-C3 Super Mini, XIAO ESP32-C3, LOLIN C3 Pico), uploads the key sender with PlatformIO and listens to its serial output. When it reports `D+ went high`, the GUI looks for the disk. |
| 2. Dump | Finds the `BR23 UBOOT1.00` disk, reads the 1 MB internal flash twice with jl-uboot-tool into `firmware/backups/` and compares the reads ([DUMP](DUMP.md)). |
| 3. Analysis | Walks the flash areas as the loader does and compares the dump with the stock file. With the stock file it also says what an ordinary full flash would end with on this radio. |
| 4. Build | Runs the usual image checks (`uv5r_flasher.check_image`) on an Open file or on stock, then makes the matched image. |
| 5. Rehearsal | The emulated radio starts from the dump and runs the loader's check after the write: the ordinary image, then the matched one. |
| 6. Flash | Unlocks only after the matched image passed the rehearsal. The same cable session as `uv5r_flasher.py`. |

The log says what to do next at each step (lines marked `➜`, also shown in the bar at the top).

## What the loader checks after a full update

From the 1.1.2 loader, function `0xC5A6` (byte-identical in the NRF 1.1.0 and NRFB 1.0.0 loaders):

1. The flash header at `0x1000` (key `0xFFFF`) passes its CRC.
2. Directory entries after it (key `0xFFFF`) are read until `app_dir_head`; each passes its CRC.
3. From the address it names (`0x4000`), areas follow one after another: a 32-byte header (chip key `0xB50F`, block
   key counted from `0x4000`, read in 32-byte blocks aligned to that address, `0xCE88`), then `length - 32` data bytes.
   A header CRC failure gives `0x85`. The data CRC (CRC-16/XMODEM, of the decrypted data when bit 7 of header byte 12
   is set, `0xBCAE`) must equal header bytes 2-3, or the result is `0x88`.
4. The walk succeeds at the first header whose 16-bit field at `+14` is not 0. Otherwise the next area starts right
   after this one's data.

`app_area_head` has `+14 = 0`, so the walk goes into `tone`, whose header is at `0x7BE4C` on NRFB V0.05 and whose
data the cable mostly never writes. `tools/jl_chain.py` is this walk on the PC.

## The matched image

Only the bytes from the area after the app (the `tone` header) to the end of `flash.bin` (`0x7C000`), and the
`.ufw`'s own CRCs, may change. Everything the loader and the bootloader check in the app area stays as in the
ordinary image. The first strategy that makes the modelled check pass is used:

| Strategy | The bytes over the tone area |
| --- | --- |
| `none` | The ordinary file already passes on this radio. Nothing changes. |
| `own` | Copied from the dump: the radio's own tone header and first data bytes, as the factory wrote them. |
| `reseal` | The tone header (the radio's own if the dump has one there) with the data CRC of what the radio really holds. |
| `reseal-last` | As `reseal`, and marked as the last area, for a radio whose later areas don't pass either. |

`own` writes the factory's bytes back, so after it the flash beyond the app area is what the radio left the factory
with. The two `reseal` strategies write a header that differs from both the file and the factory. Every full cable
update writes these bytes anyway (with the file's version). PR #85's recovery marks `app_area_head` instead and leaves
the file's tone header in front of the factory data.

## Limits

- Use a dump made **before** the first flash. After a flash, the bytes over the tone area are the file's, and `own`
  cannot bring the factory's back.
- Only for the radio the dump came from. The cable can't tell radios apart.
- The external flash (channels, calibration) is not part of this. Read it with [jl_extflash](../tools/jl_extflash/README.md)
  and keep a CHIRP copy.
- The model covers the walk as read from the code. If the radio still answers `0x88`, keep the cable in, save the byte
  log and stop: the loader waits for the file again at the next power-on.
