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

The SD card was not present during preparation of version 1.1; the new CVT has
not been installed on the card. The existing version 1.0 remains there.
