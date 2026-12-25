# The receive-audio wire

One wire inside the radio lets the processor hear what the receiver hears. Apps in the **Hardware mod** section use it to
decode digital signals the radio can't decode alone (P25: P25 Phase 1; NXDN). Done on one NRF radio by its owner, 2026-12.

**Your risk.** You open the radio and solder next to two chips. Done wrong, it can stop the radio receiving or working at all.

## What it does

The radio chip (BK4819, marked FD6818 on this radio) puts its received audio out on one leg. That audio normally goes only to the
volume knob and the speaker amplifier. The wire also takes it to the processor's pin 34 (PC6). PC6 is free on this radio: it's the
processor's microphone input, and the radio uses another pin for its microphone. The processor's converter then reads the audio 24 000
times a second.

The AUDIO LINK app (under Bluetooth, its TO PHONE row) sends that sound to a phone; the Remote page's Listen button plays it.

## You need

- A resistor of about 1 kΩ (anything from 470 Ω to 2.2 kΩ works; a through-hole one on thin wire is easiest to handle).
- Thin enamelled (magnet) wire, a fine soldering iron, flux.
- A magnifier. The pads are small.

## Where

| End | Where it is |
| --- | --- |
| Audio out | The radio chip is the square chip with 32 legs (QFN-32). With its dot at the top left, its audio comes out on the bottom-left corner leg (pin 9, counting from the dot) and goes straight to a small capacitor (the DC block). Solder to the **chip side** of that capacitor, not to the leg. |
| Pin 34 | Next to the processor (AC695N, 48 legs) is an empty footprint for a two-pad part. One of its pads is wired to pin 34. The other pad leads to the microphone bias parts and pin 37: leave that one alone. |

Pin numbers on the processor follow the AC6951C LQFP48 pinout.

## Steps

1. Take the battery off. Open the radio.
2. Find both points with a meter: the capacitor's chip side reads near 0 Ω to leg 9 of the radio chip; the footprint pad reads near
   0 Ω to the processor's pin 34.
3. Solder one end of the resistor to the capacitor's chip side.
4. Run magnet wire from the resistor's other end to the footprint pad. Keep it short and away from the antenna parts.
5. Check with the meter: no short to the pads next to either end.
6. Close the radio, then put the battery on.

## Checking it

Open **P25**, press **MENU**: it listens on the side's frequency. With the cable plugged in, `!app s` from
`tools/radiomon.py` shows the counters. Without the wire, nothing is ever found. With it, the receiver's noise reaches the
processor: the P25 LIVE test app (`tests/p25live_app.c`, `c 24000`) shows readings that swing around 470 of 1023.

## What changes

- The system keeps PC6 an input without pulls from the start, so the wire's audio is never driven.
- The speaker and the earphone jack are as before.
- A radio without the wire behaves as before; the apps that need it find nothing.

The facts behind this, with the measurements, are in [RE-NOTES](RE-NOTES.md) (the row "A receive-audio wire to PC6").
