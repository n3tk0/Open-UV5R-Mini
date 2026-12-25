# Reverse-engineering notes (stock v0.27, `app.bin` at 0x01E00100)

## Display-mode presentation (2026-12-21)

SHOW A/B AS reorder the menu indices only: NAME, CH #, FREQ, NAME + FREQ.
Stock bytes 0x0D/0x0E still mean NAME=0, FREQ=1, NUMBER=2. The stock-format CPS
retains those option values too; the separate Open NAME + FREQ flags are unchanged.
[Scan and display presentation](SCAN-PRESENTATION.md).

## Optional channel-name suffix allocation (2026-12-18)

The stock channel remains 32 bytes and the installed-app `Channel_t` remains 36 bytes. Optional
characters 13–16 live in two external-flash sectors at `[0xBE000, 0xC0000)`, outside stock resources,
calibration, fonts, the picture, patch staging and app storage. `extflash_map.h` reserves the range;
the write fence opens it only with `CHANNEL_NAMES16`. The programming window at `0xD000` is virtual,
not a write into physical zone-extension space. [Format and limits](CHANNEL-NAMES.md).

## App storage capacity (2026-12-16)

Storage revision 2 exposes the usable 4076 bytes in each existing 4 KB data
sector. The 20-byte header and two-copy recovery format are unchanged. The
implementation keeps its small CRC read buffer and adds no permanent RAM.
Host checks cover full records across restart, legacy records, old table callers,
buffer limits and interrupted header/payload writes. Hardware save latency and
reception/control behavior still require measurement.


Addresses are from `tools/disasm.py` output for stock firmware `stock-nrf-v0.27-hw1.7.ufw`.

## RF chip: Beken BK4819 (same family as the UV-K5)

Evidence:

- **Bit-banged 3-wire SPI** in exactly the BK4819 framing: an 8-bit register address (bit 7 = read),
  then 16 data bits MSB first.
  - `sub_01E409C4` = `BK4819_ReadRegister(reg)`: ORs `0x80` into the address, clocks 16 bits in
    (mask `0x8000` shifted right), returns `u16`.
  - `sub_01E3E0B2` = `BK4819_WriteRegister(reg, value)`: sends `reg`, `value >> 8`, `value & 0xFF`.
  - `sub_01E3E056` = write one byte on the bus, `sub_01E3E042(5)` = short bus delay.
- `sub_01E4ECB4` reads REG_69, REG_6A, then REG_68, matching egzumer's
  `BK4819_GetCxCSSScanResult()` (CDCSS high/low, then CTCSS scan result, `& 0x1FFF`).
- `sub_01E40AA0` writes REG_47 = `0x6040 | table[af]`, matching `BK4819_SetAF()`. In one mode (byte `0x6A21` = 6) the
  base is `0x6640`, so its FM entry `0x100` gives `0x6740`: audio type 7, AM (the UV-K5's number too). Type 6 is the
  CTCSS low-frequency line; ours used it for AM until issue #60.
- Registers written (count of call sites):
  `00 02 07 08 09×16 10 11 12 13 14 19 1F 21 24 26 28 2A 30 32 33 36 37 38 39 3E 3F 40 43 47 48 49 4F 51 52 54 55 5C 5D 70 71 72 75 77 78 7B 7D`
  (16 writes to REG_09 = the AGC gain table that BK4819 init writes).
- Registers read: `0B 0C 0D 0E 24 30 33 3F 40 52 67 68 69 6A 70 7D`
  (REG_0C status/interrupts, REG_67 RSSI, REG_68–6A tone scan results).

Most of egzumer's `src/driver/bk4819.c` should therefore carry over almost unchanged; only the GPIO layer differs.

### FSK modem values for receiving Bell 202 APRS

From TA1JS's open UV-K5 firmware (Apache-2.0; values only, no code), whose author reports on-air reception with the same
chip. Used by APRS mode M1 (`src/driver/bk4819.c`); **not tried on this radio**.

| Register | Value | What |
| --- | --- | --- |
| `REG_70` | `0x80E0` | both tones on, tone 1 with gain 0 |
| `REG_71`, `REG_72` | 22714, `0x3065` | 2200 Hz and 1200 Hz |
| `REG_58` | `0x3FC3` | FSK on, 1200/2200 receive, RX gain 3, bits 7-6 = 3 |
| `REG_5A` | `0xFEFE` | 16-bit sync word: the flags after NRZI, found in either polarity |
| `REG_5C` | `0xAA30` | no CRC of the chip's own |
| `REG_5D` | (length − 1) << 8 | packet length |
| `REG_59` | `0x4000`, then `0x1000` | clear the receive FIFO, then start |

The "packet done" interrupt often never comes when the carrier ends early, so the FIFO is drained after 400 ms without
bytes.

### BK4819 pins (JieLi GPIO numbers, via `sub_01E0019C(pin)` → port registers)

| Signal | GPIO number | Port pin (if JieLi numbering PA=0, PB=16, PC=32) |
| --- | --- | --- |
| SCN (chip select) | 33 | PC1 |
| SCK | 10 | PA10 |
| SDATA (bidirectional) | 32 | PC0 |

Port register layout as used: `+0` OUT, `+4` IN, `+8` DIR (1 = input). `sub_01E0019C(pin)` returns the
port block for `pin` from a table at 0x01E00664 (`pin >> 4` selects the port, valid for pin ≤ 56).
The 0x1E0200 read between pin writes looks like a write-flush/barrier read.

## Tone tables

| Table | Address | Format |
| --- | --- | --- |
| CTCSS | 0x01E662A6 (code indexes from 0x01E662A2/A4) | `u16` Hz×10: 670, 693, 719, 744, 770, … (51 entries) |
| DCS | 0x01E667D0 | `u16` octal codes: 023, 025, 026, 031, … (105 entries) |

- `sub_01E4ED34`: nearest CTCSS lookup (tolerance 9, i.e. ±0.9 Hz), stores the result at RAM 0x198C0+492.
- `sub_01E4EE64`: DCS code match over 105 entries, including inverted codes (bit 22 rotate), using the
  Golay encoder `sub_01E4D81E`.

## Strings and UI

- Menu strings are stored in pairs (English, then GBK Chinese), each prefixed with an attribute byte `0x07`.
- Version strings near 0x01E655A0: `%s NRF`, `5RMINI`, `VER:%s`, `Radio:`, `NOMENU`.

## First boot of our firmware on a radio (2026-11-21)

Written to the internal flash over the ROM download mode (`tools/mkflashimg.py`), one radio (NRF V0.27):

- **Our key-test app runs and draws on the screen**: keys, PTT, BK4819 `REG_00` = `0x0008`, RSSI.
- **`0x02000000` is not a mask ROM.** The stock app copies 53,492 bytes of its own code from flash `0x01E6AAAC`
  to RAM `0` at start-up and runs it through the `0x02000000` alias. Its "ROM" helpers (P33 access, flash
  driver, interrupt masking, the update hand-over) live there. Calling them without that copy ran into whatever was
  in RAM and restarted the chip. Reading `0x02000000` over USB or with CPU loads returned that RAM, not code.
- **P33 interface** at `0x1E3E08` (+0 CON, +4 DAT), from the stock routine at RAM `0x58`/`0xA0`: CON bit 0 selects,
  bit 8 picks the bank for addresses with bit 15 set (`0x8099`); a byte goes out with DAT = byte, CON |= 0x10,
  wait while CON bit 1; read = `((a>>8)&3)|0x80`, `a&0xFF`, dummy `0x5E`; write = `(a>>8)&3`, `a&0xFF`, value;
  or = first byte `| 0x20`. Our version is in `src/bsp/ac695n.h`.
- **Speed** after the bootloader: about 0.75 turns of a volatile delay loop per µs.
- **The watchdog runs after the bootloader.** Without clears our app restarted at the same point each time;
  with `p33_or(0x80, 0x40)` through our own P33 access it **runs stably**.
- PB11 reads **high** when the power switch is turned off (seen on a radio, 2026-11-21: our first screen showed it the wrong way round; stock `sub_01E4C978` tests the same bit). The key-test app now powers off after 0.2 s high.

## Startup

See [FIRMWARE.md](FIRMWARE.md#appbin).

## LCD: Sitronix ST7735S, 128×128, RGB565

Driver functions:

| Function | Role |
| --- | --- |
| `sub_01E3E444(cmd)` | `ST7735S_WriteCommand`: CS (PB5) low, D/C = command via `sub_01E5714E(1, 0)`, send 1 byte, CS high |
| `sub_01E3E4A6(byte)` | `ST7735S_WriteData`: same with D/C = data (`sub_01E5714E(1, 1)`) |
| `sub_01E3E508(byte)` | write one data byte (used for window coordinates) |
| `sub_01E3E430(buf, len)` | SPI transmit buffer |
| `sub_01E3E3B8(hz)` | set SPI clock (always 20 000 000) |
| `sub_01E3E518(y, h)` | set window: CASET 32..159, RASET y..y+h-1 |
| `sub_01E3E53C()` | RAMWR (0x2C) |
| `sub_01E3E540(...)` | set window and push pixels |
| `sub_01E3F58A()` | clear screen: window rows 0..127, write 0x8000 bytes (128×128×2) |
| `sub_01E3D150(ms)` | millisecond delay |

Pins: **CS = PB5** (GPIO 21), **RESET = PB4** (GPIO 20), **backlight = PB7** (active high, `sub_01E41CA8`),
**D/C = PR1** (power-domain port, set by `sub_01E5714E` through the mask-ROM P33 routines),
**SCK = PB0, MOSI = PB1** (SPI1 at 0x1E1D00, port A; the stock's SPI base table at 0x01E64A90 is
SPI0/1/2 = 0x1E1C00/0x1E1D00/0x1E1E00, and the BR23 SDK's pin table gives SPI1 port A = PB0/PB1/PB2).

**Backlight dimming in hardware** (2026-12-16). The system's brightness levels (100/50/25/10 %) use Timer 0's PWM
output in hardware instead of a Timer 0 interrupt; 100 % and off stop the timer and drive PB7 as plain GPIO. JieLi's
public BR23 SDK (Apache-2.0, fw-AC63_BT_SDK; facts only): `br23.h` gives Timer 0 at `0x1E0400` (CON +0, CNT +4,
PRD +8, PWM +0xC); `cpu/br23/mcpwm.c` `timer_pwm_init` and the AC692N/AC695N manual's Tx_CON give CON bits 1:0 mode
= 1, bits 3:2 clock = 2 (24 MHz crystal), bits 7:4 prescaler = 1 (/4), bit 9 PWM_INV = 0 (high time = PWM register);
PRD = 24 MHz / (4 × 400 Hz) = 15000, PWM = PRD × percent / 100. The SDK's output-channel path does not set CON bit 8
(PWM_EN), which on these chips replaces the timer's own pin (PA5 here) with PWM; the signal goes through output
channel 0 instead: IOMAP CON1 (`0x1E511C`) bits 11:8 = 2 (`TMR0_PWM_OUT`; BR23 io map and gpio.h
`CH0_T0_PWM_OUT`). `gpio_output_channle` in the SDK's `cpu.a` (`gpio.c.o`) sets, for channel 0, both pulls on and
DIE = 0, OUT = 0, DIR = 0, which selects the special mux for channel 0. Output channel 0 was free (UART uses channel
1's UT1_TX in CON3 bits 20–23; `src/driver/uart.c`). Not yet tried on a radio; in particular, whether Timer 0 reaches
`TMR0_PWM_OUT` without CON bit 8 comes from the SDK's output-channel branch and was not measured here.

**Flashlight and green LED dimming** (2026-12-16). The motor PWM (MCPWM, `0x1E3000`) has fixed pins: PB6 is channel
2's L pin and PB9 is channel 3's H pin (`pwm_hw_h_pin`, `pwm_hw_l_pin` in the SDK's `cpu/br23/mcpwm.c`; registers in
`br23.h`, `JL_MCPWM_TypeDef`). Channel 3's L pin is PB10, the power latch, so only its H output is ever enabled
(`src/driver/ledpwm.c`). The red LED is PR0 and has no PWM. Both dim on one NRF radio (2026-12-16). The clock, the polarity and the
pins are from the SDK.

**SPI1 registers and DMA** (2026-11-23). Stock: BAUD (+4) = SPI clock / Hz − 1 (`sub_01E3E3B8`, 20 MHz; in the
emulator BAUD = 2); a DMA send clears CON bit 12, writes ADR (+0xC) then CNT (+0x10), `csync`, then waits for CON
bit 15 and clears it with bit 14 (`sub_01E3E430`, `sub_01E3E3DC`); the flash read sets CON bit 12 (receive). Stock's
own CON set-up (enable and mode bits) is not in code the emulator runs. JieLi's public SDK (fw-AC63_BT_SDK,
Apache-2.0; read for facts only) agrees and fills the gaps: `include_lib/driver/cpu/br23/asm/br23.h` has SPI1 =
CON, BAUD, BUF (+8), ADR, CNT and the IO map at **0x1E5118** (CON0..CON5, so the UART pin register 0x1E5124 is its
CON3); `cpu/br23/spi.c` has the CON bits (0 enable, 1 slave, 2 CS pin, 3 full duplex, 4 sample edge, 5 update edge,
6 clock idle high, 7 CS idle high, 10-11 width, 12 receive, 13 interrupt, 14 clear pending, 15 pending), its
`spi_open` mode (bits 3, 4, 5, 7 set, clock idle low) and the SPI1 port select, IO map CON1 (0x1E511C) bit 4: 0 =
port A (PB0 clock, PB1 out, PB2 in). Our driver: `src/driver/spi1.c`, self-tested at power-on by reading the
flash's JEDEC ID through it.

Visible area is 128×128. With MADCTL 0xA8 (MY | MV | BGR) the panel's columns are offset by 32
(CASET 32..159).

Init sequence (from board init `sub_01E485EC` at 0x01E48A10):

```c
// reset: PB4 high, 1 ms, low, 1 ms, high; then 60 ms
ST7735S_Cmd(0x11);                                   // SLPOUT  (then delay)
ST7735S_Cmd(0xB1); Data(0x05, 0x3A, 0x3A);           // FRMCTR1
ST7735S_Cmd(0xB2); Data(0x05, 0x3A, 0x3A);           // FRMCTR2
ST7735S_Cmd(0xB3); Data(0x05, 0x3A, 0x3A, 0x05, 0x3A, 0x3A); // FRMCTR3
ST7735S_Cmd(0xB4); Data(0x03);                       // INVCTR
ST7735S_Cmd(0xC0); Data(0x62, 0x02, 0x04);           // PWCTR1
ST7735S_Cmd(0xC1); Data(0xC0);                       // PWCTR2
ST7735S_Cmd(0xC2); Data(0x0D, 0x00);                 // PWCTR3
ST7735S_Cmd(0xC3); Data(0x8D, 0x6A);                 // PWCTR4
ST7735S_Cmd(0xC4); Data(0x8D, 0xEE);                 // PWCTR5
ST7735S_Cmd(0xC5); Data(0x12);                       // VMCTR1
ST7735S_Cmd(0xE0); Data(0x03,0x1B,0x12,0x11,0x3F,0x3A,0x32,0x34,0x2F,0x2B,0x30,0x3A,0x00,0x01,0x02,0x05); // GMCTRP1
ST7735S_Cmd(0xE1); Data(0x03,0x1B,0x12,0x11,0x32,0x2F,0x2A,0x2F,0x2E,0x2C,0x35,0x3F,0x00,0x00,0x01,0x05); // GMCTRN1
ST7735S_Cmd(0xFC); Data(0x8C);                       // PWCTR6 (ST7735S only)
ST7735S_Cmd(0x36); Data(0xA8);                       // MADCTL: MY | MV | BGR (landscape)
ST7735S_Cmd(0x3A); Data(0x05);                       // COLMOD: 16-bit RGB565
// sub_01E3E11E(128), clear screen (sub_01E3F58A)
ST7735S_Cmd(0x29);                                   // DISPON
```

## Scan progress bookkeeping

The scanner caches zone membership in RAM at start and on explicit edits, avoiding per-hop zone
flash reads. Display progress is an eligible-list ordinal, not a new receiver measurement or RF timer.
No storage layout or register change is involved. See `SCAN-DISPLAY.md`.

## Keypad: 4×4 matrix plus 4 direct keys

`sub_01E46C8C` is `KEYBOARD_Poll()`, the same scheme as the UV-K5's `keyboard.c`:

- **Rows** (outputs, active low): PA6, PA7, PA8, PA9. `sub_01E46C30(mask)` sets port A bits,
  `sub_01E46BD4(mask)` clears them (mask bits 6..9).
- **Columns** (inputs with pull-ups): PC2, PC3, PC4, PC5, read from SFR `0x1E5084` (port C IN), mask `0x3C`.
- Before scanning, all rows are driven low; if no column is low, it returns `0xFF` (no key).
- Then for scan step 0..4 it writes `set` mask then `clear` mask, waits, and reads the columns:

| Step | set (PA) | clear (PA) | Row driven low |
| --- | --- | --- | --- |
| 0 | 0x3C0 | 0x000 | none (keys wired straight to GND) |
| 1 | 0x380 | 0x040 | PA6 |
| 2 | 0x340 | 0x080 | PA7 |
| 3 | 0x2C0 | 0x100 | PA8 |
| 4 | 0x1C0 | 0x200 | PA9 |

Key codes (`u32` table at 0x01E65E94, 16 bytes per step; column 0 = PC2 … 3 = PC5):

| Step | PC2 | PC3 | PC4 | PC5 |
| --- | --- | --- | --- | --- |
| 0 (direct) | 0 | 3 | 4 | 2 |
| 1 (PA6) | 8 | 7 | 6 | 5 |
| 2 (PA7) | 20 | 19 | 18 | 17 |
| 3 (PA8) | 16 | 15 | 14 | 13 |
| 4 (PA9) | 12 | 11 | 10 | 9 |

### Key translation (`sub_01E4F1AA`, the 10 ms key/UI task)

The scan code indexes two byte tables at 0x01E65A98 (`id`, the digit value) and 0x01E65AAD (`event`),
and a 32-bit mask `0x000AEE00` marks the codes whose `id + '0'` is entered as a digit.
Press/hold/release state lives at RAM 0x198C0 (`r5`): debounce counter at +0, long press at 100 ticks,
repeat from 150 ticks (flags 16 = press, 32 = repeat, 64 = long, 128 = release).

| Code | Matrix position | id | event | Key (confidence) |
| --- | --- | --- | --- | --- |
| 9 | PA9 × PC5 | 1 | 0x10 | **1** (certain) |
| 10 | PA9 × PC4 | 2 | 0x10 | **2** (certain) |
| 11 | PA9 × PC3 | 3 | 0x10 | **3** (certain) |
| 13 | PA8 × PC5 | 4 | 0x10 | **4** (certain) |
| 14 | PA8 × PC4 | 5 | 0x10 | **5** (certain) |
| 15 | PA8 × PC3 | 6 | 0x10 | **6** (certain) |
| 17 | PA7 × PC5 | 7 | 0x10 | **7** (certain) |
| 18 | PA7 × PC4 | 8 | 0x67 | **8** (certain; has its own event, a second function) |
| 19 | PA7 × PC3 | 9 | 0x10 | **9** (certain) |
| 5 | PA6 × PC5 | 0 | 0x11 | `*` (inferred from the grid) |
| 6 | PA6 × PC4 | 0 | 0x13 | **0** (inferred from the grid) |
| 7 | PA6 × PC3 | 0 | 0x15 | `#` (inferred from the grid) |
| 12 | PA9 × PC2 | 0 | 0x17 | 4th-column key, row 1 (unknown) |
| 16 | PA8 × PC2 | 0 | 0x22 | 4th-column key, row 2 (unknown) |
| 20 | PA7 × PC2 | 0 | 0x18 | 4th-column key, row 3 (unknown) |
| 8 | PA6 × PC2 | 0 | 0x12 | 4th-column key, row 4 (unknown) |
| 0 | direct, PC2 | 0 | 0x50 | direct key (unknown; held with PA4 at power-on enters a special boot mode) |
| 3 | direct, PC3 | 0 | 0x1E | direct key (unknown) |
| 4 | direct, PC4 | 0 | 0x08 | direct key (unknown) |
| 2 | direct, PC5 | 0 | 0x1F | direct key (unknown) |

The digits form a 3×3 grid (columns PC5/PC4/PC3, rows PA9/PA8/PA7) with the PA6 row below it, so
`*`/`0`/`#` on PA6 follows the usual phone layout by the stock tables. Each key was pressed on a radio since: the table to go by is
[further down](#keypad-checked-on-a-radio-key-test-rows-readout-2026-11-21) and `src/driver/keyboard.h`.

### PTT, side keys and power

| Pin | Role | Evidence |
| --- | --- | --- |
| **PA4** | PTT (main / VFO A) | `sub_01E4D5BC` (PTT handler) starts TX when PA4 or PA12 is low; PA4 + direct key 0 at power-on enters a special mode (`sub_01E492C0`) |
| **PA12** | second PTT (VFO B) | same handler; flag RAM 0x198C0+2849 = 1 when PA12 is the one pressed, then it switches the active VFO (0x198C0+5878) to match before keying |
| **PB11** | power-off sense | `sub_01E4C978`: high for 25 ms (bit 11 of the IN register set) → save state, drop PB10, wait 250 ms, halt |
| **PB10** | power hold latch (high = stay on) | driven high in board init, low on power-off. It and the switch each hold the power (one NRF radio, 2026-12-01, `tests/powertest_app.c`): low for 2 s with the switch on, the power stayed; low and then the switch off, the power went before the firmware saw PB11 high; so the firmware can't switch the radio off while the switch is on. Kept high, the radio runs on with the switch off. Low and a loop that doesn't clear the watchdog: alive at 4.0 s, not at 4.5 s |
| PB2 | pulled-up input, no reader found yet | |

With the cable in and the remote control busy, PTT-B keyed by itself (Sean, radio, 2026-11-28): our debounce took one low
reading after a slow tick (fixed). Likely, not measured: cable data reaches PA12, as the K1 jacks carry both.

PA4 is PTT-A and PA12 PTT-B (checked on a radio).

Voice PTT uses a 40 ms contact filter, or 150 ms for a press within 500 ms of cable activity. While
an app claims both contacts it reads their levels and debounces them itself (CW RADIO: 5 ms); the startup
and LOCK PTT gates are the same in the main tick and in the contact poll inside a CW wait. A press held
through EXIT stays blocked from voice PTT until the physical contact and voice filter both clear.

On an NRFB Mini, CW sending was interrupted by `SERIAL WAIT`. An open guarded RF app that claims both PTT inputs
now pauses wired receive. Both transitions discard buffered bytes and partial wired commands. The operator reported
better CW sending on the NRFB test build. The physical source of the UART bytes remains unmeasured.

### TX/RX switching

`sub_01E3FC64(mode)` writes BK4819 REG_30 (egzumer's values):

| mode | REG_30 | Meaning |
| --- | --- | --- |
| 0 | 0x0000 | off |
| 1 | 0xBFF1 | RX on (`BK4819_RX_TurnOn`) |
| 2 | 0xC1FE | TX on (`BK4819_PrepareTransmit`) |
| 3 | 0x0302 | (unknown, short mode) |
| 4 | 0xC3FA | TX for tones/DTMF (assumed) |

The key task enters TX at 0x01E5051E: REG_51 = 0, REG_7D tweak, then mode 2.

CW mutes TX audio and disables deviation. NRF uses its usual TX preset and REG_30 = 0x0000 then 0xC1F6.
On NRFB, CW sets REG_52 = 0x028F and powers the muted TX blocks with REG_30 = 0x41F6. Both RF paths
stay off, the PA bias is zero and the PA gate stays closed. After 1 ms the driver raises CAL (0xC1F6)
and reads REG_0C bit 9 once per ms. A high third sample must be followed by three more locked samples
1 ms apart. Losing lock during confirmation aborts preparation. Lock checks continue while keyed.

Between attempts CAL stays low for at least 250 us. Attempts two to four can end at 2 ms if both
samples are low. The fourth keeps its full window if the fifth would no longer fit. The fifth needs
time for the low interval, 3 ms of acquisition and 3 ms of confirmation. The driver checks the 19 ms
limit from preparation entry again after the last PA check, before selecting TX on the fifth attempt.
With all earlier samples low the waits total 7, 10.25, 12.5, 14.75 or 17 ms, excluding register and
software time. At 40 WPM the gap is 30 ms and key-up through RX settling costs about 11 ms.

REG_30 = 0xC1FE opens the PA gate for a mark. Between marks the receive overlay restores the RX frequency
with its 700 Hz offset and selects beat audio (AF BB2), including for an FM VFO.

On one NRFB at 144.048 MHz with the PA off, the standard calibration locked in 96 of 120 trials. With the
synthesizer isolated during calibration, all 120 trials reported sustained lock after the TX circuitry started.
A later PA-off comparison on this radio found that isolated calibration pulses locked in 40/40 trials at
144.080 MHz but 0/40 at 145.650 MHz. Pulsing CAL with the muted TX blocks powered locked in 100/100 trials
at each of those two dial settings. In those 267 attempts all 200 locks at 3 ms were visible by
2 ms. A slower lock could be missed on a shortened attempt. These observations cover one board.

A trace on that radio recorded a final PA falling step serviced at 4.517 ms. It was due at 4 ms and exceeded the
old 0.501 ms overrun limit. The ramp uses the elapsed timer count to select the current bias step, allowing
about 0.75 ms of lateness. A stopped timer or a longer overrun closes the PA.

## GPIO setup (board init `sub_01E485EC`)

Generated with `python tools/re/gpio_init.py build/app.dis sub_01E485EC`:

| GPIO | Pin | Dir | Pull-up | Pull-down | Initial out |
| --- | --- | --- | --- | --- | --- |
| 1 | PA1 | out | - | - | 1 |
| 3 | PA3 | out | 0 | 0 | 1 |
| 4 | PA4 | in | 1 | 0 | - |
| 6 | PA6 | out | 0 | 0 | - |
| 7 | PA7 | out | 0 | 0 | - |
| 8 | PA8 | out | 0 | 0 | - |
| 9 | PA9 | out | 0 | 0 | - |
| 10 | PA10 | out | 0 | 0 | - |
| 12 | PA12 | in | 1 | 0 | - |
| 16 | PB0 | out | 0 | 0 | 0 |
| 17 | PB1 | out | 0 | 0 | 0 |
| 18 | PB2 | in | 1 | 0 | - |
| 20 | PB4 | out | 0 | 0 | 0 |
| 21 | PB5 | out | 0 | 0 | 1 |
| 22 | PB6 | out | 0 | 0 | - |
| 23 | PB7 | out | 0 | 0 | - |
| 24 | PB8 | out | 0 | 0 | - |
| 25 | PB9 | out | 0 | 0 | - |
| 26 | PB10 | out | 0 | 0 | 1 |
| 27 | PB11 | in | 1 | 0 | - |
| 32 | PC0 | out | 1 | 0 | - |
| 33 | PC1 | out | 0 | 0 | 1 |
| 34 | PC2 | in | 1 | 0 | - |
| 35 | PC3 | in | 1 | 0 | - |
| 36 | PC4 | in | 1 | 0 | - |
| 37 | PC5 | in | 1 | 0 | - |
| 39 | PC7 | out | 0 | 0 | - |

Known roles so far: PA4 PTT, PA12 second PTT, PA6–PA9 keypad rows, PC2–PC5 keypad columns,
PA10/PC0/PC1 BK4819 SCK/SDATA/SCN, PB4 LCD reset, PB5 LCD CS, PB10 power hold, PB11 power-off sense.
The rest are in the next section.

**PC0 (BK4819 SDATA) keeps its pull-up**, the only output pin with one. Register reads need it: without it the
1-bits float, and on a radio (2026-11-21) the RSSI read about 6 (-157 dBm) with a strong signal. The stock read
(`sub_01E409C4`) also sets the output latch high after switching the pin to input.

## UART fixed pins vs. the IO-map channels (2026-11-22)

`0x1E5124` holds one 4-bit field per UART for its own fixed pins: bits 3:0 UART0 (`sub_01E48246`), 7:4 UART1
(`sub_01E48318`), 11:8 UART2 (`sub_01E483DC`); the top bit of each field enables them. It reads `0x8888` when our
app starts, so all are on. The SDK's UART open (switch at `0x01E69F8A`) calls the routine for its UART: with an
option of 4 or more (the UART goes through the IO-map channels, as the cable UART does) it only clears the field's
top bit; with 0-3 it sets the top bit, writes the option into `0x1E511C` bits 3:2 and sets up that pin pair (one of
UART1's is PB0/PB1). Our CHIRP set-up first left bit 7 set: with the UART on, the screen (PB0/PB1 clock and data) went
white, with it off it was fine, whatever the routing (three test builds on a radio). `UART_FixedPinsOff` clears it; with it the screen works with CHIRP on (radio, 2026-11-22).
`0x1E5104` is read-only: it follows the USB pins (3 = both high, the idle cable line).

## Peripheral sweep of the stock code (2026-11-21)

Every GPIO and peripheral the stock app touches, from a static scan of `build/app.dis`. Made with three small
scripts in `tools/re/`: `periph_scan.py` (pins and SFR bases per function), `pin_uses.py` (what each pin set-up
does to the port registers) and `callers.py` (every call with its constant arguments). The speaker, the LEDs, the lamp, the battery and the band
switching have worked on a radio since; for the rest each row says how sure it is.

### Pin map, the rest of the pins

| Pin | Role | How sure | Evidence |
| --- | --- | --- | --- |
| **PB8** | speaker amplifier enable (high = on) | strong | `sub_01E400D6(n)` keeps six "wants audio" flags at RAM `0x19137`–`0x1913C` (odd `n` sets flag `(n-1)/2`, even `n` clears it, 0 clears all) and drives PB8 high while any is set. The tone player (`sub_01E4A67A`, `res/tone/B4`) sets PB8 directly; power-off (`sub_01E4C89C`) drops it |
| **PB6** | flashlight (LAMP) | strong | `sub_01E41906(0/1/2)` = off/on/toggle, state at `0x19136`. The key task toggles it when the side-key setting (`0x198C0+2831`) is 2, the third entry of the list `FM RADIO, VOX, LAMP, SOS` |
| **PB9** | green RX LED | likely | `sub_01E40CE0(0/1/2)` = off/on/toggle, state at `0x19135`. Switched on with `BK4819_SetAF(on)` and amp flag 2 when the squelch opens (`sub_01E4E408`), off on every return to RX and on TX |
| **PR0** | red TX LED | likely | `sub_01E418E0(0/1/2)` sets PR0 through P33 (`sub_01E5714E(0, x)`), state at `0x19134`. Switched on right after the TX checks pass (`0x01E5061A`) |
| **PC7** | receive front-end select (with BK4819 GPIO5) | strong for the switching, the names are guesses | `sub_01E41382(band, mode)`, below |
| **PA1** | the mic level for VOX, ADC channel 0 | strong | stock `0x01E50060` reads channel 0 (>> 2) and compares it with the VOX thresholds `21, 31, … 111` (`0x01E65721`, by VOX level; 8 lower while transmitting), then holds transmit for (VOX delay + 5) × 100 ms. `sub_01E4698A` (board init) clears DIE, pulls and output on PA1 and adds channel 0 to the ADC scan list (`sub_01E46964`, list at RAM `0x1A1D4`, 10 entries). **Loudness only, no voice** (a radio, 2026-11-29, sampled at 10.4 kHz while an "aaaaah" was said): a peak detector, 1 at rest, rising in steps at each wave to 130 of 1023 in 40 ms, then falling smoothly (time constant 0.62 s, ripple 0.3). So it cannot be a sound source. With a K-plug in the jack the built-in mic is off |
| **PB3** | battery, ADC channel 6 | strong | same function, channel 6. Stock `sub_01E46A30` reads channel 6 for the battery: the 10-bit result >> 2, shown as value × 435 / 10000 V and compared with the six thresholds at external flash `0xF200`. The ADC is at `0x1E3100` (+0 CON, +4 RES): CON = `0xF06E` \| channel << 8, then bits 4 and 6 set; bit 7 = result ready, bit 6 again starts the next (stock `sub_01E3CD74`, `sub_01E3CE94`) |
| **PA3** | external flash chip select | known | the external-flash routines; see "External SPI flash" |
| PB2 | pulled-up input | unknown | set in board init; no reader found (maybe the earphone or charge detect) |
| – | charging | no pin that can be read as it is | stock doesn't show it and nothing in it looks for it. On a radio (2026-11-30, charger in and out while ports A to D, the 16 ADC channels and the P33 registers were read five times a second; pins with their digital input off read 0): only the battery's voltage (PB3) changed. In: +65 mV at once, then +30 mV in 45 s. Out: -65 mV at once, then -20 mV in a minute. Loads: backlight 20 mV, another screen 15 mV. A slow rise is hard to see: the ADC's steps are 10.9 mV with hardly any noise to average over, and at 88 % the charger only raises it by about 1 mV a minute. So a charger that was in before the radio started can't be told from none. `BATTERY_Watch` (`src/app/battery.c`) decides by that |
| PA0, PA2, PA5, PA11, PA15, PD5 | low-power settings only | – | touched only by the sleep and power-off pin set-ups (`sub_01E48246`, `sub_01E48318`, `sub_01E483DC`, `sub_01E69ECC`, `sub_01E4751E`) |
| **PC6, PA5, PA0** (for a receive-audio wire) | PC6 looks free; PA5 and PA0 are wired to something | measured from inside, one NRF radio, 2026-12-01 (`tests/pinlook_app.c`, inputs and the chip's own pulls only) | **PC6**: follows the pulls fully (pull-down 0, pull-up 1023), drifts high when let go, held mid by both pulls it reads exactly 512 and never moves, in quiet and while someone talks at the radio (cable out; PA1, the mic's loudness, rose from 0 to 457 meanwhile). So it is not the microphone and carries nothing over about 3 mV. **PA5**: an outside pull-up, 697 of 1023 with the chip's pull-down. **PA0**: low even with the pull-up. JieLi's SDK (Apache-2.0, `adc_api.h`, `audio_adc.h`): SAR channels PA1 0, PA5 1, PA6 2, PA10 3, PA12 4, PB1 5, PB3 6, PB4 7, PB8 8, PB10 9, PC4 10, PC6 11, USB D+ 12, PC5 13; the audio converter's mic input is PC6, line-in 0 PA0. Which package pin PC6 is, and whether a pad reaches it: not known. Not D+ (pad `P`): the cable's update mode uses it |
| **BK4819 receive audio filters** (`REG_2B`, `REG_47`) | the K5 community's bit meanings hold on this chip | one NRF radio, 2026-12-01 (`tests/flataudio_app.c`, the speaker's audio recorded through a K1-to-TRRS cable into a laptop) | `REG_2B` bit 10 off: no 300 Hz high-pass, bit 9: no 3 kHz low-pass, bit 8: no de-emphasis (the low bits are transmit, kept). All three off: the noise reaches about 16 kHz instead of 7 kHz, 6 dB louder. `REG_47` bits 8-11, the audio's kind: 1 FM, 4 wide (about 15 kHz, quieter), 5 narrow (5 kHz), 8 nothing on the speaker. Below 300 Hz nothing in any setting, but the speaker amplifier or the laptop's input may cut it. A P25 control channel at 800 MHz came through as real frame syncs (360 symbols apart), too noisy for one frame header: the receiver is weak there |
| **The CPU's float unit** | there, and apps can use it | one NRF radio, 2026-12-01 (`tests/p25cpu_app.c`) | clang for pi32v2 does float in its library unless told `target("arch=r3")` (or `-mcpu=r3`); then it writes `rX = rY * rZ (f)` and the like, on the ordinary registers, so nothing else changes. The stock app uses the same add, subtract, multiply and divide 247 times. The P25 receiver (four levels) on a recording sent over the cable: the library 330 % of real time, the float unit about 20 %, the same results as the PC; its first stage at 600 000 samples a second about 7.5 % |
| **A receive-audio wire to PC6** | works; the radio chip's audio reaches the processor | one NRF radio, 2026-12-02 (soldered by its owner; `tests/pinlook_app.c` `a`, `tests/p25live_app.c`) | The FD6818 (QFN-32, the BK4819 copy) gives its audio on the leg at its bottom-left corner (pin 9 counting from the dot) to a small DC-blocking capacitor and on to the volume knob. The wire: the chip side of that capacitor, about 1 kΩ, then the empty two-pad footprint by the AC695N whose one pad is wired to pin 34 (MIC = PC6; the other pad leads to the mic bias parts and pin 37 VCOM, left empty). The AC695N pin numbers: the AC6951C LQFP48 pinout. DC-coupled: PC6 rests at about 470 of 1023 (about 1.5 V), the receiver's noise swings it 285 to 697; quiet, it moves 0.4 counts (sd). 12 % of the noise is below 300 Hz, where through the speaker and the jack there was none. The SAR converter on channel 11 with control word `0x004A` (no wait, divider 2): 4 µs a conversion, as steady as `0xF04E` (55 µs); paced from SYSTEM_Raw it gives 23 997 a second. Sampling inside an app, beside the P25 receiver, missed 14 % of the samples: a steady stream needs a timer interrupt, so the system now samples it on Timer 1 (`src/driver/wire.c`, `WIRE_Start`; not yet on a radio). The speaker amplifier is a TDA2822, one half used (pin 1 out, pin 7 in from the volume knob), so the processor's audio and the radio chip's mix before it. The system sets PC6 to an input without pulls at start (`IO_BootGuard` in `app/io.c`, called by `APP_Init`) |

The three LED/lamp helpers have the same shape: 0 = off, 1 = on, anything else = toggle. In SOS/alarm mode
(`sub_01E52FAE` at `0x01E53B48`) the stock code flips PB9, PB6 and PR0 once a second, PB9 and PB6 together and PR0
the other way.

### Band switching: BK4819 GPIOs plus PC7

`sub_01E4135C(mask, on)` sets BK4819 GPIO pins through `REG_33` (read it, clear `mask << 8` to make the pin an
output, set or clear `mask` in the low byte). The band comes from the frequency (`sub_01E3F682`/`sub_01E3F6AA`,
frequency in 10 Hz units) into RAM `0x198C0+5918`:

| Band | Range | RX: PC7 / GPIO5 (0x20) | TX: GPIO3 (0x08) / GPIO4 (0x10) |
| --- | --- | --- | --- |
| 0 | below 200 MHz | high / 0 | 1 / 0 |
| 4 | 108.000–135.999 MHz (airband) | high / 0 | 0 / 0 (no TX path) |
| 2 | 200–300 MHz | high / 0 | 0 / 0 |
| 3 | 300–400 MHz | low / 1 | 0 / 1 |
| 1 | 400 MHz and up | low / 1 | 0 / 1 |

`mode` is 0 = idle (GPIO3 = GPIO4 = 0, PC7 high, GPIO5 = 1), 1 = RX, 2 = TX. So GPIO3 is the VHF transmit path and
GPIO4 the UHF one; PC7 and GPIO5 pick the receive front end. Bands 2 and 4 get no transmit path at all.

### Calibration: in the external flash, not at `0x93000`

### Settings and VFO logs (external flash)

The stock app keeps its settings and the two VFOs as logs, one 4 KB sector each (checked on one radio's dump: all
slots pass their CRC):

| Log | Header (slot bitmap) | Slots | Slot | Wrap |
| --- | --- | --- | --- | --- |
| VFO A and B | `0x8000`, 8 bytes | from `0x8010`, 0x42 bytes: A (32), B (32), CRC-16/XMODEM of the 64 | written after the current one while it is ≤ 59 | erase `0x8000`, write slot 0 (`0x01E40836`) |
| settings | `0x9000`, 6 bytes | from `0x9010`, 0x60 bytes: 64 setting bytes, 30 zero, CRC of the first 0x5E | while ≤ 40 | erase `0x9000`, write slot 0 (`sub_01E40620`) |

The header is one bit a slot, bit 0 of byte 0 first; the first bit still set is the current slot (`sub_01E40386`).
A save writes the next slot, then clears the current slot's bit (byte `index / 8` written with `FE FC F8 F0 E0 C0
80 00`[index % 8], table `0x01E5C06D`). The settings save is skipped when the slot would be the same. Programs are
split at 256-byte pages (`sub_01E40526`); erase is `06`, `20` + address, then status `05` until bit 0 clears
(`sub_01E40586`). VFO record byte 18 is 4 on every airband record and 0 on all others in one radio's log: not the
band index; not traced.

Ours: the 48 bytes after the last settings slot, `0x9FD0`–`0x9FFF`, are in neither log's slots. FIND HUB's key is there
(`SETTINGS_TAIL`, `src/store/settings.h`); our erase of the sector carries them over, stock's doesn't.

The calibration is a plain (unencrypted) table at **external flash `0xF000`–`0xF27F`**, read row by row at
power-on by `sub_01E48E22` (16-byte rows into RAM `0x6AF8` and on; read with `sub_01E3EAEE(addr, buf, len)`).
Codeplug Studio has a field-by-field map (its `docs/reference/radios/baofeng/uv-5r-mini/calibration.md`, traced on
V0.04); the V0.27 code agrees where checked here:

| Where | What | V0.27 evidence |
| --- | --- | --- |
| `0xF000` / `0xF080` / `0xF040` | PA bias frames for power index 0 (High), 1 (Low), 2; each four 16-byte rows: +0x00 UHF ((MHz − 400) / 10), +0x10 VHF ((MHz − 130) / 3, at most 15), +0x20 200 MHz band ((MHz − 200) / 5), +0x30 350 MHz band ((MHz − 350) / 5, zero = no TX) | row pointer tables at `0x01E6574C` (by band, then power index) and the index sums at `0x01E50522`–`0x01E505F2` |
| | `REG_36` = bias << 8 \| gain; gain `0xFF` / `0xD7` / `0xFF` by power index; bias 0 = `0x007F` (PA off) | `sub_01E4DA78`, table `0x01E5DF02` |
| `0xF0C0` / `0xF0D0` | squelch open / close thresholds, levels 0–9, written to `REG_78` minus a per-frequency offset | (Codeplug Studio) |
| `0xF0E0`, `0xF0F0`, `0xF100`, `0xF110` | squelch offsets: UHF, VHF, 200 MHz, 350 MHz. Below 130 MHz and at 180–199 MHz the open threshold is `0xF0C9` minus `0xF0F0` (the first VHF offset, not the one the frequency indexes), close = open − 3 | (Codeplug Studio); the out-of-band case `sub_01E50F1C`, seen at 120, 185 and 195 MHz |
| `0xF200` | battery level thresholds, 6 bytes | (Codeplug Studio) |
| `0xF210`–`0xF215` | mic sensitivity, sub-tone levels, AF gain | (Codeplug Studio) |
| `0xF216` | frequency trim index `i`, 0 to 16, 8 = none; 17 or more (including `0xFF`) is treated as 8. Every `REG_38`/`REG_39` write is moved by `d = f * 5 * abs(i - 8) / 10,000,000` (`f` in 10 Hz units, 32-bit, truncated): `f - d` for `i < 8`, `f + d` for `i > 8`. Stock reads it from a 17-entry table `40 35 … 5 0 5 … 40`, which is `5 * abs(i - 8)`. The same on all three stock versions. Stock also adds it to the frequency it reads back from `REG_0D`/`REG_0E` in its frequency search; ours reads none back | `sub_01E4D730` (V0.27), `sub_01E4D90A` (V0.04), `sub_01E4D900` (V0.05) |
| `0xF230` | BCD band limits for the programming software; not used by the radio | `sub_01E4CCDA` reads it for the clone reply |

The menu offers "High" and "Low" only (strings at `0x01E5C1EC`). Read with our own code (`src/store/calib.c`) from a dump of
one radio: High 0xD7 / Low 0x96 at 145 MHz, High 0xD2 / Low 0x96 at 446 MHz, nothing at 350 MHz; squelch 3 opens at
an RSSI count of 108 at 145 MHz (about −106 dBm if the count is in the RSSI register's 0.5 dB steps). It is unique
to each radio: our code writes nothing near it (`src/driver/extflash.c` refuses all but three areas).

Read again on 2026-12-05 over the link (`!set put 5 N` then `!bk 78`, the channel's squelch and its register), the
thresholds are a one-count staircase: `0x0000` at level 0, then `0x6A69`, `0x6B6A` … `0x7271` at levels 1 to 9 — one
count a level, 106 to 114, which with the RSSI register's 0.5 dB steps and count 0 at −160 dBm is −107 to −103 dBm. A
station on 162.400 that the receiver measured at −118 dBm (count 84) opened no level but 0, and squelch 0 wrote `0x0000`
with the audio heard (`0x6140`) — the RF, audio and register paths were all fine. Whatever the stock code makes of
`0xF0C0`, those bytes are not a set of thresholds a level can be picked from on this radio, so `CALIB_Squelch` uses
stock's own formula (level 1 at −122 dBm, 2.5 dB a level, 3 counts of close hysteresis) whenever the nine levels span
fewer than 16 counts, and the calibrated table otherwise.

Internal flash `0x93000` (the sector before `VM`) is 4 KB of high-entropy data, not this table, and the app
never reads it directly. It may be JieLi's own factory data; its last 32 bytes (`0x93FE0` NRF, `0x94FE0` NRFB) are
the per-radio record at the end of `PRCT`. `VM` itself holds only a few short JieLi records
(`0x94000`–`0x94174` on this radio). Keep both untouched (AGENTS.md rule 6).

The other areas of one radio's dump (2026-11-21): `0x8C000`–`0xC0000` and `0xC9000`–`0x200000` are blank, the power-on picture is
between them. Ours has apps at `0x100000`–`0x200000` ([PATCH-UPDATE](PATCH-UPDATE.md), "The shelf").

### The instruction cache

After each erase and program stock calls a routine in RAM (`0x020005D2`, flash `0x01E6B07E`) with the flash controller locked, which
empties the cache lines of the changed addresses:

| What | How |
| --- | --- |
| Lines | 128 sets × 4 ways of 32 bytes |
| Tags | `0xFC000` + set × 16 + way × 4; the low 13 bits are address bits 12–24 |
| A line's address | `(tag << 12 & 0x01FFF000) + (set << 5)`; a tag of 0 is an empty line |
| Access | bits 8–10 of `0x101000` off first, the old value back after |

Ours: `FLASH_DropCache` in `src/driver/flash.c`. Not tried on a radio yet.

### Audio: the MCU's DAC, FM radio inside the MCU

- **Audio DAC: used.** The voice prompts and tones (`res/tone/*.wtg`, `*.sin` in the internal flash at
  `0x7C000`) are decoded by JieLi's audio code and played through the AC695N's own DAC. Audio set-up:
  `sub_01E48CB4` (reads DAC trims from `VM` items 88 and 92). Registers: digital volume at `0x1E2F20`/`0x1E2F24`
  (four 16-bit channels, `sub_01E37C72`), analog gain 5 bits per channel at `0x1E19C4` (`sub_01E37C08`), DAC
  enable bit 31 of `0x1E19C8` (`sub_01E37CDA`). So the audio block is at `0x1E2F00` and its analog side at
  `0x1E19C0`.
- **Receive audio** goes from the BK4819 to the speaker without the MCU: stock only unmutes the BK4819
  (`BK4819_SetAF`), asks for the amp (PB8) and lights PB9. The LM2904 dual op-amp is probably where the BK4819
  audio and the MCU's DAC are mixed before the amp (not traced on the board). Both are mixed **before the volume knob**:
  the FM radio (on the DAC) gets quieter with it too (Sean, 2026-12-01). So an app's decoded voice can't be parted from the
  raw signal by the knob, only by the BK4819's own level, `REG_48` (gain bits 4–9, its DAC gain bits 0–3; `0xB3BF` at start).
  BUZZ TEST (`tests/buzz_app.c`) steps it down: at `0xB3B0` (DAC gain 0, Sean's choice by ear) the raw buzz is quiet and the
  receive-audio wire still swings 28 counts, which the P25 decoder takes in simulation (`tests/p25_host.py`, swing 7 and up).
- **MCU audio input (mic/line-in ADC): only in the Bluetooth call path.** Radio receive audio is never fed into
  the MCU and back out of the DAC (with a K-plug in the jack the speaker and the built-in mic are both off): no line-in pass-through is started (the `adc_linein` and `mic_stream` tasks
  sit in the task table at `0x01E6432C`/`0x01E6435C`, but no code names them). The one place that opens an audio
  input is JieLi's Bluetooth hands-free handler (`sub_01E49B56`): an 8 kHz CVSD or 16 kHz mSBC encoder for a phone
  call over Bluetooth, with echo cancelling (`audio_enc`, `aec`). Whether the radio ever enters that mode, and what
  (if anything) is wired to the MCU's mic pin, is open. JieLi's SDK has the mic on PC6, a pin stock
  never sets up; not measured. PA1 is not it: loudness only (see the pin table). VOX, tones and DTMF are all done by the BK4819.
- **FM broadcast radio: the AC695N's built-in FM receiver** (`fm_inside`, `sub_01E4B3D0`/`sub_01E4B49A`/`sub_01E4B688`),
  87.5–108.0 MHz in 100 kHz steps (frequency at `0x198C0+104`, set by `sub_01E3DE8E`), heard through the DAC.
  It is a driver in a one-entry table at `0x01E00674` (name at +20; functions: `0x01E3D184` open, `0x01E3DD50`,
  `0x01E3DE4C`, `0x01E3DE80`, `0x01E3DE8A`). Not a tuner chip: the open function sets the band (8750–10800, step
  100), allocates about 10 KB (6040 + 36 + 4096 + 8 bytes), fills a table of fixed-point filter coefficients, gates a
  clock (`0x1E0010` +52 bit 24, CON bits 22–23 = 1) and installs interrupt 43 (handler `0x02003D8A`, in the RAM
  code). The front end is a block at `0x1F1700` (+0 CON, bits 0 and 3 on; +8, +12 bit 31), tuning goes through RAM
  code (`0x0200382C`, `0x02003950`), and the sound goes out through the audio DAC (`0x1E2F00`). So the demodulation is
  partly in software on the MCU: an FM mode needs a front-end driver, the DSP and a DAC driver, none of which exists in
  our code yet, and none of which can be checked on the PC (the emulator has no FM block).
  More (2026-11-23): JieLi's public SDK header (fw-AC63_BT_SDK `include_lib/driver/cpu/br23/asm/br23.h`) names the
  block's registers: `JL_FM` at 0x1F1700 = CON, BASE, ADC_CON, ADC_CON1, HF_CON0, HF_CON1 (+0x14), HF_CRAM, HF_CRAM2,
  HF_DRAM, LF_CON, LF_RES, FMRX_CON4, FMRX_CON5, then the FM transmitter's TX_* registers. So the tuning code writes
  ADC_CON (+8), and the interrupt handler's first act (`0x1F1714 |= 0x40`) clears HF_CON1's pending flag. The RAM
  code (flash `0x01E6AAAC` → `0x02000000`, 53,492 bytes) can be disassembled with `tools/disasm.py --base
  0x02000000`: the handler at `0x02003D8A` calls a ~600-instruction routine (`0x02003DF2`) on each block, with
  helpers at `0x02004DC0`, `0x02004FC4` and in the app (`0x01E34818`–`0x01E34ACC`, `0x01E57190`). The public SDK has
  no FM receiver code (`fm_inside` is a library only in JieLi's sound-box SDKs, licence unknown), so the DSP has to
  be understood from the stock code and written fresh.

#### FM receiver: the raw samples, and RDS (cable monitor, 2026-11-26)

| What | Found |
| --- | --- |
| Raw block | 512 32-bit words per FM interrupt (`fm_adc_dat`, two halves of 0x800 bytes; the finished half is `base + ((~HF_CON1 << 6) & 0x800)`, as `fmhw_isr`) |
| Format | one real stream, sign-extended, about ±50,000; neighbours correlate 0.88. It is already the demodulated FM baseband (MPX): the 19 kHz pilot stands 27 dB over the floor, the 38 kHz stereo band is there |
| Rate | about 600,000 samples a second (pilot measured at 18,998-19,001 Hz assuming 600 kHz) |
| Clicks | short positive bursts (2-3 samples, +30,000 to +40,000); with `fm_dem` running about 1,000 a second, without it about 8,000 |
| RF supply (VDC13) | stock's clock start-up (`sub_01E699A6`) sets P33 `P3_ANA_CON6` bits 0-2 (VDC13_VOL_SEL) to 7 = 1.40 V and `P3_ANA_CON9` bits 0-3 (SYSVDD) to 7, later raised with the CPU clock (table at `0x01E69D5E`: 7, 8, 10, 14). The bootloader leaves VDC13 at 3 = 1.20 V (our radio read `P3_ANA_CON6` = 0x0B, `CON9` = 0x19). Setting 1.40 V live: a local station's RSSI -40 → -32, pilot 19 → 24 dB over the floor, clicks halved. `WLDO06_EN` (`P3_ANA_CON1` bit 3, off) made no clear difference |
| RDS | present on a local station (RSSI -37): a pilot-locked BPSK carrier at 57 kHz with the carrier suppressed (squared-signal lock 0.14-0.23 against 0.02 noise, no tone). Too weak to decode bits in 2.2 s captures (about -5 dB in its band); needs a stronger signal or better antenna. Capture: the 57 kHz band mixed down on the radio (oscillator, CIC2 / 128 to 4.7 kHz complex), decoded on the PC with `tools/rds_decode.py` |

#### FM receiver: what our FM radio is built on (2026-11-24)

| What | Found |
| --- | --- |
| The library | Stock's FM code is JieLi's `fm_inside` library, the same one that ships (as LLVM bitcode, Apache-2.0) in the public BR23 SDK's `cpu.a`: `fm_inside_api`, `fm_init`, `fm_rf`, `fm_scan`, `fm_digital_set`, `fm_global_dat`, `fm_dem` (assembly). It links into our bare-metal build (LTO) with a small glue (`src/platform/jl_sdk/fm_glue.c`) |
| Open, as stock | `fm_inside_mem_init()`; `fm_inside_io_ctrl(4, -1, -67, 2, 8)`, `(5, 8750, 10800, 100)`, `(0, 400, 600, 2, 3)`, `(1, 34, 34, 1)`; `fm_inside_on()` (stock `0x01E3D184` is this, inlined) |
| Tuning | `fm_inside_freq_set(kHz)`: stock's driver (`0x01E3DE4C`) multiplies its 10 kHz value by 10. Returns 1 when the library judges a station is there (used for seek) |
| Audio out | the interrupt (43, `fmhw_isr`) demodulates each buffer (`fm_dem`) and calls `fm_sample_output_handler(buf, 128)`: 32 interleaved 16-bit L/R frames. Stock sets the source rate to **37,500 Hz** (`0x01E4B8EE`) |
| FM block start (stock `0x01E3DB06`) | FM_CON `0x1F1700` = 0x4001, `\|= 9`; ADC_CON1 `0x1F170C` `\|= 0x80000000`; 16 filter words into `0x1F1718`; ADC_CON `0x1F1708` = 0x1E; ADC_CON1 = 0x8007F9FE; buffer address into `0x1F1704`; HF_CON1 `0x1F1714` = 1, then `\|= 0x2000`; ADC_CON `\|= 1`; FM_CON `\|= 0x10`, `\|= 1`; ADC_CON `\|= 0x10`. HF_CON1 bit 13 reads back 0 once the block has taken it (a start bit). **On Sean's radio (2026-11-25, cable log):** after JieLi's `fm_inside_on` (which then rewrites ADC_CON about 480 times calibrating) bit 13 stayed 1 and the buffer interrupt came every 94 us; FM_CON bit 0 off and on, then the start above again, gave bit 13 = 0 and 758 us (32 frames at JieLi's 41 667 Hz). FM_CON bit 4 off stops the interrupt. The FM sample clock follows CLK_CON1 bits 22-23 (0 PLL 96 MHz, 1 HSB, 2 LSB, 3 off: period scales with it) |
| CPU clock | stock adds `FM_INSIDE_CLK` (**96 MHz**) to its clock budget when FM opens (`clock_add(47)` `0x01E3CBD4`, table `0x01E654CA`+7224: id, MHz, name) and calls `clk_set("sys", …)`. Its writes for 96 MHz (`emu/clk_trace.py --hz 96000000`): CLK_CON0 `0x1E000C` = 0x102 (CPU on the crystal while switching), CLK_CON2 `0x1E0014` = 0x50 (PLL 192 MHz / 2), SYS_DIV `0x1E0008` = 3, flash clock (ROM `0x02000114`), SYS_DIV = 0 then 0x200 (LSB / 3), CLK_CON0 = 0x1C2 (back on the PLL). Ours boots at 48 MHz (CLK_CON2 0x0CE0 = 192 / 4, Sean's radio 2026-11-25). **Why 96 is needed:** one FM interrupt is about 24 000 instructions (JieLi's `fm_dem` 22 580, our handler 1 467; `emu/fm_cost.py`), 1172 a second = 28 million a second, so at 48 MHz the interrupt leaves the rest of the code almost nothing once loads and multiplies take their extra cycles, as seen on the radio. **Stock's FM open itself sets 120 MHz** (`emu/fm_trace.py`, 2026-11-25): CLK_CON0 = 0x102, CLK_CON2 = 0x53 then 0x63 (480 MHz PLL output / 4), SYS_DIV = 3, flash clock (ROM `0x02000114`, args 1, 3, 8), SYS_DIV = 0 then 0x200, CLK_CON0 = 0x1C2. Our FM start (`emu/fm_ours.py`) writes the FM, IRQ and analog registers in the same order and values as stock; the clock was the difference. **Radio clocks (2026-11-25):** stock sets CLK_CON1 `0x1E0010` in its Bluetooth start-up (`sub_01E0173E`, via `sub_01E0289E`): `&= ~0xC000` (Bluetooth clock = PLL 48 MHz), `&= ~0xC0000` (WL2ADC, the radio ADC clock = PLL 96 MHz), `&= ~0x300000`; then the same function sets up the wireless block `0x1F1800` and the analog block `0x1E1900`.. (JieLi's public `btctrler.a` has the same kind of code: `bt_analog_part_init` writes WLA_CON0-10, `0x1E1900`-`0x1E1928`). Our firmware has no Bluetooth start-up, so those were as the bootloader left them; our FM start now sets the CLK_CON1 radio clocks as stock. Stock's clock start-up (`emu/wl_state.py`): PLL_CON `0x1E0040` = 0x15400003, PLL_CON1 `0x1E0044` = 0x1FB03026 (all PLL outputs on), CLK_CON2 = 0x50, SYS_DIV = 3 |
| DAC board settings | stock's `dac_platform_data` (RAM `0x68B8`, read in the emulator): output 1 (right only), LDO level 2, LDO bias 3, LPF bias 8, LDO load 2, VCMO on (word `0x00068321`) |
| Interrupts | vector table fixed at RAM `0x2BF00` (64 entries); IPCON `0x10F100` + 4·(n/8), a nibble each (bit 0 on, bits 1-3 priority; stock `request_irq` `sub_01E1EAA0` takes the priority from a table at `0x01E6421E`); IPMASK `0x10F1A8`; global enable ICFG bits 8-9 |
| boot_info | the bootloader's record (passed in r0) holds the chip id (+28) and the band-gap and battery trims (+30) that JieLi's `efuse` reads; start.S already copies it to `0xD920` in that layout, so `boot_info = 0xD920` in our linker script |

#### FM transmitter, on a radio (2026-11-29)

| What | Found |
| --- | --- |
| It transmits | `ENABLE_APP_FMTX=1`: carrier, 1 kHz tone and Morse ID from PB11; an FM receiver nearby goes quiet on the carrier (Sean) |
| Frame rate | 41 728 stereo frames a second asked for by interrupt 47 (128 a time, priority 4), the same 41.7 kHz the receiver runs at |
| Sampling beside it | Timer 1 (`0x1E0500`, crystal / 4, interrupt 5 at priority 5) and the 10-bit ADC with a short start delay (CON `0x204E` + channel) kept 10 409 samples a second, steady to 0.02 %, with the transmitter running |
| The mic | not usable: PA1 is a peak detector's output (pin table). The tried code is in commit `11df296` |

#### FM receiver, traced (2026-11-23)

`python emu/fm_trace.py --isa ../pi32v2-isa [--lo 100000 --mode 0]` boots stock in the emulator, runs the FM open
routine (and the tuning routine) and prints every register write. The emulator has no FM or analog block, so values
that depend on read-backs (calibration results) are not real; the order and fixed values are.

| Step | Stock | What it does |
| --- | --- | --- |
| Memory | `0x01E3D184` | three buffers: 6040 bytes (state, `0x198C0+320`), 36 (`+332`), 4096 (`+324`, the sample buffer); band 8750–10800, step 100 |
| Clock | `0x01E3D25E` | `0x1E0010` bit 22 on (FM clock; tuning sets bits 22–23 = 1 again) |
| Analog block | `0x01E3CCCE`.. | `0x1E1920` = 0x371D524D, `0x1E1948` = 0x001963CC, `0x1E194C` = 0xFE7FAC00, then `0x1E1958`–`0x1E196C` (the synthesizer) |
| VCO calibration | `0x01E3D6AC`–`0x01E3D7C4` | sweeps the VCO from 3685 MHz in 5 MHz steps (47 at most): divider = f / 48 MHz, integer << 4 into `0x1E1968`, fraction × 2^24 into `0x1E196C`, reset pulse on `0x1E1960` bit 14, 600 µs, then reads lock status `0x1E1978` bits 5–6 (with the capacitor code 0 and 127: the VCO reaches where the two differ; `0x1E1960` bits 25 and 19 are the lock detector, cleared after the calibration; on one NRF radio the VCO locked from about 3830 to 4675 MHz); stores the VCO's low and high edges in MHz at `0x198C0+78` / `+80` |
| Band table | `sub_01E3CF02(n)`, n = 15..9 | threshold(n) = ((high / n) >> 2 + (low / (n − 1)) / 4) / 2 MHz, at `0x198C0+82`..`+94` |
| VCO cap table | `sub_01E3CF2A` | 80 VCO frequencies at `0x198C0+4540`, cap codes at `+2083`: the first entry above the wanted VCO gives the code (`0x1E1958` bits 26–31 and `0x1E195C` bit 0) |
| Tune | `sub_01E3CF56(kHz, mode)` | LO = f − 1875 (mode 0), − 2143 (1) or − 1500 (2) kHz (a low IF); mode also sets `0x1F1708` bits 2–3 = 3 / 1 / 2. Multiplier 4n from the band table (60 at the bottom, 36 above `+94`); VCO = 4n × LO; `0x1E195C` gets the band bits (1152–1920), divider as in calibration, then the reset pulse; `0x1F1750` = integer << 24 \| fraction |
| Front end | `0x01E3DB10`.. | `JL_FM` CON = 0x4001, then 0x4009; `+0xC` (ADC_CON1) = 0x80000000; 16 words into HF_CRAM (`+0x18`, a filter, values fixed); ADC_CON = 0x1E; ADC_CON1 = 0x8007F9FE; BASE = the 4096-byte buffer; HF_CON1 = 1, then 0x2001; ADC_CON = 0x1F; CON = 0x4019; audio `0x1E2F00` = 0x01000000 |
| Seek | RAM `0x02003950` | tunes (`sub_01E3CF56`), then reads ADC_CON ten times: bits 24–31 and 16–23 (signed levels), bits 5–15; keeps the best of each; used for station search |
| Samples | interrupt 43, RAM `0x02003D8A` | clears HF_CON1 bit 6 (pending), then for each 2 KB half of the buffer runs `0x02003DF2` (~600 instructions; helpers `0x02004DC0`, `0x02004FC4`, app `0x01E34818`–`0x01E34ACC`) and hands the result on through `0x01E57190`: demodulation and filtering in software, output to the audio DAC |

**The DSP (`0x02003DF2`, read 2026-11-23).** The FM block itself turns RF into the demodulated baseband (the MPX
signal: mono audio, 19 kHz pilot, 38 kHz stereo difference); software only filters and decodes stereo. Per half
buffer (2 KB = 512 32-bit samples), with its state block (`r1`, 6040 bytes) holding coefficients and filter memories:

1. gain (`+116`), then a first-order DC-removal filter (Q23 coefficients `+108`, `+112`; output = (x − DC) / 2);
2. ÷2 with a 16-tap FIR (coefficient table in the RAM code at RAM `0x4214`): 512 → 256;
3. ÷2 with a 16-tap FIR (`0x422A`): 256 → 128; on these, two level trackers (`+184`/`+188`, `+192`/`+196`; signal
   and noise, for the mute and the stereo switch) and a chain of Q23 biquads (`+48`–`+104`) that pick out the 19 kHz
   pilot; when stereo is on (`+136`, `+148`) the pilot is squared/multiplied into a 38 kHz reference and the L−R
   product is made (`+120`–`+160`), giving two streams (L+R, L−R);
4. ÷2 with a 16-tap FIR (`0x4268`) on each stream: 128 → 64;
5. ÷2 with a 48-tap FIR (`0x4286`): 64 → 32, then de-emphasis (first-order, Q22, `+168`/`+172`), shifts (`+176`,
   `+180`) and 16-bit saturation; out come 32 interleaved L/R frames (mono: L = R).

So 16 input samples make one audio frame. The coefficient tables are data in the stock RAM code (not ours to copy):
our own version needs its own filters for the same rates (sample rate still to measure: the ADC_CON set-up decides
it). Then `0x01E57190` writes each 128-byte block (32 frames) into JieLi's audio stream (`0x020035E2`) and kicks the
decoder (`0x02001FE6`): the DAC side is JieLi's audio framework. JieLi's public SDK has that framework for this chip
(`include_lib/media/.../br23/asm/dac.h`: `audio_dac_init`, `audio_dac_set_sample_rate`, channel gains; DAC
registers `JL_AUDIO->DAC_CON`, `DAC_ADR`, `DAC_LEN`, `DAC_SWP`, `DAC_SWN` in `cpu/br23/audio_demo/audio_dac_io_demo.c`).

Still unread: the FM block's sample rate, how the DAC's output reaches the speaker alongside the BK4819 (the LM2904
mixer, RE-NOTES "Audio"), and what stock does with the BK4819 and the amp while FM plays.

### Clocks, timer tick, watchdog

| What | Found |
| --- | --- |
| Crystal | 24 MHz (`sub_01E69C62` starts the PLL from 24,000,000). Load capacitors: `0x1E1920` bits 11-14 and 15-18, both 10 (`sub_01E69B5C`). At 0, as ours left them from its first FM and Bluetooth builds to 1.0.5, it is off frequency |
| System clock | `clk_set("sys", hz)` = `sub_01E69AAC`, capped at 240 MHz. Stock picks the speed from JieLi's clock-manager table at `0x01E670B0` (24 MHz idle, more for decoders and FM); `sub_01E43174` sets 24 MHz |
| UART clock | 48 MHz (`sub_01E4317C`, matches the 9600 baud seen on the cable) |
| Tick | timer at `0x1E0500`, interrupt 5, handler `0x01E568C4` (clears pending with CON `|= 0x4000`, counts in RAM `0x199E4`); set up by `sub_01E46946` |
| Watchdog | P33 `0x80` (`WDT_CON`). Early in `main` stock clears its enable bit (`p33_and(0x80, 0xEF)`), writes 0 and then 12 (`sub_01E46924`); clear = `p33_or(0x80, 0x40)`. 12 is 4 s in JieLi's usual table (not checked) |
| CPU runs at the flash clock | Measured with the cable monitor (2026-11-26): the flash (SFC) divider, `SYS_DIV` `0x1E0008` bits 12-14, divides the CPU and the core tick timer too. With `CLK_CON2` = 480 MHz / 4: flash / 3 gave 40 MHz, / 2 60, / 1 120 (core tick timer `0x10F0EC`/`F0`/`F4` against the PC clock, and a timed RAM loop). The crystal (CPU on it, `CLK_CON0` `0x103`) read 8 MHz and the RC 5.5 MHz through the same / 3. Stock puts the flash divider at / 1 and slows the flash's SPI clock in the flash controller instead (`sub_01E69A4E`, RAM routine `0x02000114`): wait for the cache idle (`0x101000` bit 5) and the controller not busy (`0x1F0200` bit 31), controller off (bit 0), `BAUD` `0x1F0204`, `CON` bits 20-23 = MHz * 30 / 1000, controller on. We use BAUD 5 (20 MHz SPI) and 3 (tested live) |
| Core tick timer | `TTMR_CON` `0x10F0EC` (1 = count), `TTMR_CNT` `0x10F0F0`, `TTMR_PRD` `0x10F0F4`. Counts the CPU (HSB) clock: stock sets its 100 Hz OS tick as PRD = HSB / 100 (`sub_01E20E40`, HSB in RAM `0xD054`) |
| Timer 3 | `0x1E0700`, with CON bit 3 (meant as the crystal): counts about 2.69 MHz, not 24 (8192 FM interrupts in 6.94 s, PC-timed, 2026-11-26) |
| Timer 2 | `0x1E0600`, CON = count, osc clock, / 64: our millisecond clock (`SYSTEM_Ms`, `src/driver/system.c`) and the 10 ms main loop since 2026-11-27. Untouched by the stock app. Outside the FM radio it counts the 24 MHz crystal (at Timer 3's FM-time 2.69 MHz rate, uptime ran about 9x fast, Sean); while FM runs, the rate is measured against the FM interrupt (1171.875 a second) |
| Stacks | Stock sets `sp` and `ssp` to 0xD910 but runs its main code as RTOS tasks on stacks of their own, so 0xD910 holds only interrupts. Interrupts always start at `ssp` (seen with an entry recorder on the FM vector: every entry at 0xD904). A bare-metal main on `sp` = 0xD910 with `ssp` = 0xD910 gets its outer stack frames overwritten by every interrupt; our start-up gives interrupts their own stack |
| AES block | `JL_AES` at `0x1E4300` (JieLi's br23.h): CON +0, DATIN +4, KEY +8, ENCRES0–3 +`0xC`–`0x18`. From JieLi's Bluetooth library (Apache-2.0, `btctrler.a`, `aes128_start_enc`), in FIPS-197 byte order: the key as four words into KEY, first byte lowest; CON = `0x10`, wait for bit 5 to clear; the block the same way into DATIN; CON = 1, wait for bit 2 to clear; the answer comes backwards: its last byte is the lowest of ENCRES0, its first the highest of ENCRES3. Ours: `src/driver/aes.c`, not tried on a radio |
| Random numbers | `JL_RAND` `0x1E3B00`: R64L, R64H, read only |

## NRFB V0.05

Compared with V0.04 on 2026-12-07 (both lifted, functions matched with addresses blanked): 1944 of 1974 functions are
the same, 30 changed or went, 77 are new or changed. Same bootloader and app-area directory (VM 0x95000, PRCT
0x1000-0x94000), app 48 bytes longer. The same as V0.04: the BK4819 init (V0.05 `0x01E47012`), the loader allocator
(`0x01E42AB6`), its ioctl (`0x01E42228`) and the VM init (`0x01E56BD0`). So it is the `nrfb` variant. The shipped file
has no loader. MM9PDY's V0.05 loader (15,848 bytes) is NRF's but for 10 bytes, and unlike V0.04's.

ABOUT reads the installed `app.bin` length at mapped flash `0x01E00028`. NRFB V0.05 has length `0x77D4C`,
while V0.04 has `0x77D1C`. A full update retains the stock app length. The mapped directory was observed on a V0.05
radio (Clear, 2026-12-07, with an earlier build); ABOUT itself has not been tried on a radio. `tests/version_host.py` checks the ABOUT choice.

## NRF V0.26, hardware V1.0 (from a flash dump, 2026-12-15)

briand posted a full read of a radio with stock NRF V0.26 and `Hardware:V1.0` (issue 43): the internal flash (1 MB)
and the external flash (2 MB). Both are exact sizes. The dump itself is Baofeng's code and is not in the repository.

| What | V1.0 (V0.26) | NRF V0.27, V1.7 |
| --- | --- | --- |
| Boot area and header, internal `0x1000`-`0x3100` | the same bytes | |
| App area directory (decrypted with key `0xB50F`) | `app_area_head`, `app.bin`, `VM` `0x94000`, `PRCT`, `BTIF`; all CRCs good; kind NRF | the same entries |
| `app.bin` length | 490,056 bytes | 490,184 bytes |
| Version strings | `NRF V0.26`, `V1.0` | `NRF V0.27`, `V1.7` |
| Flash occupancy | data `0x1000`-`0x95000`, `BTIF` at `0xFE000` | the same |
| RF calibration, external `0xF000` | present, same layout, trim byte (`0xF216`) 9 | present, trim byte 9 |
| Per-radio record, `0x93FE0` | `a400302004010000...` | `2400302007010000...` (differs in the first byte and in byte 4) |

The external flash of this radio is nearly empty (no channels, no settings written).

Function by function, the lifted V0.26 app differs from V0.27 in 449 of 2,032 code functions, which is mostly
a different build order. The pin numbers passed to the pin helper `sub_01E0019C` are the same, except for PTT: the PTT
handler (`sub_01E4D5BC`) reads pin 12 (PA12) first and pin 4 (PA4) second, the other way round from V0.27.
This is the swapped PTT-A and PTT-B of hardware V1.0, which `ENABLE_SWAP_PTT` handles. No other pin lookup differs.
Not compared: values written straight to registers (display start-up, BK4819 start-up, backlight, ADC).

The text "HW V1.7" that our ABOUT screen shows is fixed text and says nothing about the radio's hardware.

### The V0.26 app slot and the resources after it

`app.bin` is `0x77A48` long on V0.26 and `0x77AC8` on V0.27. The voice and tone resources follow it in the app area, and
their file table continues past the `0x78000` bytes an update writes. An update made from the V0.27 file writes the
first part of the table at V0.27's place while the rest stays at V0.26's, `0x80` bytes lower, which breaks it
(reported on issue 43: an update stuck part-way; not reproduced here). So a V1.0 radio that came with V0.26 gets a
V0.26 file: the V0.27 container and resources with stock V0.26's app from a flash dump, the resource block `0x80`
bytes lower. All `0x78000` bytes an update writes from it equal the dump. It is assembled once, outside the repo, and is
in the stock files folder. MM9PDY's V0.27 patch applies to it unchanged (`tools/ufwpatch.py`): it appends the update
loader and names it in the table; only the CRCs over `flash.bin` differ. Checked on the PC, not on a radio; it rests
on one radio's dump.

### The per-radio record names the hardware

The first 6 bytes of the record at `0x93FE0` (NRF) / `0x94FE0` (NRFB): `240030200701` on every `V1.7` radio we have a
dump of (NRF and NRFB), `a40030200401` on three `V1.0` radios (the dump on issue 43, two radios on issue 81). Bytes 6 and 7 differ between radios. ABOUT names the
hardware from it (`src/app/version.c`), read only; any other value is not named. What the fields mean is not known.

## NRF (V0.27) and NRFB (V0.04)

Both are `Hardware:V1.7`. Found by unpacking both stock files (`tools/setup.py`), lifting both
(`tools/lift/lift.py --variant nrfb`) and matching functions with addresses blanked out (`tools/variant_diff.py`).

| | NRF V0.27 | NRFB V0.04 |
| --- | --- | --- |
| `.ufw` size, SHA-256 | 504,832, `811b4b37…9128` | 520,192, `02419efb…f74e` |
| `app.bin` length | 0x77AC8 | 0x77D1C (+596 bytes) |
| `PRCT` (the app area, stock data, and the per-radio record at its end; no RF calibration) | @0x1000 len 0x93000 | @0x1000 len 0x94000 |
| `VM` (JieLi SDK state) | @0x94000 len 0x6A000 | @0x95000 len 0x68000 |
| `ota.bin` (loader) | blank, 0x200 | a loader, 0x3D27 |
| `uboot.boot`, `isd_config.ini` | identical | identical |
| Code functions (lifted) | 2,032 | 1,974 |

- **The same code, apart from the radio app.** 1,803 NRF functions are identical in NRFB, with only addresses
  different: all of the JieLi SDK (Bluetooth, audio, RTOS, USB, flash). About 168 changed and about 61 small NRF
  functions are gone, which looks like inlining by a different compiler setting. The changes cluster in
  0x01E4C000–0x01E52000, the radio app. Among the named ones: `APP_PowerOnInit` (also the `V0.27`/`V0.04` text),
  `BOARD_Init`, `APP_TimeSlice10ms`, `KEYBOARD_Poll`, `BK4819_TxRxSwitch`, `BK4819_SetAF`,
  `BK4819_GetCxCSSScanResult`, `BOOT_CheckSpecialMode`, `UI_FramebufferPut`.
- **The same board, as far as the code shows.** `BOARD_Init` has the same instructions; only RAM offsets differ by
  1–4 bytes. The keypad and BK4819 pins are the same.
- **One BK4819 setting differs.** `BK4819_TxRxSwitch` writes 0x1D0F on NRF and 0x9D1F on NRFB (two more bits set).
  `KEYBOARD_Poll` gains a constant 0x309.
- **Never flash one kind's file on the other.** The update refuses it (MM9PDY), and the VM areas, the end of the
  protected area and the loader's slot sit 4 KB apart. The RF calibration (external flash `0xF000`) does not move.
- **Our NRFB build (2026-11-28, `make nrfb`, `src/variant/nrfb.c`).** The internal VM area from NRFB's own
  app-area directory: `VM` 0x95000 len 0x68000 (ends 0xFD000, 4 KB short of BTIF, which stays at 0xFE000 as on
  NRF). The stock V0.04 loader allocator (NRF `sub_01E42AF2` = NRFB `sub_01E42AC0`; ioctl `sub_01E42232`, VM
  init `0x01E56BA2`; the VM state block is at 0x198C0 in both) run in the emulator with V0.04's VM and the
  15,648-byte L1-v2 loader put the `LOADER.BIN` header at **0xF91BC** (`00 00 FF FF BC 91 0F 00 40 3D 00 00 …`)
  and the record at **0xFCF00** (ota_addr 0xF91BC at +72): the NRF rule, counted from VM's end. Calibration,
  channels and settings are at the same external-flash addresses (Codeplug Studio traced its maps on V0.04; the
  settings immediates 0x8010, 0x9010, 0x9000, 0xF230 appear as often in both apps). REG_37 is 0x9D1F at all three
  stock writes (`0x01E40D20`, `0x01E470E2`, `0x01E4F804`). The mic sensitivity byte (0xF210) has 6 bits on V0.04
  (Codeplug Studio), and `REG_7D` bits 0-5 take it at TX start (`0x01E507E2`; ours masked it to 5 bits until
  2026-12-05, which made the microphone quieter). The V0.04 init (`0x01E4701C`, `0x01E4713A`-`0x01E47242`) also writes
  16 registers our V0.27-derived sequence does not, now in `init_extra` (`src/variant/nrfb.c`): 0x17 0x7829,
  0x1C 0x0422, 0x1D 0x2AAB, 0x1E 0x4C58, 0x25 0x6DBA, 0x29 0xAA00, 0x2C 0x0022, 0x2F 0x9890, 0x3A 0x9A7C,
  0x46 0x6050, 0x4C 0xE520, 0x4D 0xA015, 0x4E 0x5C10, 0x53 0x2028, 0x73 0x6681, 0x7E 0x303E. The values our
  V0.27-derived list writes differently from V0.04's, and what is done about them, are in "NRFB radios set up as
  stock" below. Not used: `KEYBOARD_Poll`'s extra constant 0x309. MM9PDY's NRFB to-stock patch 1.0.0 gives the
flashable base (his L1-v2 loader, which refuses a radio of the other layout with 0x8F).
- **Version numbers are two separate lines**, not one sequence: there's no evidence which is newer, and neither
  image holds a build date.

### The two versions of the RF chip (REG_00 = 0x4819 or 0x4829)

The board's RF chip comes in two versions, told apart by reading `REG_00` after the soft reset (the keytest screen shows
it). `0x4819` is the BK4819; `0x4829` is the FD6818B. The owner's radios: Green (NRF) `0x4819`; Black and Clear (both
NRFB) `0x4829`. The chip does not follow the kind of radio, so `BK4819_Init` decides by the ID, never by NRF or NRFB.

`REG_73` is the AFC register. On the `0x4829`, FSK packets from the other version never synced with `REG_73 = 0x6681`
(what stock V0.04's init writes and our NRFB list copies) and synced in both directions with `0x4682` while receiving
(bench, 2026-11-19, one radio pair). Not confirmed beyond that pair: no other `0x4829` radio, and no `0x4819` radio
with `0x4682`, has been tried. `BK4819_Init` writes `0x4682` at its end on a `0x4829`, after the kind's init list, and
on any other ID leaves `REG_73` as before. Every later write of `REG_73` is a read-modify-write of bit 4 (the AM/USB
path, `RADIO_Apply`), so the value holds; no path may write it to a fixed value. The soft reset (`REG_00` = `0x8000`,
then `0x0000`) is in `BK4819_Init` only, which `app.c` and the key test call. The sleep and wake, CW, tone scan and the
spectrum probe write `REG_30` and `REG_37`, not `REG_73`. An app that writes `REG_73` through `BK4819_WriteRegister`
is the app's own choice. `tests/nrfb_regs_host.py` covers both IDs on both kinds, and `tests/radio_host.py` the bit-4 path.

### NRFB radios set up as stock (V0.04 and V0.05)

Facts from the stock V0.04 app run in an emulator and read from its listing; V0.05's init, filter routine and
calibration readers equal V0.04's (byte compares, `0x01E47012` for the init). Our NRFB build now ends its start-up
with the registers V0.04's init leaves, and sets the receive and transmit registers the way V0.04 does (below). NRF
keeps V0.27's values. The kind is chosen at link time: `src/variant/nrfb.c` holds NRFB's values, `nrf.c` NRF's.

**Start-up** (V0.04 init `0x01E4701C`, called from `0x01E4A854`, no RF write before it; 64 writes). The final value of
each register our V0.27-derived list in `BK4819_Init` sets differently:

| Reg | V0.04 | Ours before | Reg | V0.04 | Ours before |
| --- | --- | --- | --- | --- | --- |
| `10` | `0x0318` | `0x007A` | `2A` | `0x6600` | `0x4F18` |
| `11` | `0x033A` | `0x027B` | `3E` | `0x94C6` | `0xA037` |
| `12` | `0x03DB` | `0x037B` | `49` | `0x2A32` | `0x2A38` |
| `13` | `0x03DE` | `0x03BE` | `4F` | `0x2A28` | `0x3732` |
| `14` | `0x0210` | `0x0019` | `7B` | `0x73DC` | `0x8420` |
| `1F` | `0x1657` | `0x5454` | `7D` | `0xE912` | `0xE952` |
| `28` | `0x0B40` | `0x6B38` | | | |

`REG_40` is a read-modify-write in V0.04 as in ours: `(REG_40 & 0xF000) | 0x050A` (ours `0x04D2`). A plain write clears
bit 12 and the radio transmits a bare carrier. `REG_47` and `REG_48` are written by the init too but rewritten by
`BK4819_SetAF` and the volume, so they are left. We also write `21`, `26`, `5C`, `5D`, `72` and `36`, which V0.04's init
does not; they stay. AM FIX puts `REG_13` back to the init value on leaving, `0x03DE` on NRFB (`0x03BE` on NRF).
Nothing calls `BK4819_SetupSquelch`, so `4D` and `4E` keep their init values on both kinds.

**Filter sets** (V0.04 routine `0x01E46AEE`, V0.05 `0x01E46AE4`; the four calls are in the init `0x01E4701C`, which runs
at power-on, and nothing writes these registers again: 217 RF writes after boot, over band changes and a PTT, touched
none). Each of the four calibration bytes picks one of eight sets with its low 3 bits, read as it stands (no check of
the calibration):

| Byte | Registers | Table |
| --- | --- | --- |
| `0xF21B` | `54`, `55` | A |
| `0xF21C` | `75` | B |
| `0xF21D` | `44`, `45` | A |
| `0xF21E` | `74` | B |

| Set | A: `54`, `44` | A: `55`, `45` | B: `75`, `74` |
| --- | --- | --- | --- |
| 0 | `0x9009` | `0x31A9` | `0xF50B` |
| 1 | `0x8F90` | `0x31F3` | `0xE61C` |
| 2 | `0x8F46` | `0x31E7` | `0xDF22` |
| 3 | `0x8ED8` | `0x3232` | `0xD42D` |
| 4 | `0x8D8F` | `0x3359` | `0xCC35` |
| 5 | `0x91C1` | `0x3040` | `0xFA02` |
| 6 | `0x920B` | `0x3010` | `0xFCFA` |
| 7 | `0x935A` | `0x2EFF` | `0xFEF0` |

All three known NRFB radios (V0.04 and V0.05) have `00 00 00 00` there, so set 0. V0.27 ignores the bytes and writes
`54 = 0x91C1`, `55 = 0x3040`, `75 = 0xD42D` (sets 5 and 3) and never `44`, `45`, `74`. Ours: `VARIANT_Filters` in
`src/variant/nrfb.c`, called once from `APP_Init` after the calibration is read (`BK4819_Filters`); NRF does nothing
there. With no calibration (blank, or the external flash not read) ours gives set 7 on all six registers. For stock
this is inferred: its code reads the four bytes from a RAM block with `& 7` and no check, so a blank flash gives 7 if
that block is a copy of the flash. The blank-flash case was not emulated.

**Receive and transmit set-up** (emulated on three radios' calibration and made-up calibration; the stock V0.04 app
against V0.27 after the init). NRFB writes V0.04's, NRF keeps V0.27's:

| Reg | NRFB (V0.04) | NRF (V0.27) | Where in ours |
| --- | --- | --- | --- |
| `4F` | at every receive set-up, after `REG_78`, by band (below) | `0x3732` from the init, never rewritten (V0.27 stock writes `0x3231`, `0x3635`, `0x3837` by band) | `BK4819_RxBand`, from `squelch_levels` in `radio.c` |
| `47` | `0x6042` \| type << 8 | `0x6040` \| type << 8 | `BK4819_SetAF` |
| `43` narrow | `0x4008` (wide `0x3028` on both) | `0x4048` | `BK4819_SetFilterBandwidth` |
| `52` | from the CTCSS tone at each sub-audio set-up; at transmit start kept, or `0` for a DCS code (below) | `0x0292` with a CTCSS tone; `0x028F` at transmit start | `BK4819_SetCtcss`, `BK4819_CssOff`, `VARIANT_TxStart` |
| `51` DCS | normal `0xA000` \| level, inverted `0x8000` \| level | normal `0x8000`, inverted `0xA000` | `BK4819_SetDcs` |
| `25` | at each sub-audio set-up: `0xE1BA` with a CTCSS or DCS tone, `0xADA0` with none | never written | `BK4819_SetCtcss`, `SetDcs`, `CssOff` |
| `24` | `0x87FF` DTMF decoder on, receiving; `0x87DF` for the tones sent while transmitting (`dtmf_tx`, unconfirmed: see below) | `0x8A7F` | `BK4819_DtmfRxOn`, `BK4819_TxTonesOn` |

`REG_4F` by band (the squelch routine, V0.04 `0x01E50C4E`, which also writes `REG_78`): 130-179.99 and 200-299.99 MHz
`0x2827`; 400 MHz and up `0x2928`; under 130, 180-199.99 and 300-399.99 MHz `0x2F2E` (emulated at 120, 150, 178, 185,
195 and 435 MHz; the 300-399 MHz value is from the listing's branch, not run; the 130 and 180 MHz edges are inferred:
the emulation brackets them and the listing has no immediate for either).

`REG_52` from the CTCSS tone in 0.1 Hz (V0.04 listing `0x01E4DC46`-`0x01E4DC66`, a chain of compares on the tone):
up to 70.0 Hz or no tone `0x0049`; 70.1-100.0 Hz `0x014A`; 100.1-199.9 Hz `0x01CC`; 200.0 Hz and up `0x028F`.
The emulator gave three points of it (none `0x0049`, 88.5 Hz `0x014A`, 131.8 Hz `0x01CC`); the fourth range is the
listing's last branch (it is also the value our `tx_start` wrote on both kinds before the fix below). A DCS code leaves
`REG_52` at receive. `REG_25` follows `REG_52`. At transmit start stock (V0.04 and V0.27, emulated with DCS idx 0 and
CTCSS 88.5 Hz) keeps the CTCSS tone's `REG_52` (V0.04 ends transmit with `0x014A`) and writes `REG_52 = 0` for a DCS
code; with no tone it was not observed. Ours: `VARIANT_TxStart`, called from `tx_start` after the transmit tone's
set-up. NRFB does as stock (no tone keeps the `0x0049` of the set-up), NRF writes `0x028F` as before.

`REG_24` for the tones sent while transmitting (`dtmf_tx` `0x87DF`) is unconfirmed: the only evidence is the plain-PTT
trace, where `0x87DF` is `BK4819_DtmfRxOff`'s result (`0x87FF` with bit 5 cleared). Stock V0.04's tone-generator path
was not examined.

`REG_51` for DCS: the V0.04 routine (`0x01E4DB00`-`0x01E4DB0C`) picks `0xA000` unless the code is inverted (mode 3), the
reverse of V0.27's. The emulated normal code gave `0xA028`. The inverted value, and what either does on the air, are not
confirmed; the receive side reads the same `REG_0C` bits as V0.27 (14 normal, 15 inverted).

Follow-ups (not done): `REG_25` is also written by our transmit tone set-up (`css_set` in `RADIO_StartTx`), stock V0.04
writes it only at the receive-side set-up, so a channel with a receive tone and no transmit tone gets `0xADA0` at PTT
where stock keeps `0xE1BA` (effect unknown). `BK4819_TailTone` and `BK4819_CssScanStart` are not compared with V0.04.

## How MM9PDY's patches make room (1.1.0, NRF)

[MM9PDY's mod](https://github.com/pskillen/mm9pdy-firmware) patches the stock app. Applying its NRF 1.1.0 patch to
the stock file and comparing the two apps showed:

- **The app keeps its size** (0x77AC8), and 67 places change, about 13 KB in all.
- **Most of the new code, about 11.6 KB, overwrites a stock image** at 0x01E5E21E. It's RGB565 data, mostly the
  pixel 0x1082, part of one block that runs to 0x01E633C0 and is referenced from the code at 0x01E5441E. The rest
  of the changes are short hooks into the stock code.
- **Their own loader `uart_user.bin` is appended** to the `.ufw` (520,704 bytes after patching).

So the stock app has no free space: a patch-based mod must replace something, such as image data.

## The board (from photos)

Board photos by **briand**: [briand/uv5r_mini_hardware](https://github.com/briand/uv5r_mini_hardware) (CC0). Thank
you! What the photos show, set against what the firmware told us:

| On the board | Marking | Matches the firmware? |
| --- | --- | --- |
| MCU, QFP-48, with a PCB-trace Bluetooth antenna near the bottom edge | sanded off | yes: the `.ufw` names the chip `AC695N`, which has built-in Bluetooth |
| Radio chip, QFN-32, with its own crystal | `FD6818 CS4144XA` | the firmware drives it exactly as a BK4819, so it's probably a rebranded or compatible part. Keep an eye out for registers that behave differently from BK4819 notes |
| SOP-8 next to the radio chip | `516A-UGL` | the external SPI flash (CS PA3): Giantec **GT25Q16A**, 16 Mbit (2 MB), identified by SourceDiver42 in [issue #2](https://github.com/briand/uv5r_mini_hardware/issues/2) |
| Square colour LCD | – | yes: ST7735S, 128×128 |
| Two-pin K-plug jacks | – | the cable; the firmware routes the cable UART to the USB pins (D+ 61, D− 62) |
| Clear LED at the top | – | the flashlight |
| Dual op-amp | `3PEAK LM2904B` | not seen in the firmware (analogue: audio or sensing) |
| MCU crystal | `R24 BfC2` | possibly 24 MHz; not checked |
| Speaker | `16Ω 1W` | – |

- **Board label: `5R_MINI V1.6 2025/06/09`.** Radio Info's `Hardware: V1.7` is a fixed string in the app, not read
  from the board, so the version on screen doesn't identify the board.
- **Pads `V G M P` near the bottom edge** (top side, beside the Bluetooth antenna): the chip's USB port. Measured,
  see below.

### Measured with a multimeter (V1.6 board, battery out)

Measured by MegaTheLEGEND on 2026-11-20. Chip pin numbers are from the AC6951C datasheet's LQFP48 7×7 pinout,
which the board matches: pin 23 = USBDM, pin 24 = USBDP. SourceDiver42's traces in
[issue #3](https://github.com/briand/uv5r_mini_hardware/issues/3) agree: pin 24 to `P`, pin 12 (BT_RF) to the
antenna, pins 14–15 (BT_OSCI/OSCO) to the crystal.

| From | To | Result | Means |
| --- | --- | --- | --- |
| `P` | MCU pin 24 | continuity | `P` = USB D+ |
| `M` | MCU pin 23 | continuity | `M` = USB D− |
| `G` | battery minus | continuity | `G` = ground |
| `M` | `P` | open | separate lines |
| `M` | 3.5 mm jack sleeve | 99.5 Ω | the cable reaches D− through a ~100 Ω resistor |
| `P` | every jack contact | open | the cable doesn't reach D+ |
| Battery USB-C port | – | charge only, no data lines | no USB route there |

`V` was not traced; it is probably VBUS. What this means:

- The cable uses one wire (D−, pin 62 in the firmware's GPIO numbering) for the update-mode UART. How RX gets
  in on the same wire, or elsewhere, is still to work out.
- A USB connection to the chip (for JieLi's ROM download mode) needs wires on `G`, `M` and `P`, with the case open.
  Leave `V` unconnected: the battery powers the chip.

### ROM USB download mode: works (read and write)

Done on 2026-11-21 on an NRF V0.27 radio, case open, with [tools/jl_usbkey](../tools/jl_usbkey/README.md) (an
ESP32 sending JieLi's USB_KEY) and kagaimiq's [jl-uboot-tool](https://github.com/kagaimiq/jl-uboot-tool):

- The key was answered 2.7 s after pressing the ESP32's button, and the PC showed `BR23 UBOOT1.00`. BR23 is
  JieLi's family name for the AC695N.
- The tool's loader runs from RAM. Chip key **`0xB50F`**, the same key the stock `.ufw` is encrypted with. Flash ID
  `0x856014`: 1 MB SPI NOR on SPI0.
- Two reads of the whole 1 MB were identical. On Windows the tool needs an administrator shell.
- Flash `0x1000`–`0x7C000` is byte for byte the stock file's `flash.bin`, so the dump is clean and the radio
  runs unmodified V0.27. `0x0000`–`0x1000` is blank.
- So memory address `0x01E00000` is flash `0x4000` (the app area, `0x3000` in `flash.bin`), and the block key counts from
  there. Seen on a radio too (`up look`, 2026-11-29).
- What the stock `.ufw` doesn't have (an update writes only up to `0x7C000`):

  | Where | What |
  | --- | --- |
  | `0x7C000`–`0x93000` | Sound resources: a directory of about 186 JieLi `.wtg` (compressed voice) and `.sin` (tone) files, named like `C32.wtg` and `E0.wtg` (probably the Chinese and English voice prompts). Encrypted with the app's key stream (chip key, block key counted from `0x4000`). Written at the factory |
  | `0x93000` | One sector of high-entropy data, unique to each radio. Not the radio calibration after all: that is in the external flash at `0xF000` (peripheral sweep) |
  | `0x94000` | Start of `VM` (JieLi SDK state); the rest of `VM` was blank |
  | `0xFE000` | `BTIF` (Bluetooth info) |

  So no stock file holds a radio's calibration or its voice prompts: a backup from the radio itself is the only copy.
- Switching the radio off and on afterwards starts it normally.

**Writing works too** (2026-11-21): on one blank 4 KB sector (`0xF1000`, in the empty part of `VM`), the loader
erased it, wrote a test pattern that read back the same, and erased it again; the whole flash then read back
byte for byte equal to the backup. A **full restore** worked as well: all 256 sectors erased and rewritten from the backup, each checked, and
the whole flash then equal to it byte for byte (jl-uboot-tool's loader commands, one sector at a time). The radio
started normally afterwards. One
earlier try lost the USB link on the first read, before anything was written; the radio was on a USB hub. The backup stays on the owner's PC (`firmware/backups/`, git-ignored): it
holds Baofeng's code and the radio's own calibration.

### External SPI flash, read (2026-11-21)

Read in the same ROM download mode with [tools/jl_extflash](../tools/jl_extflash/README.md): a 350-byte RAM
program of ours bit-bangs the flash (CS PA3, SCK PB0, MOSI PB1, MISO PB2). JEDEC ID **`C46015`**: Giantec, 2 MB.
Two reads identical. The contents are **not encrypted**.

| Flash | What |
| --- | --- |
| `0x000000`–`0x009000` | channel memory: 32-byte records, the frequency first in BCD (`50622546` = 462.5625 MHz), names such as `FRS 1` and `GMRS 1` |
| `0x009000`–`0x010000` | settings |
| `0x00B000`–`0x00C000` | ours: the screen's colors (`src/ui/theme.c`), one sector; blank in the radios read |
| `0x00C8000`–`0x00C9000` | ours: two channel-name fonts of 2048 bytes (`src/ui/userfont.h`), one sector; blank |
| `0x00F000`–`0x00F280` | per-radio calibration (inside the settings range; see "Calibration" in the peripheral sweep) |
| `0x010000`–`0x08C000` | font and icon bitmaps |
| `0x0C4000`–`0x0D0000` | RGB565 picture data |
| `0x100000`–`0x200000` | blank (Open's apps go there; on one NRFB radio another firmware had left data there, [PATCH-UPDATE](PATCH-UPDATE.md)) |

The theme record at `0xB000` (`SYS_FEATURE_THEME`, `ui/theme.c`) was outside the write fence until 2026-12-11. It is
`'T' 'H' 'M' '1'`, then version 3, the count 10, ten RGB565 colors low byte first (the `THEME_*` order of
`ui/theme.h`), the channel name's font slot at `+26` (0 built in, 1 or 2 a font of `ui/userfont.h`), the SYSTEM font's
slot at `+27` (the font every string drawn through `UI_PrintString` uses, 0 built in, 1 or 2 a font of at most 6 x 8)
and a CRC16/XMODEM of the 28 bytes before it. Version 2 (the name's slot, the CRC at 27) and version 1 (no fonts, the
CRC at 26) are read too; both mean system slot 0. A blank sector or a record with a wrong magic, version, count, slot
or CRC leaves the defaults. Nothing else is written there; `0xC000` (zones) and `0xF000` (calibration) stay refused.

A slot is the system font only if its width is at most 6 and its height at most 8: the built-in cell is 6 x 8 (5
columns plus one of spacing, 8 rows) and every screen's layout assumes it. The glyph is drawn in the top left of the
cell, the rest of the cell is background, and each font pixel is `scale` x `scale` as the built-in font's are. A slot of
any size up to 15 x 14 is still fine as the channel name's font. The system font's 64 glyphs are read from the flash
once at power-on (`UFONT_SysInit`, 384 bytes of `.bss`), so drawing a character costs no flash read.

### Channel-name fonts

Optional UI+ 9x12 and 6x6 assets are in [assets/fonts/uploadable](../assets/fonts/uploadable/README.md).
`tools/export_ui_plus_fonts.py` converts the original row-based artwork to the column-based FNT1 format below,
including the blank right column and bottom row. These downloads are not linked into the firmware.

The sector at `0x0C8000` holds two fonts of 2048 bytes, slot 1 at `0x0C8000` and slot 2 at `0x0C8800`, written only by
the monitor link (`REMSET_Font`, `app/remset.c`) through `program.c`'s sector buffer. A slot is a 32-byte header and
its glyphs:

| Where | What |
| --- | --- |
| `+0` | `'F' 'N' 'T' '1'` |
| `+4` | width, 1 to 15 columns |
| `+5` | height, 1 to 14 rows (the main screen's big line is 14) |
| `+6` | first character, uint16 little endian: `0x20` |
| `+8` | count, uint16 little endian: 64, so `0x20` to `0x5F` |
| `+10` | bytes per column, `ceil(height / 8)`: 1 or 2 |
| `+11` | three zero bytes |
| `+14` | name, 16 ASCII bytes `0x20` to `0x7E`, zero padded |
| `+30` | CRC16/XMODEM of the 30 bytes before it and the glyphs, uint16 little endian |

The glyphs follow, 64 one after the other, each width columns of one or two bytes. Bit 0 of a column's first byte is
the top row (as `gFont5x7` is one byte a column with bit 0 at the top), bit 7 is row 8, bit 0 of the second byte is
row 9. Width x bytes per column x 64 plus 32 is at most 1952 bytes. A slot with a wrong magic, size, CRC or a name
that is not printable is empty, and the name is drawn in the built-in font. Lowercase is drawn as uppercase and any
other character as `?`. Blanks are the chip's `0xFF`, which programming cannot make again: blanking a slot erases the
sector and writes the other slot back (`PROGRAM_FontBlank`).

The monitor link's commands (debug builds, `app/monitor.h`): `!font w SLOT OFF BASE64` up to 96 bytes, `!font r SLOT
OFF [LINES]` answers `@d OFF base64`, `!font x SLOT` blanks the slot, `!font use N` chooses the channel name's font (0
the built-in one, 1 or 2 a slot; `that slot has no font` for an empty slot and `not saved, try again in a moment` for
the one-second write gap or a busy radio), `!font use N sys` chooses the system font (`that slot has no font`, or `that
font is too big for menus (6 x 8 at most)` for a slot larger than the cell), `!font get` answers `@font ACTIVE
NAME1|NAME2 SYS` with a slot's name or `-`, a space in a name as `_` and the system font's slot last (an older page
reads the first two fields and stops), `!font end` writes what is in memory and then checks both slots: a slot that is
empty now, or too big for the menus, sets its setting back to 0 in one record write, and every screen is drawn again;
`!set` answers `font=2` in its `@conf` line. A font arrives in a byte-order-independent form: the header is built by the Tools page
(`web/lib/fontpack.js` packs it, `web/lib/fontconv.js` renders a font file into the 64 glyphs), not by the radio.

The top megabyte is blank, so the 1 MB dump in briand's issue #2 likely has everything after all.

Every pin the firmware uses exists on the LQFP48 package: keypad PA6–PA9 and PC2–PC5, BK4819 PA10, PC0, PC1,
LCD PB4 and PB5 (PB5 = pin 48, LCD chip select), power PB10 and PB11, PTT-B PA12.

### From the issues on briand's repo

- **MCU:** [issue #3](https://github.com/briand/uv5r_mini_hardware/issues/3) suggests an Artery AT32WB415 (ARM),
  as in the UV-5RM and UV-5RH. The firmware rules that out for these radios. The `.ufw` names the chip `AC695N`,
  the app is pi32v2 code (not ARM), our open pi32v2 build rebuilds the stock image byte for byte, and the emulator
  runs it as pi32v2. The MCU is a JieLi AC695N.
- **External flash dump:** [issue #2](https://github.com/briand/uv5r_mini_hardware/issues/2) has a dump of the SPI
  flash, read with the programmer set to A25L80P (8 Mbit). It holds channel memory. The chip is 16 Mbit, so the
  dump is only its first half, but our full read shows the top half is blank, so it likely holds everything.
- **Update mode:** [issue #4](https://github.com/briand/uv5r_mini_hardware/issues/4): A and `=` at power-on are
  enough. That's PTT-A + `=`, as the firmware checks.

## Tones sent while transmitting

| What | Stock | Registers |
| --- | --- | --- |
| DTMF generator on | `sub_01E4D40A(1)` | `REG_24 = 0x8A7F`, `REG_70 = 0xE0E0`, `REG_3F = 0x0800` |
| DTMF pair | `sub_01E4D44C(w1, w2)` | `REG_71 = w1`, `REG_72 = w2`; table of 16 pairs at `0x01E66136` (0-9, A-D, *, #), word = Hz x 10.32444 rounded, then 850 Hz and 1000 Hz |
| One tone on | `sub_01E40B24(1)` | `REG_70 = (REG_70 \| 0xBC00) & 0xFCFF`, then TX mode 4 |
| One tone frequency | `sub_01E40B52(f)` | `REG_71 = f x 1032444 / 10000`, f in 10 Hz; codes 17-20 = 100, 145, 175, 210 (bytes at `0x01E654A2`) |
| Off | `0x01E5072C` | `REG_71/72 = 0`, `REG_24` bit 5 cleared, `REG_70 = 0`, back to TX mode 2, AF mute, amp source 4 off |
| Heard locally | `sub_01E510A2`, setting `0x09` bit 0 | TX mode 4 (`REG_30 = 0xC3FA`, the mic out), `SetAF(241)` = `REG_47 = 0x6140`, `REG_48 = 0xB8A2` |
| Roger beep | `sub_01E4DCC2`, setting `0x17` | the above with 1000 Hz then 850 Hz, 40 ms each (ours: 100 ms each, see below) |
| Tail elimination | `sub_01E4D7BA(1)` from `sub_01E4DCC2`, setting `0x14` | no tone or CTCSS: `REG_51 = (level \| 0x9000) & 0x907F`, `REG_07 = 1137` (55 Hz), `REG_52` bits 13-15 cleared; DCS: `REG_52` bit 15 set. Off: `REG_51 = 0` |
| Transmit tail | `sub_01E4DCC2` sets a 16-bit count at `0x198C0+2797` to 40; the 10 ms tick (`0x01E55044`, inside the 2 ms timer's divide-by-5) counts it down and the main loop (`0x01E4FB9E`) keeps transmitting until 0 | 400 ms after PTT is let go, with or without the settings above |

**Ours differs from stock in three ways (issue 96, 2026-12-15).** Two NRFB radios (V0.04, V0.05) gave a speaker pop
and no tone for the roger and the sidetone. (1) The local sound is played on the MCU's DAC (`FMRX_Tone2`, the key
beeps' path), not through the BK4819's AF output at the fixed `REG_48 = 0xB8A2`; the BK4819 monitor is only the
fallback when the DAC is taken (FM radio) and for APRS. (2) The tone mode is `REG_30 = 0xC3FA` written straight over
`0xC1FE` and back, as the UV-K5 open firmware's EnableTXLink does, not through `REG_30 = 0`, which stops the VCO and PA
for a moment. (3) The roger plays on the 10 ms tick, 100 ms a note, instead of blocking 2 x 40 ms; the squelch tail
starts after it. Emulator: `tests/tone_emu.mjs`; not yet heard on a radio.

`sub_01E510A2(code)` is called only from the key handler during transmit (`0x01E5457E`): digits give their own code,
four other keys give 12-15. `sub_01E400D6(n)` is the amp vote: odd n = a source on, even = off (9/10 = tones).

### PTT-ID (stock `sub_01E4DABA`, sent by `0x01E531D8`)

| Where | What |
| --- | --- |
| external `0xA000`, 11 bytes (read at boot by `sub_01E46F3E` into RAM `0x198C0+559`) | 0-4 own ID codes (0xFF ends), 5 unknown, 6 PTT-ID (bit 0 up code, bit 1 down code; 0xFF on a radio seen), 7 code time, 8 gap time (both 0-5, 6+ read as 1), 9 separator (0-5 = A-D, *, #; 6+ as 4), 10 group call code (0-6 = none, A-D, *, #; 7+ as 5) |
| external `0xA020`, 20 x 16 bytes | group call list: 3 codes, 2 x 0xFF, name in GBK (a radio's own: "成员1"...) |
| external `0xA180` / `0xA190`, 16 bytes each | up code (sent at TX start) and down code (at PTT release), codes 0-15, 0xFF ends |
| BK4819 USB and AM (not stock's; from egzumer's UV-K5 firmware, not checked on this radio) | USB: `REG_47` AF 5, `REG_3D` 0 (else its reset value, `0x2AAB` there), `REG_73` bit 4 (no AFC). Gain by hand: `REG_7E` bit 15 with its place 3 in bits 12-14, then `REG_13` (bits 8-9 LNA short, 5-7 LNA, 3-4 mixer, 0-2 PGA). AM distorts above about -89 dBm |
| external `0xA1A0`-`0xAFFF` | empty (FF) in one NRF radio's dump. Ours from `0xA800`, 32 byte records: the radio's name (`src/store/name.c`); then AES TEXT's servers `0xA820`-`0xA8DF` and settings `0xA8E0`. Changing one erases and writes the 4 KB block at `0xA000` again, with what else is in it. `0xA920` the automatically learned full-battery reading (`src/app/app.c`; [details](BATTERY-AUTO-FULL.md)); `0xAF80`-`0xAFDF`: POWER TEST's bits (`tests/powertest_app.c`) |
| channel byte 12 / 13 | signal code (group call entry) / PTT-ID 0-3; the channel bit and the `0xA000` byte 6 bit are ANDed (`0x01E507B0`, `0x01E508C2`) |
| setting `0x0C` | wait before the up code: (n x 50 + 50) counts |
| setting `0x09` | DTMF sidetone: bit 0 keys, bit 1 PTT-ID (0 off, 1 DT, 2 ANI, 3 both) |

Timing: one counter at `0x198C0+5214` (`h[2607]`), decremented on every call of the stock timer routine
(`0x01E55246`, outside its divide-by-5 10 ms part), taken to be 2 ms: wait 100 ms + 100 ms x n, code and gap
{5, 10, 20, 30, 40, 50} x 5 counts (table `0x01E6556E`) = 50-500 ms. Each code: the pair for the code time, then
`(0, 0)` for the gap time; after the last code (16 at most or 0xFF) a 10 ms wait and everything off. The monitor
(TX mode 4, AF 241, amp source 4) is switched on once at the start when setting `0x09` bit 1 is set.

### Transmit end and the repeater tail

- At PTT release (`sub_01E4DCC2`): roger, tail tone, PTT-ID down code, then a 400 ms count; if setting `0x16` is not
  0, `sub_01E419B6` loads the count at `0x198C0+2803` with setting `0x16` + 2.
- When the 400 ms run out (`0x01E4FF68`): BK4819 mode 0, band switch off, then the count at `0x198C0+2803` = setting
  `0x15`. While it isn't 0 the receive audio isn't switched on (`sub_01E4E2C0`, `0x01E50864`). Codeplug Studio counts
  it in 100 ms (decrement at `0x01E55140`).
- VFO mode takes its PTT-ID from setting `0x0B` (0 off, 1 BOT, 2 EOT, 3 both); channel mode from channel byte 13
  (`sub_01E3F9D0`, into `0x198C0+5905`). Ours: the menu's setting `0x0B` in both modes, ORed with the channel's byte 13 in channel
  mode, so the menu works on channels written with PTT-ID OFF.


### Keypad (checked on a radio, key test ROWS readout, 2026-11-21)

Wired to GND: V/M on PC5, A/B on PC3, flashlight on PC4 (PC2: no key). Row PA6: Menu PC5, Up PC4, Down PC3, Exit PC2. Row PA7: 7 8 9 # on PC5..PC2. Row PA8: 4 5 6 0. Row PA9: 1 2 3 *. The scan needs a settle wait after switching a row: 1 us was too short, 20 us works.

## Boot ROM: entering the USB download (rescue) mode from software (2026-11-27)

From the boot ROM dumped from Sean's radio (0x110000, 64 KB; read in the rescue mode, kept in the git-ignored
`firmware/backups/`):

| What | Where | Fact |
| --- | --- | --- |
| Boot tag | RAM `0x10804`, 8 bytes | `75 73 62 ED 63 81 67 EF` ("usb"...) = USB download mode; `75 61 72 74 D9 C4 05 A8` ("uart"...) = UART download mode. The ROM checks it when no USB key was sent, then clears it, so the next power-on boots normally (ROM `0x001102E8`; the tag words at `0x001102CE`/`0x001102D6`) |
| USB keys | ROM `0x00112002` loop | `0x16EF` (the usual key, as jl-uboot-tool's docs say) and `0x6B7C` (another mode) |
| Soft reset | ROM `0x001102DE` | P33 register `0xA0` (`P3_PR_PWR`, public BR23 SDK) written with `0x10`, then a loop |

Every build uses it since 1.0.1 (before, only DEBUGGING builds): MENU → ABOUT, `*` (`src/app/app.c`
`reboot_to_rescue`): the cable UART gives the USB pins back, 1 s for the PC to see the line let go, then the tag and the
soft reset. On Sean's radio a first try (debug build) restarted but the PC found nothing; the USB pins are given
back since. Not yet seen to work, and not tried in a release build.

## NRFB V0.05 loader verification

[Two reports on #85](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/85)
describe a separate serial problem. On Windows with a PL2303, every pySerial
timeout assignment reconfigured the port during a transfer. The Python flasher
opens the port in nonblocking mode and waits against a monotonic deadline.
A damaged request length of 0x0209 also stalled a CH340 session. Both hosts
limit incoming request lengths to 256 bytes. This limit only applies to the
radio-to-host direction.

The recorded V0.05 recovery starts with two 9600-baud greetings and a
read at offset 0 for 512 bytes. The [optional cable check](NRFB05-RECOVERY.md#optional-cable-check-in-the-browser)
uses the padded greetings reported by everythingsaspringpod. This version
uses synthetic padding and one fixed rate. Only the original short greetings
were captured on our radio.

In the 1.1.2 UART loader model, a payload CRC mismatch at RAM `0xC6F4`
returns 20, mapped to `0x88` at `0xC74E`. A zero word at entry offset
14 continues to the next area. The tone header at SoC `0x7BE4C` covers
data up to `0x939FC` exclusive. A cable update ends at `0x7C000`.
On one GT-5R Mini, the retained bytes accounted for a CRC mismatch
measured twice after [recovery](NRFB05-RECOVERY.md).

## Bootloader: what it checks before it starts the app (2026-11-28)

Stock V0.27's `uboot.boot` (ENC key `0xFFFF`; 16-byte bank header, one bank of 8152 bytes loaded at `0x4000`, data CRC
`0xC5A1` matches), read from its code, not tried on a radio:

| What | Fact |
| --- | --- |
| `sub_00004D8A` | finds the app: CRC16 of the flash header, of the `app_dir_head` entry (and `app_dir_head2`), and of the 30-byte `app_area_head` entry at flash `0x3000`; takes the run address `0x01E00100` from it |
| The app's data CRC | never checked: the app slot's bytes may differ from the entry's CRC |

## Skip duration record

Temporary skip uses bytes 27–28 of the existing 32-byte `MODE_REC`: duration selector 0–3, then marker `T`.
Absent/invalid fields select SESSION. This extends the existing mode/zone/button-map record; no new flash
sector or write range is needed. Only the preference is saved. Exclusions and timers remain in RAM.

### App card links

Descriptions and warnings accept inline `[label](https://example.com/)` links. The card renderer creates text nodes and HTTPS anchors, without parsing HTML. Invalid links remain plain text. Clicking one asks first, showing the full address; it then opens in a new tab with `noopener noreferrer`.

## FM scan candidate timing

The software distinguishes RSSI hits, hardware carrier and open audio. The 120 ms FM candidate
window is promoted to the existing 300 ms window on any carrier observation, retaining the existing
tone allowance. No new RF register setting or hardware timing fact is inferred. See `SCAN-CANDIDATES.md`.

### NAME + FREQ display

The standard build includes 9x12 channel-name and 6x6 detail fonts. Twelve-character names fit on one line in NAME mode, including RX-only channels. NAME + FREQ uses the same name font above a smaller frequency row. Both optional font slots remain available. The logical fourth choice is stored in MODE_REC bytes 29–31 (0xA91D–0xA91F): A/B flag bits, their complement, and marker D. SET_DISP_A/B remain 0/1/2, with NAME as the NAME + FREQ fallback. Old PR value 3 migrates before the stock log is saved. CHIRP sees NAME and leaves the private record intact; selecting FREQ or NUMBER clears the corresponding override on reload. No new flash allocation. See [NAME-FREQUENCY](NAME-FREQUENCY.md).
