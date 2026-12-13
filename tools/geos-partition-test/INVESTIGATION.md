# September 26, 2026: intermittent H read discrepancies

## Hardware evidence already supplied

- T photograph: 463 complete sweeps, 118,254 reads, no changed reads/bytes or
  reported I/O errors. T uses ordinary IEC G-P commands.
- First H photograph: 39,854 counted reads, eight changed reads, eight changed
  bytes, no reported I/O errors and zero OR-$03 matches. First mismatch:
  partition 10, offset 178, expected $66, received $A6.
- Second H run: user reported roughly 29,000 reads without differences.
  The subsequently supplied photograph was T, so no final second-H total is
  established. Do not discard the first H failures or ask to repeat T as proof
  that H passed.

The pre-installation WHEELS64 D81 backup has `GEOS format V1.1` at header offsets
173 through 188. Byte 178 is the lowercase `f`, $66. This is fixed signature
data, not a timestamp, free-block counter, or partition name.

## Transfer-code finding

The CMD GEOS support module available through cmd-utils `hdimage.system_payloads`
contains the same $0372/$0375 strobe loop described in PR #19. Executing its
byte-send routine from $0368 with input $66 in py65 produced these VIA writes:

| STA address | Cycles since entry | VIA value |
|---|---:|---:|
| $037A | 27 | $09 |
| $0384 | 42 | $02 |
| $0390 | 62 | $09 |
| $039C | 80 | $02 |

Ignoring unrelated port pins, each symbol carries one bit via inverted CLOCK
(PB3) and the next via inverted DATA (PB1). The decoded pairs are 2, 1, 2, 1,
which assemble low pair first to $66. If the last sampling instant instead
observes the preceding $09 output, the pairs become 2, 1, 2, 2: exactly $A6.

This demonstrates a **compatible timing failure**, not a confirmed cause.
It also explains why the old OR-$03 counter alone cannot classify this error:
the observed XOR difference is $C0, affecting the last pair, not the first.
There is no need for SRQ shift-register output in this routine: all four
symbols are written through the VIA's port B. Turning on the fast-serial push
experiment therefore does not directly address this sender.

## What has and has not been established

The H loop is read-only and compares a header copied from its first read. There
is no intentional update to the signature byte. The compiled application catches
both injected $45->$47 and $66->$A6 changes in the emulator. This excludes neither
hardware-only test issues nor memory corruption on the Commodore.

PiCMD pushes port-B output changes immediately, but executes two CPU cycles per
1 MHz loop and paces after both. The extra sample is between CPU steps, not a
separately clocked half-microsecond boundary. Timing jitter, delayed strobe
recognition, or a delayed later output transition remain plausible; their cause
cannot be identified from one saved mismatch. No firmware timing change has
been made based solely on this evidence.

## Version 1.1 capture

H now preserves the first eight differing bytes and read numbers, snapshots the
returned header before comparison, checks duplicated reference RAM, and retries
each bad read immediately. Retry counts are separate from ordinary read counts.
Tests execute the compiled application with simulated GEOS calls and cover
clean, still-mismatched, and I/O-failed retries plus the exact hardware byte pair.

Use the same firmware/options and WHEELS64 partition. Capture the summary and
failure-detail pages after a few failures. Repeated recovery on the next read
would support a transient problem. The RAM guard or a persistent retry failure
would require different investigation. None of these observations alone proves
which hardware component is responsible.

Version 1.1 was subsequently installed in WHEELS64 (partition 10), as both
`Partition Test` and `PTEST.CVT`, with a partition backup and full read-back
verification. Firmware SHA-256 remained
`ABF84078017658F1CFB085C744F99920B6F7AD11C652435480A941060F2E40E4`.
Before installation, all 819,200 bytes of the returned WHEELS64 partition
matched the version-1.0 post-installation snapshot. Thus no persistent change
to this partition was found after the reported test runs. This does not isolate
the cause of the transient H discrepancies.

## Port-read result and loop diagnostics

The port-read variant (kernel SHA-256
`1ACEE8D9C54D2E31A660DC29EFFDFEBFE6FD2E11E3E48B5DED4775C81CCEFF25`)
was installed before a reported failure: read 492, normalized-header offset 145, $68->$A8; the immediate
retry matched and the reference guard was unchanged. Offset 145 is the `h`
in `wheels64`. This does not establish comparative error rates, because total
run lengths and repetitions are insufficient. The user subsequently confirmed
the Pi had not been power-cycled after replacement: the running firmware for
that report is unknown, so it is NOT a validated port-read experiment.

The next build adds `PICMD_LOOP_DIAGNOSTICS=1`, preserving the port-read and
EMMC diagnostic switches. The production default remains zero. It reuses the
existing Pi 3 pacing timestamps, counts loops longer than one microsecond, and
separates iterations that execute the 256-iteration housekeeping tick. It also
counts the subset whose starting PC is $0372-$039F, the known sender window.
Statistics reset when the emulation loop starts. Guest resets do not clear
them; iterations that exit early to reset are not counted.

At eject, existing opt-in `CMDHDEjectLog=1` adds `LOOP` and `PC0372_039F` lines
to `PICMD-EJECT.LOG`. `house=0` is an ordinary iteration; `house=1` includes
housekeeping. Each line reports loops, over_1us, max_us and the starting PC of
the maximum-duration loop. Read the log after stopping H and ejecting the image
with the existing button/keyboard procedure. No log writes occur in the timing
loop. A new eject overwrites the old report, as before.

Limitations: these counters add work, so the measured failure rate is not a
passive baseline. Timer resolution is one microsecond, and statistics work
after a sample contributes to the next measured interval. The address subset
is a heuristic, not verification of the code currently loaded at that address.
A maximum PC locates an iteration, not the exact instruction responsible for
the delay. This measures gross loop stalls, not the precise physical GPIO
transition time; a clean report cannot rule out fractional-microsecond jitter
or electrical effects. It is a diagnostic build, not a claimed timing fix.

## Confirmed cold-boot timing report

The first returned report lacked all LOOP lines. The user confirmed proper
image eject but no Pi power-cycle after replacement. After an explicit cold
boot, kernel `73F8088E...` produced the expected report. The two captured H
errors were read 55935 / offset 176 / $53->$4F and read 59261 / offset 155 /
$A0->$80. Both retries matched; the reference guard was unchanged. Total H
passes were reported as about 69000, not an exact photographed total.

Preserved log: `target/loopdiag-coldboot-20260927/PICMD-EJECT.LOG`.

- Ordinary: 15,706,240,755 iterations, 2,920 over one microsecond;
  maximum 81,367 us, starting PC $F0A8.
- Housekeeping: 61,593,101 iterations, 372 over one microsecond;
  maximum 3 us, starting PC $DF55.
- Both classic sender-window counters: zero iterations.
- Detach: zero lost sectors/write errors. EMMC: zero timeouts, max 3252 us.

No link between those aggregate stalls and either failed read is established.
In particular, the 81 ms maximum cannot be attributed to SD latency or the
GEOS transfer from these counters alone.

Investigation of the user's existing WHEELS64 partition found the uploaded
drive code in SYSTEM1. Its nibble table is at $051F; byte sending starts at
$054F, strobe polling is $0567/$056A, and port writes are $056F, $057A, $0587,
$0592. It uses an RTS delay at $0647. Therefore the original diagnostic watched
the wrong addresses for this Wheels routine. SYSTEM1 was extracted into the
ignored target capture folder; no proprietary binary is committed.

## Fast-serial DATA overwrite counter

The transfer-code finding above notes that this sender writes all four symbols
through port B, so `PICMD_FAST_SERIAL_PUSH` — which only changes *when* a pin is
pushed — does not address it. That remains true. A separate mechanism was not
considered there, and is now measured.

`PortB_OnPortOut` ends with `DataSetToOut = VIA_Data`, so PB1 decides DATA. But
while PB5 points the fast serial buffer out, `PiCMDHD::Update()` calls
`IEC_Bus::SetFastSerialOutputs()` every cycle, and that assigns `DataSetToOut`
outright. On the real drive the shift register's CB2 output and PB1 are both
open collector onto DATA and therefore OR on the wire; an assignment instead
discards PB1 whenever the two disagree. PR #22 (pottendo/F1relight) changes this
to `DataSetToOut = VIA_Data || value` for exactly that reason.

Whether that applies to this sender depends on something not yet observed: does
the drive hold the buffer out while the port B sender runs? `FASTSERIAL_DATA` in
the eject log answers it. `calls=0` means the buffer never pointed out during
the run and this mechanism is not involved. `overwrites=0` means it did but the
two never disagreed. `overwrites>0` means PB1's level really was discarded while
sending, which is a compatible timing failure for the observed single-symbol
corruption — not a demonstration that it caused any particular bad byte.

The counter changes nothing that is driven; the assignment is untouched. It is
compiled only under `PICMD_LOOP_DIAGNOSTICS`, whose production default stays
zero. A short run is enough for `calls`; a mismatch is not required.

### Result: the overwrite does not occur (December 8, 2026)

Kernel `F9DA22A8...`, cold booted, H run of about 100 reads on WHEELS64
(partition 10), no mismatches. Preserved log:
`target/loopdiag-fastserial-20261208/PICMD-EJECT.LOG`.

```
FASTSERIAL_DATA calls=0 overwrites=0
```

`calls=0` means `fastSerialDirection` was never `FAST_SERIAL_DIR_OUT` for the
whole run, so `SetFastSerialOutputs()` was never reached and the assignment to
`DataSetToOut` never happened. **The overwrite is not involved in this
workload.** PR #22's `DataSetToOut = VIA_Data || value` cannot explain the H
discrepancies, and this line of enquiry is closed. That change remains correct
for the C128 burst-mode path it was written for; it is simply not this bug.

This does not clear the rest of PR #22, which also corrects the T2 shift reload
and the shift-in edge. Those affect the VIA's shift register, which this sender
does not use either.

### Sender window now has coverage, and shows stalls

The same log is the first to show non-zero sender counters, which validates the
v2 addresses taken from SYSTEM1:

```
SENDER_V2 house=0 loops=19882330 over_1us=15 max_us=2 pc=0569
SENDER_V2 house=1 loops=77917   over_1us=0  max_us=1 pc=0554
```

The September capture recorded `PC0372_039F house=0 loops=0` — the classic
window was never entered, so every earlier report said nothing about this
sender at all. The v2 window is entered, so from here the counters mean
something.

Fifteen ordinary iterations inside the sender exceeded one microsecond, with a
maximum of 2us, at `$0569` (the strobe poll). Against symbol gaps of roughly
8-11us a 2us stall is a material fraction of one bit pair, which makes this a
compatible timing failure by the same standard applied to the transfer-code
finding above. It is not evidence of cause: this run produced no mismatch, so
there is nothing to correlate the stalls against. Establishing any link needs a
run long enough to fail, which at the observed rate means tens of thousands of
reads, not a hundred.

Unchanged and still unexplained: `LOOP house=0 max_us=81466 pc=f0a8`, against
`81367` at the same PC in September. The close agreement across two unrelated
runs suggests a fixed event - the base-LBA scan at mount is the obvious
candidate - rather than jitter. EMMC's own maximum wait was 3241us, so it is
not one card access.

Diagnostic v2 changes only the address classification/report label, adding
$054F-$059F and $0647-$0648 alongside the classic window. Its `SENDER_V2` rows
must have nonzero iteration counts before interpreting them as sender timing.
These addresses come from the disk binary; actual use still requires observing
them at runtime. A short H run (~1000 reads), followed by PiCMD eject and power
off, is sufficient for this coverage check. There is no need to wait for a
mismatch. The clock, sampling mode and housekeeping behavior are unchanged.

## December 9, 2026: overnight run, and a uniform failure signature

Kernel `F9DA22A8...` (loop diagnostics), cold booted, H run on WHEELS64 left
running overnight. Screen: 44,900 passes / 44,900 reads, I/O errors 0, changed
reads 1, changed bytes 1, `OR $03` 0, retry OK 1 / bad 0 / I/O 0, reference RAM
guard unchanged. First (only) difference: partition 10, offset 0, `$28` -> `$A8`.
Preserved log: `target/loopdiag-overnight-20261209/PICMD-EJECT.LOG`.

```
LOOP      house=0 loops=34240649025 over_1us=6076 max_us=81548 pc=f0a8
SENDER_V2 house=0 loops=3177636103 over_1us=2069 max_us=2   pc=0569
SENDER_V2 house=1 loops=12461028   over_1us=128  max_us=2   pc=0567
FASTSERIAL_DATA calls=0 overwrites=0
```

34.2 billion 1MHz iterations is about 9.5 hours. One failure in 44,900 reads,
and it recovered on the immediate retry, as every previous one has.

### Every recorded failure is a one symbol lag

Decoding each known expected/received pair into the GEOS turbo's four 2-bit
symbols, low pair first (the assembly order established in the transfer-code
finding above):

| Capture | expected | received | symbols expected | symbols received | wrong |
|---|---|---|---|---|---|
| overnight, offset 0 | `$28` | `$A8` | 0,2,2,0 | 0,2,2,2 | 3 |
| first H run, offset 178 | `$66` | `$A6` | 2,1,2,1 | 2,1,2,2 | 3 |
| port-read run, offset 145 | `$68` | `$A8` | 0,2,2,1 | 0,2,2,2 | 3 |
| coldboot, offset 176 | `$53` | `$4F` | 3,0,1,1 | 3,3,0,1 | 1,2 |
| coldboot, offset 155 | `$A0` | `$80` | 0,0,2,2 | 0,0,0,2 | 2 |

In every case each wrong symbol holds **the value of the symbol before it**, and
the lag then persists to the end of the byte. Where a later symbol still reads
correctly it is because the expected value happens to equal the lagged one, so
those positions do not distinguish the two.

This is a single mechanism, not five unrelated glitches: partway through a byte
the drive's port B output starts arriving after the receiver samples it, so the
receiver latches the previous output from that point on. It subsumes the earlier
transfer-code finding, which predicted exactly this for the final symbol, and
explains why the `OR $03` counter never matched - the differences are whole
symbols, not low bits.

It also rules out several alternatives. A corrupted buffer, a bad SD read or
memory fault would not produce a lagged copy of the preceding symbol five times
out of five; an electrical glitch on one line would not move a whole 2-bit
symbol in step.

### What the counters do and do not say

2,069 ordinary sender-window iterations exceeded one microsecond, maximum 2us,
against one failure. So a stall is plainly not sufficient on its own: it has to
land in the window where a symbol transition is due, which the great majority
of them evidently do not. The two numbers are consistent with that - one fatal
coincidence per couple of thousand stalls - but consistency is not proof, and
nothing here times a stall against the failing read.

A 2us iteration on a loop paced to 1us means roughly one microsecond of lost
time, against symbol gaps of 8-11us. That is not obviously enough to skip a
whole symbol unless the receiver samples close behind the transition, so the
budget does not yet add up on its own and should not be assumed.

`FASTSERIAL_DATA calls=0` again, now over 34 billion iterations rather than
100 reads. The fast serial overwrite is definitively not involved.

### Bearing on PR #22

PR #22 carries `CMDHDHalfCycle` (sub-microsecond pacing of the two 2MHz cycles
within one 1MHz iteration) and `CMDHDTimingFix`, whose diagnostics report
"short overruns caught up". Those target precisely the class of fault described
above - time lost in one iteration pushing subsequent output late - and were
developed independently against the C128 problem. The earlier assessment here
treated them as redundant with the compile-time switches; on this evidence they
are not, and they are the most directly relevant thing to try next.

They have since been split out into PR #27, and the first field observation of
them runs the other way - see below before acting on this.

## December 13, 2026: the timing options made MCOPY worse, once

During the C128 MCOPY work (issue #21), with `CMDHDHalfCycle = 1` and
`CMDHDTimingFix = 1` set in `options.txt`, MCOPY never finished: it stalled
part way through and stayed there. With both commented out and nothing else
changed, the next run copied every file through to the end and failed only at
the completion handshake - the SRQ fault diagnosed in #21.

**This is one run each, and it is not a controlled test.** The machine was
reset between them, the drive had been wedged beforehand, and the board has no
SRQ line fitted, so the fast serial path these options were ported to help was
never under load in either run. It does not establish that they cause a hang.

What it does establish is that the "most directly relevant thing to try next"
cannot be switched on and assumed harmless. Two things are still owed before
PR #27 can be judged:

1. **The C64 Wheels run it was actually ported for** - a long `H` run with both
   options on, against the December 9 baseline of 1 error in 44,900 reads.
   This has never been done.
2. **A deliberate repeat of the MCOPY pairing** - same card, same image, the
   two options toggled and nothing else, in both C64 and C128 mode.

Both default to `0`, so a stock build is unaffected either way, and that is why
#27 is being held open rather than merged or closed.
