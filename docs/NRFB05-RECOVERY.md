# NRFB V0.05 cable recovery after 0x88

This is an experimental option in the browser flasher and Python CLI for a radio that shipped
with NRFB V0.05, failed verification after a full transfer and still has
a waiting UART loader. Keep the original log. A black screen or result
`0x88` alone cannot identify this failure. The cable cannot distinguish
V0.04 from V0.05 or authenticate the loader already on the radio.

## Browser

In the web flasher,
choose hardware V1.7 and the original **NRFB V0.05**. Supply an unmodified matching
stock file. Build Open or load a normal, checked Open V0.05 UFW.

**If this flash just failed**, keep the same radio powered and connected. After
all 960 blocks and a final 0x88, the browser checks the recovery image and offers
**Retry with recovery**. Click once to authorize one attempt on the same port.
**Close** or Escape dismisses the offer. The byte log includes both attempts.
If the cable disconnects or the selected image changes, the offer expires.
There is no automatic write or repeat after a failed recovery.

**If the failure happened earlier**, in step 4 expand
**Experimental recovery after 0x88** only if the failed log shows all 960 blocks
and the loader is still waiting. Review all confirmations. Use **Choose port and recover**.
The browser prepares the change in memory and listens for the loader for up to 30 seconds.
On an error, stop and save the log. Never power off during a write.

The loader excludes the last 436 bytes sent and skips the retained resources
in this verification pass. Recovery cannot repair those resources or guarantee a boot.
The normal Flash button and the downloaded UFW keep the normal verification path.

## Optional cable check in the browser

**Check the cable first** is off by default. It is available on the retry prompt
and after selecting manual recovery. It adds about 2–5 minutes. Confirming
recovery authorizes one write if the check passes. **Cancel cable check** stops
before firmware transfer. Keep the tab visible and the radio connected.

The idea comes from [everythingsaspringpod’s Windows rescue tool](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/85#issuecomment-7976517400).
At 9600 baud the browser sends 50 padded greetings, each the size of a 512-byte
block reply (527 bytes on the wire). The padding is a generated pattern. The
test sends no firmware, header data, length acknowledgement or application ping.

After two accepted greetings the waiting loader asks for 512 bytes at offset 0.
The test counts two confirmations for this transition, ignores duplicate reads
and leaves the request unanswered. A timeout (0x87) can appear here. The next
greeting starts another round. At least 48 confirmations and a fresh greeting
after the last round are required on the same connection. Unexpected replies,
bad frames and timeouts can also stop the check. Save the byte log if it stops.

This is an experimental check of the link. It cannot identify the hardware,
guarantee the next transfer or diagnose a resource mismatch. The Python CLI uses
a nonblocking reader based on the same report. The optional cable check
runs in the browser only.

## Reproduce on a PC

Use Python 3.10+ and Node.js. The first four commands can run without any
firmware files. For the image tests, supply the original stock V0.05 file
and an ordinary Open V0.05 UFW, for example from `make ufw-nrfb05`.
The last command uses only the protocol emulator.

```sh
python tests/flasher_serial.py
python tests/nrfb05_recovery.py
node tests/web_flasher_result.mjs
node tests/web_recovery.mjs
python tests/nrfb05_recovery.py firmware/stock-nrfb-v0.05-hw1.7.ufw build/open-uv5r-mini-nrfb-v0.05.ufw
python tools/uv5r_flasher.py --cli --radio nrfb05 --recover-nrfb05 --port emu --stock firmware/stock-nrfb-v0.05-hw1.7.ufw --firmware build/open-uv5r-mini-nrfb-v0.05.ufw
```

Expect a matching emulated flash and valid app CRCs. The emulator does
not execute the V0.05 loader or test the retained resources. The image
tests check the measured CRC split, directory change, ordinary flasher
rejection and, for the original build below, the exact output SHA-256.

## What changes

The CLI checks the stock hash and all normal input checks. It extracts
the Open application and rebuilds the input using the pinned V0.05
reference with loader 1.1.2. The result must match byte for byte.
It then marks `app_area_head` as the last entry (little-endian 1 at
SoC `0x400E`) and repacks in memory with the same application.
Only the terminal field and its enclosing checksums may change.

The loader still checks the application. It stops before `tone`,
`cfg_tool.bin` and `eq_cfg_hw.bin`. The last 436 bytes sent (tone header
and prefix) are outside that verification pass. The retained factory
resources are neither repaired nor verified. A later ordinary full
update can hit the same error. A loader success does not prove that the
radio boots or that every function works.

The option keeps the rescue warning and asks for confirmation before
opening a real port. It listens at 9600 baud, sends no application ping,
and refuses to acknowledge any write length other than `0x78000`.
The stock-byte checks still reject a supplied recovery image. There is
no automatic retry or recovery file export.
Review [the risks](TESTING.md) before considering any hardware test.

## With a dump of the radio

A radio that has not been flashed yet can be backed up with the case open first. [DUMP-DOCTOR](DUMP-DOCTOR.md)
then makes the bytes over the tone area match that radio, so the loader's whole walk is expected to pass and
`app_area_head` keeps `+14 = 0`. Not tried on a radio.

## One hardware observation

A UKCA-marked GT-5R Mini, HW V1.7, `5RMINI NRFB`, originally V0.05,
reported `0x88` after 960 blocks of 512 bytes. The last UFW request
was at `0x3200`. A one-off image made with this directory change
returned `0x00` at 9600 baud. The owner confirmed Open booted and the
menu worked. The new CLI reproduced that image on a PC.

Open `v1.0.25-web-9269a36c-cbebdbe`, layout 4, system sum `57D6442F`

| UFW | SHA-256 |
| --- | --- |
| Ordinary | `ff93b1f12b77315816cccf0cde02ab0e9a2e558bf42efbff78b49fcc0166554c` |
| Recovery | `30b79a6b486926286d84c57a35f4ec9618dd40bbc1a78aeadf39b1c8af3abd13` |

Two post-recovery scans on that unit gave the same CRC-16/XMODEM values.

| Decrypted tone data | Bytes | V0.05 | Measured |
| --- | ---: | --- | --- |
| Supplied in UFW | 404 | 43F0 | 43F0 |
| Retained from SoC `0x7C000` | 96,764 | 9B52 | E425 |
| Whole payload | 97,168 | ED6B | 921C |

The retained CRC explains a verification failure even if every byte
sent arrived correctly. The following configuration header also failed
a combined name and CRC check. The reason for the differences is unknown.
See [loader verification](RE-NOTES.md#nrfb-v005-loader-verification).
