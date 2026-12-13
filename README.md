# Pi-CMD

A real-time, cycle exact CMD-HD hard drive emulator for the Raspberry Pi,
based on Stephen White's [Pi1541](https://github.com/pi1541/Pi1541).

Where Pi1541 emulated a Commodore 1541/1581 floppy drive, Pi-CMD emulates the
Creative Micro Designs (CMD) HD series SCSI hard drive. It runs the **original
CMD boot ROM and HDOS on emulated hardware**, so every HDOS command, partition
type and behaviour works exactly as it does on the real drive;-

- R65C02 CPU @ 2MHz (cycle stepped, all Rockwell opcodes)
- U10 6522 VIA (IEC bus, ATN auto-acknowledge, fast serial shift register)
- U9 6522 VIA + U13 PLD (SCSI data bus and phase handshaking)
- U11 8255A PPI (front panel buttons, SCSI control, memory banking)
- U20 latch (LEDs, RAM write protection)
- RTC-72421 real time clock
- 64K RAM, 16K boot ROM
- SCSI hard disk(s) backed by DHD image files streamed from the SD card

The hardware model follows VICE's CMD-HD emulation (cmdhd.c/scsi.c by
Roberto Muscedere), rebuilt on Pi1541's bare-metal cycle-exact framework.

## Hardware

The board this is developed and tested on is **hackup's
[Pi1541io](https://github.com/hackup/Pi1541io)**, rev 4 in particular. It is
split line ("Option B") hardware with a 7406 buffer, BSS138 bidirectional level
shifters on every IEC line, five buttons and an I2C header for an OLED. For
that board:

```
splitIECLines = 1
CMDHDAtnOutGPIO = 24
```

Other Pi1541 compatible interfaces should work for ordinary drive operation,
but two things are board specific and worth checking before you build a card:

- **Line inversion.** `invertIECInputs` / `invertIECOutputs` - the defaults suit
  a 7406; use `invertIECOutputs = 0` for a 7407.
- **Driving ATN.** Needed only so the SWAP buttons can reprogram whichever
  drive currently owns device 8 or 9. Which pin, and whether the board can do
  it at all, varies - see [Swapping device numbers](#swapping-device-numbers).
- **The SRQ line**, if you want C128 fast serial - see below. Most boards were
  not built with it.

A Pi 3B or 3B+ is recommended; see [Notes and limitations](#notes-and-limitations).

### C128 fast serial needs the SRQ line fitted

Fast serial (C128 burst) clocks data on **SRQ**, and on a Pi1541io that is an
optional fifth level-shifter channel that most boards were assembled without -
hackup's build notes said at the time that the signal was unused, which was
true in 2018. Without it a C128 quietly falls back to standard serial: nothing
looks broken, it is just slow.

A C64 never uses SRQ, so this only matters if you have a 128 - and with
JiffyDOS it matters less than you would think, because JiffyDOS does not use
SRQ either. CP/M does.

**[Fitting the SRQ line on a Pi1541io](docs/fitting-srq.md)** covers how to
tell whether yours is connected without opening anything up, which four parts
are missing, the solder jumper that is easy to overlook, and whether it is
worth doing at all.

## What you need on the SD card

1. **A CMD HD boot ROM.** Copy a dump of the CMD HD boot ROM (v2.80
   recommended; 16K, or the common 32K dump containing the image twice) to
   the root of the SD card named `cmdhd-bootrom.bin`.
   Alternative names found automatically: `bootromCMDHD-v2-80.bin`,
   `cmd_hd_bootrom_v2.80.bin`, `cmdhd.rom` — or set `CMDHDRomName` in
   options.txt.

2. **A disk image** - a file of zeros, which is what a blank SCSI drive looks
   like to a CMD HD.

   **Create it at the size you want the drive to be.** The file *is* the
   drive's capacity: the emulator refuses any write past the end of it, and
   HD-TOOLS will not grow it for you. Sectors are 512 bytes, so make the size a
   multiple of 512.

   250MB is a sensible starting point - roughly 1,400 1541 disks' worth:

   ```
   Linux, macOS      truncate -s 250M hd0.dhd
                     (or: dd if=/dev/zero of=hd0.dhd bs=1M count=250)

   Windows           fsutil file createnew hd0.dhd 262144000

   PowerShell        $f = [IO.File]::Create("$PWD\hd0.dhd")
                     $f.SetLength(250MB); $f.Close()
   ```

   Put it in the `/cmd-images` folder. Both `.dhd` and `.img` extensions are
   recognised. A blank image then needs HDOS installing onto it - see
   [Installing HDOS](#installing-hdos).

   The card must be **FAT32**: the Pi's boot ROM only understands
   FAT12/16/32, so an exFAT card will not boot at all. FAT32 cannot hold a
   file of 4GB or more, so keep each image below that - and for more storage
   than one image can hold, add further SCSI units (point 3) rather than
   reaching for exFAT.

3. Optionally, additional SCSI units: files named like the main image but
   with extension `.s<ID><LUN>` (VICE convention, e.g. `HD0.s10` for SCSI
   ID 1 LUN 0) are attached automatically.

## Using it

- At power up, mount `AutoMountImage = HD0.dhd` from `options.txt` directly,
  without showing the file browser. The filename must match an image in
  `/cmd-images` (case insensitive, including its extension). With the option omitted, mount the
  first `.dhd` or `.img` alphabetically in that folder. A missing configured
  image does not silently select a different disk.
- The display shows `Mounting` during image loading. The browser is used when
  no image is available, mounting fails, or you explicitly eject. The boot ROM
  filename is no longer displayed over the browser or mounted-image status.
- The drive then boots the real boot ROM which loads HDOS from the image -
  just like a real CMD HD spinning up. Give it a few seconds.
- The drive's device number comes from the image itself, the way a real CMD HD
  keeps it on the disk rather than in a jumper. Change it with
  CMD's HD-TOOLS in configuration mode, or with `U0>`. To force one regardless, set `CMDHDDeviceID = 8` (or any other number)
  in options.txt and the configuration block is patched on the fly, the way
  VICE does it.
- Every HDOS command works, because HDOS itself is what runs them - see
  [Commands](#commands) below.
- An IEC bus reset resets the emulated drive (like a real HD) and stays in
  emulation. Exit back to the browser with button 5 / ESC.

### Commands

There is no command list for this branch to maintain, and that is rather the
point. Pi-CMD does not reimplement the drive: it emulates the CMD HD's hardware
and runs the genuine boot ROM, which loads the genuine HDOS from the image, so
**every command a real CMD HD understands works and behaves as the CMD HD
manual describes it.** That includes a good deal Pi1541 never supported:

- **Partitions.** `CP` / `C<Shift-P>` to select one, and the full partition
  table: native, 1541, 1571, 1581, 81-C, PBUF and FORN types.
- **Native mode subdirectories.** `CD`, `MD`, `RD` with true subdirectories,
  not FAT folders pretending to be them.
- **Direct block access.** `U1`/`U2`, `B-R`/`B-W`, `B-P`, `B-A`, `B-F`.
- **Memory commands.** `M-R`, `M-W`, `M-E`, against the drive's real RAM.
- **REL files**, with `P` positioning.
- **Real time clock.** `T-RA`/`T-WA` (ASCII), `T-RB`/`T-WB` (BCD),
  `T-RD`/`T-WD` (decimal).
- **Software device swap.** `S-8` / `S-9`, the software equivalent of the front
  panel SWAP buttons.
- **Software write protect.** `W-1` / `W-0`.
- `N` (format), `S` (scratch), `R` (rename), `C` (copy), `V` (validate),
  `I` (initialise), `U0>` (device number), `UI`/`UJ` (reset).
- **JiffyDOS**, which HDOS implements itself, and C128 burst/fast serial.
- **GEOS**, using the GEOS/HD driver HD-TOOLS installs alongside HDOS.

### Front panel buttons

The real CMD HD has four front panel buttons: **SWAP 8**, **SWAP 9**,
**WRITE PROTECT** and **RESET**. While emulating, they map onto the board's
buttons like this (all remappable in options.txt);-

| Board button | CMD HD function |
|---|---|
| 1 | SWAP 8 |
| 2 | SWAP 9 |
| 3 | WRITE PROTECT |
| 4 | RESET |
| 5 | exit emulation, back to the file browser (not a CMD HD button) |

```
//CMDHDButtonSwap8 = 1
//CMDHDButtonSwap9 = 2
//CMDHDButtonWP = 3
//CMDHDButtonReset = 4
//CMDHDButtonExit = 5
```

Set any of them to `0` to disable that function. ESC on a USB keyboard also
exits emulation, so button 5 can be freed up if you prefer.

SWAP 8, SWAP 9 and WRITE PROTECT are **momentary**, exactly like the real
front panel - the button state is presented to HDOS through the 8255A and
HDOS decides what a press means (swapping the drive's device number to 8 or
9, toggling write protection, and so on).

RESET takes effect when the button is **released**. That is what makes the
hardware's start up combinations work: hold WRITE PROTECT (or a SWAP button)
down, tap RESET, and the drive samples the held buttons as it boots, exactly
as it would on the real front panel.

These buttons are independent of the file browser mappings (`buttonEnter`,
`buttonUp`, ...), which still apply while you are choosing an image.

`S-8`/`S-9` and `W-1`/`W-0` do in software what SWAP and WRITE PROTECT do in
hardware. Note the manual's caveat that a write protect applied from the front
panel cannot be released by software.

### Installing HDOS

HDOS lives **inside** the image, as it does on the real drive - there is no
separate HDOS file to copy. A blank image therefore needs it installed once,
with CMD's HD-TOOLS, the same as commissioning a new SCSI drive on real
hardware. Once that is done the image boots on its own and you can create
partitions in the normal way.

**Installation mode** is what the drive enters to allow that, and it is reached
the way the real front panel reaches it: hold SWAP 8 + SWAP 9 while tapping
RESET. The status row shows `INSTALL MODE` once you are in it, and the drive
answers on device 30. The emulator also holds those two buttons for you at
power up when the image is smaller than 144 sectors (73,728 bytes) - too small
to be a real drive, so it assumes a fresh one. An image of any useful size is
well past that threshold and will not trigger it.

From CMD's HD-TOOLS disk, in this order:

1. **LLFORMAT** - low level format.
2. **CREATE SYS** - writes the device table and partition table, then chains
   to **REWRITE DOS**, which installs HDOS and the GEOS driver. Both files must
   be on the same floppy.

CREATE SYS sets the device number to 12, the factory default. It talks to
device 30 throughout, so the drive staying on 30 during the install is correct;
it moves to 12 on the reset afterwards.

This has been done successfully on a 40MB image. Note that a blank image is
scanned end to end at mount and again by LLFORMAT - there is no configuration
block to find, so the search runs the whole disk - which on a large image takes
a noticeable while. The status row shows `SCANNING nn%` while it happens. Once
HDOS is installed the same scan stops within the first percent and mounting is
quick from then on.

### CMD HD settings in options.txt

```
// Name of the CMD HD boot ROM file
//CMDHDRomName = cmdhd-bootrom.bin

// Force the drive's device number (0 = respect what is stored in the image).
// Only works once the image HAS a stored number - see "Device numbers" below.
//CMDHDDeviceID = 0

// Size in MB of the RAM cache in front of the DHD image (default 24)
//CMDHDCacheMB = 24

// MB to preload and pin at mount (default 18; 0 disables).
// Capped at three quarters of the allocated cache; the rest serves other data.
//CMDHDPreloadMB = 18

// Optional report in FatFS current directory after eject (default off).
//CMDHDEjectLog = 0

// GPIO used to pull the IEC ATN line low (0 = off, 24 on a Pi1541io).
// Needed only so the SWAP buttons can reprogram another drive - see
// "Swapping device numbers" below.
//CMDHDAtnOutGPIO = 24

// Show the front panel lamps on the I2C LCD/OLED (1 = on, the default)
//CMDHDLcdLamps = 1
```

### Device numbers

The drive's device number is a **configuration parameter stored on the disk**,
not a jumper. The manual puts it plainly: "DEFAULT DEVICE NUMBER - the device
number of the HD after power on or reset. This has been preset to 12."

That has a consequence worth understanding before you commission a fresh image:

| Image | Normal boot | Installation or configuration mode |
|---|---|---|
| Blank | **device 30** (no HDOS to run) | **device 30** |
| HDOS installed | its stored number, 12 unless changed | **device 30** |

**Device 30 means the boot ROM has the bus rather than HDOS**, and that happens
for two different reasons. Installation mode (SWAP 8 + SWAP 9) and
configuration mode (WRITE PROTECT) both put it there deliberately, on a drive
that has HDOS - that is how you get back in to change settings. But a blank
image lands there too, and stays: there is no HDOS on the disk to hand over to.
So a fresh image sits on device 30 from the moment you power it up, without
touching a button, and that is how HD-TOOLS reaches a drive that has never been
installed.

The status row tells you which of the three you are in, from the buttons that
were held at the reset that started the drive - which is the same thing the
real front panel goes by, since it only samples them as the drive comes up:

| Shows | Means |
|---|---|
| `INSTALL MODE` | SWAP 8 + SWAP 9 were held. Ready for HD-TOOLS. |
| `CONFIG MODE` | WRITE PROTECT was held. |
| `NO INSTALL` | Neither. The drive is on 30 only because the image has no HDOS. |

Nothing here is simulated: the boot ROM decides all of it. Pi-CMD passes the
buttons through the 8255A exactly as the panel wires them, and reads the
resulting device number back out of HDOS's zero page.

**`CMDHDDeviceID` cannot help here.** It works by patching the configuration
block as the drive reads it, so with no block there is nothing to patch and the
setting is silently ignored. Use installation mode. Once HD-TOOLS has written a
configuration block the override behaves normally.

### The front panel lamps on an LCD

If you have an I2C display configured (`LCDName`), the drive's indicator lamps
are shown on it while emulating, with a POWER tile added:

```
POWER   ACTIVE
ERROR   WR PROT
D8  D9  GEOS
<track / temperature>
```

The bottom row uses short tags whatever the panel size - three names will not
fit across sixteen characters as full words.

These OLED panels are **monochrome**, so a lit lamp cannot be a different
colour - it is drawn as an **inverse video block** (a solid bar with the name
knocked out of it), which is easy to read at a glance. Unlit lamps are plain
text.

POWER is lit whenever the drive is running. The other six come straight from
the U20 latch, so they behave exactly as the real panel does - including the
SWAP lamps lighting when the drive has swapped to device 8 or 9, WR PROT
following the write protect state, and the lamps being used as a binary digit
display in FPPS mode.

#### ACTIVE reads FAST while the SRQ line is moving

The real CMD HD has no fast serial lamp, and a monochrome panel has no second
colour to give one, so the ACTIVE lamp changes its **name** instead:

```
POWER   ACT FAST        <- fast serial in use
POWER   ACTIVE          <- ordinary transfer
```

`ACT FAST` is exactly the eight columns of the wide field and `FAST` exactly
the four of a short tag, so nothing else on the panel moves. Lit or unlit
still means the ACTIVITY lamp itself, as before - only the wording changes.

It follows edges on the Pi's SRQ pin, counted in both directions: the computer
clocking a byte into the drive, and the drive clocking one back out. Fast
serial arrives in short bursts, so the name is held for **half a second** after
the last edge - otherwise it would flicker past too quickly to read. It is not
driven by anything inside the emulation, which is what makes it useful: it says
the wire moved.

That makes it a wiring test as much as an indicator. What you should expect:

| What you see | What it means |
| --- | --- |
| `ACT FAST` on a C128 | Fast serial is working. |
| `ACTIVE` only, on a C128 **with JiffyDOS** | Expected - not a fault. See below. |
| `ACTIVE` only, on a C128 **without JiffyDOS** | SRQ is not getting through. Most likely the line is not fitted. |
| `ACTIVE` only, on a C64 | Correct. A C64 has no fast serial at all. |

**JiffyDOS hides this lamp.** JiffyDOS replaces the KERNAL's serial routines
with its own protocol over CLOCK and DATA and never touches SRQ, and HDOS
implements JiffyDOS itself - so a JiffyDOS-equipped 128 already loads quickly
over the ordinary two lines, without fast serial being involved at all. The
lamp stays `ACTIVE`, correctly. Most JiffyDOS users will therefore never see
`ACT FAST`, **even with the SRQ line fitted and working perfectly.**

What still shows it is whatever bypasses the KERNAL: **CP/M**, which talks
burst directly, and software that issues burst commands itself.

So if you are using this lamp to find out whether your SRQ line works, **turn
JiffyDOS off first** - the same caveat applies to the `SRQ EDGES` count in the
eject log. With JiffyDOS active, a healthy line and a missing one look
identical.

**A Pi1541io rev 4 ships with the SRQ channel unpopulated**, so an otherwise
healthy board will never show `ACT FAST` no matter what you do on the 128 -
the drive is driving a pin that goes nowhere, and an unconnected GPIO 21 reads
as a permanently asserted line that never produces an edge. See
**[Fitting the SRQ line on a Pi1541io](docs/fitting-srq.md)** for the four
parts and the jumper involved. The drive only drives SRQ at all when
`splitIECLines = 1`.

On a 128x32 display, or any panel with room for fewer than four text rows,
the layout falls back to short tags (`PWR ACT ERR WP` / `D8 D9 GEOS`) and the
track line is dropped. `ACT` becomes `FAST` on that layout for the same reason.

Set `CMDHDLcdLamps = 0` to leave the LCD showing only what Pi1541 showed.

### The clock

The CMD HD has a battery backed RTC-72421 and stamps files with it. A
Raspberry Pi has no battery backed clock at all, which leaves three separate
questions: what the drive's clock reads, what it does across a power cycle,
and what timestamps the files Pi-CMD itself writes to the card.

**What it does now**

- The emulated RTC free runs from the BCM system timer, so once it is right
  it keeps time while the Pi is powered.
- Set it the way you would a real drive: the `T-W` commands from BASIC, or
  whatever your software uses. GEOS and Wheels set it themselves.
- Setting it writes **`PICMD-RTC.TXT`** in the root of the card, and that is
  read back at startup. A drive reset does not disturb the clock, matching a
  real CMD HD's battery backed one.
- Files Pi-CMD writes to the card - images, `PICMD-EJECT.LOG` - now carry the
  drive's time. They used to be stamped 1980, because `get_fattime()`
  returned zero.

**What it is not**

This is not accurate time. It is *the time the drive was last used*, which is
what you get restoring a saved value with nothing to measure the gap with. If
the Pi is off for a week the clock resumes a week behind until someone sets it
again. For file timestamps that beats a fixed date; for anything that cares
what day it is, it does not.

The save happens when the clock is set and again on eject, both in an idle
window so a card access never lands mid transfer. Pulling the power loses
anything since the last of those.

**If you want the real thing: fit an RTC**

The honest fix is the one CMD used - a battery backed clock chip. A DS3231 or
DS1307 module costs a couple of pounds, runs on the I2C bus that is already
there for the OLED, needs no network, keeps time while the Pi is off, and
works on every Pi model. That is the intended direction here, and it is not
implemented yet.

**Why not WiFi and NTP**

It has been proposed ([#18](https://github.com/xlar54/PiCMD/pull/18)) and the
work behind it is real, but it is a poor trade for a clock. On a Pi 3 the
WiFi chip and the SD card **share the Arasan EMMC controller**, so using the
radio means pointing the storage controller away from the card and back
again - on a device whose whole job is not losing your disk image. It would
also be Pi 3 only, needs ~536KB of buffers, and puts your WiFi password in
plain text on a FAT32 card.

A two pound part on a bus that is already wired does the same job without any
of that.

### Swapping device numbers

The SWAP 8 / SWAP 9 buttons make the drive become device 8 or 9. On real
hardware the HD also reprograms whichever drive currently owns that number,
handing it the HD's own device number - and it does that by taking control of
the serial bus, which requires driving **ATN**.

Pi1541 never drove ATN, so whether your board can do so at all is board
specific, and the pin differs:

| Board | ATN output |
|---|---|
| [Pi1541io](https://github.com/hackup/Pi1541io) (hackup) | GPIO 2 (header pin 3) |
| Pi1541 documented split line pinout | GPIO 12 (header pin 32) |

Set `CMDHDAtnOutGPIO` accordingly. It is **0 (disabled) by default**, because
driving the wrong pin is worse than not driving one at all - and on a Pi1541io
rev 4, GPIO 2 is shared with I2C1 SDA, so it must not be combined with a
display on I2C bus 1.

With it disabled (or if your board has no ATN driver) the drive still swaps
its *own* device number correctly. What it cannot do is move another drive out
of the way, so if you press SWAP 8 while a real drive 8 is on the bus you will
end up with two devices answering at 8 - which looks like a corrupted
directory. In that situation either use SWAP 9, or simply give the HD device 8
permanently (with HD-TOOLS, or `CMDHDDeviceID = 8`)
and move the other drive.

#### How the reprogramming works

HDOS reprograms the other drive by becoming bus controller and sending it the
plain `M-W` command, writing the new listen/talk addresses into its zero page
at `$0077`/`$0078`. The command template is literally in HDOS at `$F2BF`
(`"M-W" $77 $00 $02`), and the sender at `$F296` works like this:

  1. `ORB=0` - release everything and clear ATNA, so the drive will not
     acknowledge its own ATN. This also drives pb6 low, which asserts ATN.
  2. `DDRB=$7A` - make pb6 an output, so ATN actually goes low.
  3. delay about a millisecond.
  4. check VIA `PB0`: did any device pull DATA low in acknowledgement?
  5. if not, abort via `$F295` (restore `DDRB=$3A`) and give up.

So the drive will only proceed if something answers its ATN. `CMDHDAtnOutGPIO`
must therefore name a pin that can really pull ATN low, or step 4 always
fails and the swap silently does nothing.

ATN is open collector, so the pin is driven the way Pi1541 drives its non
split lines: the output latch is always 0, so making the pin an output pulls
the line low and making it an input again releases it. The pin is never driven
high, so it cannot fight the host or another device.

On a Pi1541io rev 4 no board modification is needed: every IEC line reaches the Pi
through a BSS138 bidirectional level shifter (Q1-Q5 with 10k pull ups), so the
same pin that reads ATN can drive it. Use `CMDHDAtnOutGPIO = 24`.

## What goes on the SD card

**One FAT32 partition spanning the whole card.** There is no second partition
and nothing resembling the Raspbian layout. Everything lives in the root
except the images:

| File | What it is |
|---|---|
| `bootcode.bin`, `start.elf`, `fixup.dat` | Raspberry Pi firmware |
| `config.txt` | **Required.** Must contain `kernel_address=0x1f00000`, which is where this kernel links. Without that line the firmware loads it at the default address and the Pi sits on the rainbow test screen. |
| `kernel.img` | Pi-CMD |
| `cmdhd-bootrom.bin` | CMD HD boot ROM (16K, or a 32K dump). **Supply your own** - it is not in this repository. |
| `options.txt` | Configuration |
| `PICMD-RTC.TXT` | Written by Pi-CMD: the clock, carried across a power cycle. Delete it to start from the default date. |
| `cmd-images/*.dhd` | Your images |

Nothing else is needed: no `.dtb`, no kernel command line, no second
partition. Note that Windows only formats up to 32GB as FAT32 from Explorer;
for a larger card use Rufus, fat32format/guiformat, or format it elsewhere.

The Raspberry Pi boot files are kept in **[firmware/3b/](firmware/3b/)** so
they cannot get lost, along with a matching `options.txt` and notes. The boot
ROM is not there and is gitignored - it is not ours to redistribute - and
`kernel.img` you build.

## Notes and limitations

- Supported Pi models: 3B/3B+ recommended (RASPPI=3 build). The 2MHz 65C02
  plus two VIAs is more work per microsecond than a 1MHz 1541; Pi Zero
  builds compile but are not expected to keep up.
- DHD images are streamed from the SD card through a RAM cache
  (`CMDHDCacheMB`). A cache miss stalls the emulated CPU for the duration
  of the SD access, exactly as if the SCSI drive were slow to respond.
- That cache is **write behind**. A write is acknowledged to the computer as
  soon as it reaches RAM and only reaches the card when the serial bus goes
  quiet, when the drive is reset, or on eject - going to the card mid-command
  freezes the emulated CPU far longer than the bus will wait. Cutting the
  power, or pulling the card, with writes still in flight loses them. If a
  flush does fail, the data stays cached for a retry and the drive reports
  CHECK CONDITION / MEDIUM ERROR on its next command rather than pretending
  the write landed.
- Fast serial (C128 burst) is wired through U10's shift register at the bit
  level and SRQ is sampled/driven as the 1581 build did. C64 use (including
  JiffyDOS, which HDOS implements in software) is unaffected.
- The RTC has no battery: it powers up at 2026-01-01 00:00 and can be set
  with the `T-W` commands (or by GEOS) for the session.
- The CMD parallel bus (RAMLink) is not brought out on Pi1541 hardware; the
  lines are emulated as pulled up.
- Pi1541's browse mode - the SD2IEC style handler that answered the bus so
  you could pick an image from the C64 - has been removed, along with its
  D64/G64 floppy emulation. Images are chosen with the buttons and the display,
  or with `AutoMountImage`.

## Source layout

```
src/
├── main.cpp, options.*     top level and configuration
├── rpi/                    bare metal Raspberry Pi: startup, GPIO, mailbox,
│                           I2C, interrupts, timers, EMMC, USB glue
├── fatfs/                  ChaN's FatFS, third party and unmodified
├── emulation/              the CMD HD: R65C02, two 6522 VIAs, the 8255A PPI,
│                           the RTC, SCSI, the machine, and the IEC bus
└── ui/                     screen, I2C LCD, fonts, file browser, input
target/                     all build output; nothing is written into src/
```

Sources include each other by bare name (`#include "iec_bus.h"`), with the
layout expressed as `-I` paths in the Makefile rather than in several hundred
include lines.

## Building

**arm-none-eabi-gcc 10.2 or newer**, plus **make**.

On Windows, the [Arm GNU Toolchain](https://developer.arm.com/downloads/-/arm-gnu-toolchain-downloads)
(the `mingw-w64-i686` host build for `arm-none-eabi`), and make from
[MSYS2](https://www.msys2.org/): `pacman -S make`. On dpkg based Linux systems:

```
apt-get install binutils-arm-none-eabi gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib
```

Unpack the toolchain somewhere with a short path. A deeply nested location
caused the compiler to fail to find its own `sys/errno.h` here.

```
make RASPPI=3          # produces target/kernel.img
```

`RASPPI=2` and `RASPPI=0` (Pi Zero) also build, though only the Pi 3 is tested.
`make clean` removes `target/` outright, so a clean build costs nothing but
time.

On Windows, `build.bat` finds the toolchain and the right make for you, and
avoids a trap worth knowing about:

```
build.bat            incremental build for a Pi 3
build.bat 2          incremental build for a Pi 2
build.bat 3 clean    full rebuild
```

**`make` must be MSYS2's**, not GnuWin32's. GnuWin32 make gets part way and
then fails on the recursive sub-make for `uspi`, because its own install path
contains spaces and brackets (`C:\Program Files (x86)\...`) which the shell it
invokes cannot parse. The error is a shell syntax error near `(` and looks
nothing like a build problem. If both are installed, GnuWin32 is usually first
on `PATH`, so this is the default outcome rather than an edge case.

Header dependencies are tracked (`-MMD -MP` writes a `.d` beside each object),
so editing a header rebuilds everything that includes it and nothing else.
That matters here because a good deal of this emulator lives in headers -
`iec_bus.h` is inlined into `main.o`, `m65c02.h` carries the CPU core - and
before this was in place an incremental build after editing one produced a
kernel with part of the change in it, which on real hardware looks exactly
like a bug in the change. `make clean` is no longer needed before a build you
intend to flash.

## Licence & credits

GPL v3, like Pi1541 - see [LICENSE](LICENSE), and
[3rdPartyFiles.txt](3rdPartyFiles.txt) for the third party code this builds on.

- Pi1541 (c) 2018 Stephen White
- CMD HD hardware model, SCSI and i8255a emulation ported from VICE,
  written by Roberto Muscedere
- RTC-72421 register model after VICE's rtc-72421.c by Marco van den Heuvel

The CMD HD boot ROM is **not** included and is not covered by that licence.
Supply your own dump - see "What you need on the SD card" above.

### Development: IEC timing and cache integration

The `dev/iec-cache-integration` branch ports PR #19 selectively onto current
main. Immediate DATA/CLOCK/ATN output, timestamp-based button debounce, SCSI
error propagation, reset flush deadlines, and physical-media VERIFY survive.
The VIA tests also exposed two fixes kept here: initialize the IRQ pointer and
release the connected IRQ line on reset even after IFR has been cleared.

The cache defaults to 24 MB and falls back to smaller allocations below the
exception-vector page. Preloading defaults to 18 MB and pins only the primary
image; companions use the remaining cache. Idle flushing performs at most one
chunk or one metadata sync per visit across all images. A chunk may require up
to four writes; an in-progress card operation cannot be interrupted. Reset
retains its time budget and eject forces a flush. Eject before power-off.

Eject reporting is **off by default**. Set `CMDHDEjectLog = 1` in `options.txt`
to write `PICMD-EJECT.LOG` in **FatFS's current working directory** after all
images detach. It replaces the previous report. It records discarded sectors
and write errors during detach; zero discarded sectors does not rule out
metadata/close errors. A failing or read-only card may also refuse the report.
`ScsiImage::UnflushedSectors()` and `WriteErrorCount()` remain available in RAM
with logging off, and write errors still feed the drive's status/display.

Hardware comparison switches live in `src/picmd_switches.h`. Use a clean build
for each configuration; compare one change at a time with the same workload,
card and starting image. Host checks cannot establish physical IEC timing.

The [2026-09-25 hardware report](bench-results/README.md) records successful
DOS/Wheels file operations, an eject/restart persistence check, and legacy/fast
SD polling runs with zero reported detach errors or wait timeouts. Fast polling
reduced the observed mean wait from 512 us to 80 us; different wait counts mean
this is not an overall file-copy benchmark. The default configuration is being
submitted for review. The optional port-read sampler and fast-output push remain
disabled and have not been validated by a hardware A/B comparison.

| Switch | Default | Meaning |
| --- | --- | --- |
| `PICMD_EMMC_FAST_POLL` | 1 | Poll without the old millisecond sleeps; 0 restores the old wait algorithm. |
| `PICMD_EMMC_WAIT_DIAGNOSTICS` | 0 | Count waits, total/max elapsed microseconds and timeouts in RAM. |
| `PICMD_SECOND_SAMPLE` | 1 | Snapshot-guarded port-only input sample before the second CPU cycle. |
| `PICMD_PORT_READ_SAMPLE` | 0 | When 1, replace the mid-cycle sample with the same guarded sample at ORB reads. |
| `PICMD_FAST_SERIAL_PUSH` | 0 | Experimental DATA-then-SRQ output after each CPU update, on changes. |
| `PICMD_VIA_IDLE_SKIP` | 1 | Skip timer/shift work while the VIA is idle. |

The following procedure is available for further comparisons; the optional
experiments are not required to use the tested default configuration.

1. **Measure SD polling first.** Build with wait diagnostics enabled and eject
   logging opted in. Compare `PICMD_EMMC_FAST_POLL = 0` and `1`, leaving the
   IEC switches unchanged. The report's `EMMC` line includes the polling mode,
   calls, total/max microseconds and timeouts. Counters reset after mount/preload
   and are captured after detach but before opening the report, excluding the
   report's own writes. Diagnostics add two timer reads per wait; enable them
   in both builds. Totals include the wait hook's time and are not the entire
   SD-access time. The old algorithm checked readiness after 1 us and slept
   about 1 ms only after a failed poll. Its contribution to historical 35 ms
   access times is a hypothesis, not an established measurement.
2. **Compare input sampling.** Keep fast-serial pushing off. Compare the default
   mid-cycle sample with `PICMD_PORT_READ_SAMPLE = 1`, which suppresses the
   mid-cycle read rather than adding a second one. Both use saved output flags
   so newly released lines get time to rise. Both update only VIA port inputs:
   changing `PI_Data` at an ORB read while keeping the older `PI_SRQ` can feed
   incoherent DATA/clock samples into the fast-serial receiver. Setting both
   sampling switches to zero restores main's legacy live sampler for comparison.
3. **Then test fast-serial output.** With the chosen input mode fixed, compare
   `PICMD_FAST_SERIAL_PUSH = 0` and `1`. Previously, fast DATA/SRQ flags changed
   twice per loop but reached GPIO only at the periodic refresh. The experiment
   updates DATA before SRQ on each changed CPU-cycle pair and restores DATA
   after intervening slow-port writes. SRQ output requires split IEC wiring;
   non-split fast-serial output remains unsupported. GPIO ordering is tested,
   but real setup/hold time, receiver behavior and CPU budget need measurement.
   PB5's buffer-direction disconnect is not modeled: a slow-port DATA write
   can still briefly reach the wire before the fast update restores it. Watch
   this transient on the scope if enabling the push makes transfers worse;
   the restore test does not prove that the transient is harmless.

Exercise BASIC LOAD/SAVE, GEOS/GDOS and WHEELS directory/install workflows,
fast serial in both directions, front-panel warm reset, and companion images.
Those broader compatibility checks are not all covered by the recorded runs.
Keep optional experiments disabled unless validating them on the target hardware.
