# Fitting the SRQ line on a Pi1541io

C128 **fast serial** (burst) clocks its data on the IEC bus's SRQ line. On
hackup's [Pi1541io](https://github.com/hackup/Pi1541io) that is an **optional
fifth level-shifter channel**, and most boards were assembled without it,
because the build notes at the time said:

> This signal is not used by the C64 and currently it isn't used by the Pi1541
> either. So, there is no need to fit those components now.

That was true in 2018. It is not true for Pi-CMD. Without these parts a C128
quietly falls back to standard serial - nothing looks broken, it is just slow.
On the board below, HD-TOOLS.128 took **23 seconds** from Pi-CMD and **4
seconds** from a real 1581 on the same bus, with JiffyDOS off.

A C64 never uses SRQ, so none of this applies unless you have a 128. See
[Is it worth it?](#is-it-worth-it) before you reach for the iron.

## First: check whether yours is already fitted

You do not have to open anything up. Set `CMDHDEjectLog = 1` in `options.txt`,
use the drive from a C128 **with JiffyDOS switched off**, eject, and read
`PICMD-EJECT.LOG`:

```
SRQ EDGES: in=1 out=0
```

| Reading | Means |
|---|---|
| `in=0` or `in=1` | the line never moved - almost certainly not connected |
| `in` in the thousands | the line works; your problem is elsewhere |
| `out=0` | the drive never drove it, which follows from the above |

`in=1` rather than `in=0` is not a near miss. An unconnected GPIO 21 floats,
the BCM283x pulls that pin down, and low on this bus reads as *asserted* - so
it latches once at startup and then sits there forever. That single edge is the
signature of a dead line, not of a quiet one.

**JiffyDOS has to be off for this test to mean anything.** It carries the
whole transfer on CLOCK and DATA and never touches SRQ, so with it active a
working line and a missing one both report `in=1`. See
[Is it worth it?](#is-it-worth-it) for why.

If you have an I2C display, the ACTIVE lamp also reads `ACT FAST` (or `FAST` on
a 128x32 panel) while SRQ is moving, so you can watch for it during a load -
with the same JiffyDOS caveat.

## What is missing

This is the underside of a rev 4 board with the channel **not** fitted. The
`SRQ reserved` box is on the left; every footprint in it is bare.

![Underside of a Pi1541io rev 4, SRQ group unpopulated](images/pi1541io-rev4-srq-unpopulated.jpg)

Compare it with the `7406 / simple` box along the top: **J5, J6, J7, J8** all
have solder on them. Those are the four channels that already work - ATN,
CLOCK, DATA and RESET. The fifth is the one you are adding.

## Parts

All four are surface mount and all are on the underside. Values are from
hackup's own BOM for rev 4.

| Designator | Value | Package |
|---|---|---|
| **Q5** | BSS138 N-channel MOSFET | SOT-23 |
| **R14** | 10 kΩ | 0805 |
| **R15** | 10 kΩ | 0805 |
| **R13** | 1 kΩ | 0805 |

The designators are silkscreened, so you do not have to work out which pad is
which from the schematic.

You can confirm the grouping from the BOM yourself: there are five BSS138s
(Q1-Q5) and ten 10k resistors (R5-R12, R14, R15) - one MOSFET and two pull-ups
per channel, five channels. Four are populated. **Q5 + R14 + R15 is the fifth.**
R13 is separate: it is the 1 kΩ pull-up for the 7406's open-collector SRQ
output, the same job R3 and R4 already do for DATA and CLOCK.

0805 and SOT-23 are the two friendliest SMD packages to hand-solder. 0805 is
big enough to hold in tweezers and SOT-23 has real gaps between its legs.

### Which pad is which on Q5

If you want to check rather than trust the silkscreen, the schematic gives you
a free test: **every gate on Q1-Q4 is tied to +3.3V.** With a continuity meter,
whichever of Q5's three pads rings out to a Q1-Q4 gate (or to the 3.3V rail) is
the gate. Of the other two, the one that rings to R14 is the source - the 3.3V
side - and the remaining one is the drain, on the 5V bus side.

## Then bridge J9

**This is the step a parts list alone would miss.** Fitting the components is
not enough on its own.

J9 is a three-pad solder jumper and the SRQ equivalent of J5-J8. The centre pad
is the level-shifter node; one outer pad goes to the Pi's input GPIO, the other
to the output side. That is what the `7406` and `simple` labels select:

- **`7406`** - split lines with the 7406 fitted. The level shifter feeds a
  dedicated input GPIO and the 7406 drives the output. This is the
  `splitIECLines = 1` configuration, and it is what Pi-CMD is developed on.
- **`simple`** - one GPIO does both through the shifter, no 7406.

**Bridge J9 on the same side as J5-J8 already are.** You do not need to work
out which pad is which; just match the four channels that already work.

For the record, the SRQ channel reaches **GPIO 21 (header pin 40)** for input
and **GPIO 19 (header pin 35)** for output, which is what the firmware expects.

There is no J16 on rev 4. It appears in the rev 5 schematic; the rev 4 board
goes straight from J9 to R13.

## Confirming it

No configuration changes are needed - the firmware uses SRQ whenever the
computer does. Load something on the C128 **with JiffyDOS off** and:

- the OLED's ACTIVE lamp should read `ACT FAST` during the transfer
- `PICMD-EJECT.LOG` should show `SRQ EDGES: in=` in the thousands, not 1
- a long load should be several times quicker than before

With JiffyDOS left on you will see none of that even though the soldering is
good, because JiffyDOS does not use the line you just fitted. Check your work
with it off, then turn it back on if you want it.

## Is it worth it?

Honestly, for a lot of setups: not especially.

**It does nothing at all for a C64.** The C64 has no fast serial, and the
GEOS/Wheels turbo routines upload their own code that bit-bangs port B rather
than using SRQ. Nothing on a 64 touches this line.

**On a C128 with JiffyDOS, it does much less than you would expect.** JiffyDOS
replaces the serial routines with its own protocol over CLOCK and DATA, and
does not use SRQ at all. HDOS implements JiffyDOS itself, so a JiffyDOS-equipped
128 already loads quickly without any of this.

What actually needs it:

- **CP/M.** The C128's CP/M talks to drives through burst mode directly,
  bypassing the KERNAL and therefore JiffyDOS entirely. If CP/M matters to you,
  this is the one that counts.
- **Software that issues burst commands itself**, rather than going through the
  KERNAL.
- **C128 mode without JiffyDOS** - the stock KERNAL negotiates fast serial, and
  without SRQ it falls back to the slow path.

If you are developing or debugging Pi-CMD, there is a further reason: without
this channel you cannot exercise the fast serial path at all, so you cannot
reproduce or verify anything that depends on it.

The parts cost pennies. But if you run JiffyDOS, never touch CP/M, and only
want files to load quickly, you can reasonably skip it.
