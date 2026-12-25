# The classic Bluetooth baseband of the AC695N (notes for our own small controller)

Source of these notes: the readable form of JieLi's public BR23 SDK controller library (`btctrler.a`, Apache-2.0, see
[THIRD-PARTY.md](THIRD-PARTY.md)), converted with `llvm-ar x` and `clang --target=pi32v2 -x ir -S`. The library keeps its names and DWARF,
so structure layouts and register names can be read. The goal is to write our own small implementation of the upper layers and drop the
library's link manager (about 60 KB). Nothing here is Baofeng's code.

## Layers

| Layer | Library member | Size in the image | Plan |
| --- | --- | --- | --- |
| Hardware layer: frames, RF tables, AFH, eSCO ports, the receive interrupt | `bredr_frame.c.o` | about 6 KB | keep |
| Link layer: scan, page, connection, timeouts, eSCO, role switch, sniff | `bredr_link.c.o` | about 20 KB | replace (only scan, page, one connection) |
| Link manager (LMP): setup, features, authentication, encryption, packet dispatcher | `lmp.c.o`, `lmp_hci*.c.o` | about 28 KB | replace with a small one |
| Task scheduler and buffers | `link_task.c.o`, `link_bulk.c.o` | few KB | replace |

`bredr_frame` calls the layer above through two functions: `bredr_link_rx_irq_handler(frame)` and `bredr_link_timeout_irq_handler()`.
Everything else that `bredr_link` needs from it is the set of `__write_reg_*` and `bredr_bd_*` functions listed below.

## The block

- Registers at `0x1C0000` (about 30 are used). `0x1C0010` is the interrupt status, `0x1C0018` acknowledges (write the bit, as `|=`).
  Status bit 1: a frame received something; bit 9 (`0x200`): the timeout interrupt; bits 10, 11, 2, 0 are only acknowledged.
  `0x1CFD40` (bit 10 set at start) and `0x1CFD44` (the physical address of `bd_base`, the frame memory) are the memory interface.
  `READ_SLOT_CLK()` reads the native clock. Interrupt 27 is the receive interrupt, 28 the slot timer.
- The hardware does the hopping, access codes, whitening, FEC and CRC, the HEC, and the encryption (`encryp_work`, `cryptk` in the frame).
  Software gives it a frame descriptor and buffer pointers. A frame is armed once and the block receives and answers on its own
  (an inquiry scan frame has the FHS packet prepared in its TX buffer and the chip answers an inquiry with it).

## `bd_base` (4196 bytes, in `.bd_base`, starts at the `0x1CFD44` pointer; zeroed by `bredr_bd_init`)

| Offset | Field | Meaning |
| --- | --- | --- |
| 0 | `exchg_table[16]` | u16 per slot of a 16 slot cycle: the 11 bit offset of the frame to use from `bd_base`, and flags in the low bits |
| 32 | `frq_table[4][80]` | channel number map per frame (0, 2, 4 ... 78, 1, 3 ... by `bredr_freq_table_init`; AFH rewrites it) |
| 352 | `encryp_work[16]` | encryption work area |
| 368 | `frame[4]` | four 120 byte hardware frame descriptors (below) |
| 1088 | `link_rx_bulk[2][2][170]` | u32 receive staging |
| 3808 | `esco_rx_buf[80]` | |
| 3908 | `cur_ctrl_frame` | pointer |
| 3932 | `bredr_running`, `eninv_flag`, `frame_used`, `current_frame` | bytes; `frame_used` is a bit mask |
| 3936 | `rx_fhs[20]`, `rx_eir[240]` | received FHS and EIR packets |

## `ctrl_frame` (120 bytes + RF words; all fields `volatile`, offsets in bytes)

`0 bdaddr0..2` (16 bit each, the LAP and UAP of the device whose access code is used), `6 bchl, bchm, bchh` (the BCH syndrome words of
the sync word, written by `__write_reg_bch`), `11 cx`, `12 miscntl`, `13 format` (packet format and training), `14 rxtog`, `15 txtog`,
`16 wincntl` (the receive window; `0x8022` = -32734 for a scan), `18 rxmaxbuf`, `20 txpwr`, `21 txfreq`, `22 rxrssi`, `23 rxfreq`,
`24 txptr0/1`, `28 rxptr0/1` (buffer pointers as 15 bit offsets), `32 linkcntl0/1` (per slot parity: the link control word),
`36 txphdr0/1`, `40 rxstat0/1`, `44 rxphdr0/1`, `48 clk_offsetl/h`, `52 rx_clknl/h` (the clock at the last receive; a change tells the
interrupt handler that this frame received), `56 bitoff`, `58 rxbit`, `60 cryptk[16]`, `76 escorxstat0/1`, `80 lmprxptr0/1`,
`84 acldmpriocntl`, `86 escodmpriocntl`, `88 bufcntl`, `90..95 txbuf0/1cntl, rxbuf0/1cntl, rxbuf0/1stat`, `96..107 tws*`,
`108..` the RF settings (`TXPWER`, `RXGAIN0`, `TXSET`, `RXSET`, `PLL_COMP`, `mdm_set`, `RSSI0..3`, `anl_out`) and their `_t` copies.

## What an inquiry scan sets up (library `__inquiry_scan_enable`, read, not copied)

1. Take a free frame (`bredr_bd_get_frame`).
2. `miscntl = 0`, `wincntl = 0x8022`, `bitoff = 0`, `clk_offset = 0`.
3. The LAP (`local_lap`, the general inquiry access code 0x9E8B33) and its BCH words (`local_bch`) go into the frame.
4. The FHS packet (our address, class of device, clock) is written to a 304 byte task buffer and its address into `txptr0` and `txptr1`;
   with EIR on, the EIR data goes to the extended response slot (`__write_reg_txericntl`).
5. `format = train A/B, 11`; `linkcntl0 = 0x4002 | enable<<8`, `linkcntl1 = 0x4012 | enable<<8` (inquiry scan state).
6. The scan is a task with a run slot length (26 slots), a priority and callbacks (`inquiry_scan_task_ops`), run by `link_task`.

## Page scan (our `page_*` functions, from `__page_scan_enable` and `page_scan_step_2`)

A page scan frame has the device's own LAP and BCH words. Sub-state 0: the master's ID packet arrived (`bd_frame_odd_even(f, 2)`,
`wincntl = 440`, timer 16, `format = 7`). 1: the FHS arrived (packet type 2): read the master's address and clock, `clk_offset = remote
clkn - local clkn`, `wincntl` from the window register, adjust the bit offset, timer 6. 2: the POLL arrived: `rxtog = 0`,
`rxstat |= 128`, window register 46, timer 50. After the third step `miscntl = lt_addr`, `linkcntl(t) = 0x4010`, `linkcntl(t^1) = 0x4000`,
`txphdr = 2`, the buffers are marked empty and the frame is enabled as the connection (`bredr_bd_frame_enable(f, clkoffset & 1, 1)`).

## The connection

- Receive: for each receive buffer with `rxbufcntl` bit 0 set read `rxstat` (high byte `0x8F` is a good packet, low nibble the type),
  `rxphdr` (LLID, flow, length) and the payload at the buffer, then `__clean_reg_rxfull`.
- After every good packet from the master `__rx_adjust_clkoffset` runs (ours: `rx_adjust`): the window goes back to the register value plus
  20, the bit offset is recomputed from `rxbit`, and when the master's clock moved by a slot the clock offset changes by one. Without it the
  link is lost after a few seconds.
- Transmit: for the two buffers (`idx = (txtog & 1) ^ k`) that are empty (`txbufcntl` bit 0) `__write_reg_txinfo(f, idx, buf, len, llid, 1,
  type)` then `__clean_reg_txempty`. LMP goes as LLID 3 in DM1 (type 3); ACL data as DH1 (type 4), 27 bytes at most.
- LMP PDU: byte 0 is `op << 1 | tid` (tid 0: started by the master).

## Pairing and encryption (legacy, no secure simple pairing)

`in_rand` (op 8) gives the HCI PIN Code Request; the host's PIN reply makes `Kinit = E22(PIN, IN_RAND, our address)`. `comb_key` (op 9):
`LK_K = E21(random, our address)`, the link key is `LK_K_A xor LK_K_B`; the host is told with Link Key Notification. `au_rand`/`sres`
(ops 11, 12) use E1 and keep the ACO. `start_encryption_req` (op 17): `Kc = E3(link key, EN_RAND, ACO)`; the key goes as eight 16-bit words
into the frame at byte 60 and `__write_reg_encry(f, 1, 1)` switches the hardware on. E1, E21, E22 and E3 are the library's
(`authentication.c.o`), nothing else of its link manager is in the image.

## What stays of the library in a classic build

Only the hardware layer and the RF tables: `bredr_frame`, `bredr_slot_timer`, `bredr_low_power`, `analog`, `RF`, the crypto functions.
The library's link manager (`lmp`, `lmp_hci`, `lmp_rxtx`, `bredr_link`, `bredr_dut`, `tws_*`) is not linked. `src/platform/jl_sdk/bt_stub.c`
has stand-ins for the symbols the rest still names; none of them runs in this firmware (found with `ld.lld --why-extract`).

## Still to do

Sniff, role switch, SCO and eSCO (headphones), A2DP, an initiator side (our own page and inquiry), and the other frame types
(DM3, DH3, DH5).
