// Pi-CMD - A Commodore CMD-HD hard drive emulator
//
// Emulates the CMD HD mainboard. The hardware model follows VICE's cmdhd.c
// written by Roberto Muscedere.
//
// This file is part of Pi1541.
//
// Pi1541 is free software : you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// Pi1541 is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with Pi1541. If not, see <http://www.gnu.org/licenses/>.

#include <string.h>
#include <stdio.h>
#include "picmdhd.h"
#include "iec_bus.h"
#include "debug.h"
#include "emmc.h"
#include "looptiming.h"
#if PICMD_LOOP_DIAGNOSTICS
LoopTimingStats cmdLoopTiming = {};
#endif

extern PiCMDHD piCMDHD;

// U10 (IEC VIA) port B, wired like a 1541's $1800 VIA;-
// PB0 data in, PB1 data out, PB2 clock in, PB3 clock out, PB4 ATNA,
// PB5 fast serial direction, PB7 (and CA1) ATN in.
// The shift register carries fast serial data; CB1 is the fast serial clock.
#define VIA10_PINS_FAST_SER_DIR 0x20

// U9 (SCSI VIA);-
// PA0-7 SCSI data bus
// PB out: PB4 SEL, PB3 data direction (U13)
// PB in:  PB7 REQ, PB6 ACK, PB5 SEL&BSY, PB4 SEL, PB3 direction, PB2-0 phase
// Accessing PRA generates the SCSI ACK handshake.

// U11 (i8255A PPI);-
// PA CMD parallel bus data (not connected on the Pi)
// PB7 PATN, PB6 PCLK, PB3 /WP button, PB2 /SWAP9, PB1 /SWAP8, PB0 PREADY
// PC7 PREADY drive, PC6 /PCLK, PC5 /PEXT, PC4 SCSI BSY, PC3 SCSI RST,
// PC2 SCSI ATN, PC1 RAM map, PC0 ROM enable

// SCSI states are setup to reflect the register values coming out of U13 (see VICE cmdhd.c)
#define CMD_STATE_DATAOUT    0x00
#define CMD_STATE_COMMAND    0x01
#define CMD_STATE_DATAIN     0x04
#define CMD_STATE_STATUS     0x05
#define CMD_STATE_MESSAGEOUT 0x03
#define CMD_STATE_MESSAGEIN  0x07

enum
{
	FAST_SERIAL_DIR_IN,
	FAST_SERIAL_DIR_OUT
};

// VIA register indices (see m6522.h)
#define VIA_REG_ORB    0
#define VIA_REG_ORA    1
#define VIA_REG_SR     10
#define VIA_REG_ORA_NH 15

///////////////////////////////////////////////////////////////////////////////
// CPU bus functions
///////////////////////////////////////////////////////////////////////////////

u8 read65C02CMDHD(u16 address)
{
	return piCMDHD.Read(address);
}

void write65C02CMDHD(u16 address, const u8 value)
{
	piCMDHD.Write(address, value);
}

///////////////////////////////////////////////////////////////////////////////
// helpers
///////////////////////////////////////////////////////////////////////////////

// returns 0 if the 256 byte block has the CMD HD signature at its end
static int cmdhd_has_sig(const unsigned char* buf)
{
	static const unsigned char hdmagic[16] = { 0x43, 0x4d, 0x44, 0x20, 0x48, 0x44, 0x20, 0x20,
		0x8d, 0x03, 0x88, 0x8e, 0x02, 0x88, 0xea, 0x60 };
	return memcmp(&(buf[0xf0]), hdmagic, 16);
}

///////////////////////////////////////////////////////////////////////////////
// SCSI user hooks (device number fixing, head position display)
///////////////////////////////////////////////////////////////////////////////

void cmdhd_scsiread(scsi_context_t* scsi)
{
	PiCMDHD* hd = (PiCMDHD*)(scsi->p);
	unsigned track;

	// update the head position indicator; never 100 or above
	track = (unsigned)(((u64)scsi->address * 200) / (hd->imagesize + 1));
	if (track >= 200)
	{
		track = 199;
	}
	hd->headPosition = track;

	// leave if we are not the first disk
	if (scsi->target != 0 || scsi->lun != 0)
	{
		return;
	}

	// correct the device number on the fly since it is stored on the HD,
	// not by a switch or EEPROM (only when the user asks us to force it)
	if (hd->forcedDeviceID && hd->baselba != PiCMDHD::INVALID_BASELBA &&
		scsi->address == hd->baselba + 2)
	{
		// make sure it has the CMD signature first
		if (!cmdhd_has_sig(&(scsi->data_buf[256])))
		{
			if ((scsi->data_buf[0x1e1] != hd->forcedDeviceID) ||
				(scsi->data_buf[0x1e4] != hd->forcedDeviceID))
			{
				DEBUG_LOG("CMDHD: drive number is now %d; was %d in config block\r\n",
					hd->forcedDeviceID, (int)scsi->data_buf[0x1e1]);
				scsi->data_buf[0x1e1] = hd->forcedDeviceID;
				scsi->data_buf[0x1e4] = hd->forcedDeviceID;
			}
		}
		else
		{
			// block we had on record no longer has the signature, invalidate it
			hd->baselba = PiCMDHD::INVALID_BASELBA;
		}
	}
}

void cmdhd_scsiwrite(scsi_context_t* scsi)
{
	PiCMDHD* hd = (PiCMDHD*)(scsi->p);
	u32 temp;

	// A write may have created or moved the configuration block, so the next
	// reset has to look for it again.
	hd->scanNeeded = true;

	// keep track of the maximum lba written to
	temp = scsi->address + 1;
	if (temp > hd->imagesize)
	{
		hd->imagesize = temp;
	}

	hd->headPosition = (unsigned)(((u64)scsi->address * 200) / (hd->imagesize + 1));
}

// We don't actually format the disk, we just remove the 16 byte CMD signature
s32 cmdhd_scsiformat(scsi_context_t* scsi)
{
	PiCMDHD* hd = (PiCMDHD*)(scsi->p);
	int i;

	// What FORMAT UNIT is being asked for here is "leave no CMD signature on
	// this disk", so the three outcomes are:
	//
	//   signature found and erased        - done, success
	//   scanned the whole disk, none there - already true, success
	//   could not look, or could not erase - failure
	//
	// The middle case matters: a fresh blank image has no signature, and
	// formatting one is exactly what installing a new drive does. Reporting
	// failure there would break it.
	s32 result = 0;

	// leave if we are not the first disk - nothing to do, which is not a
	// failure
	if (scsi->target != 0 || scsi->lun != 0)
	{
		return 0;
	}

	// An image with no size cannot be scanned, let alone formatted.
	if (hd->imagesize == 0)
	{
		return -1;
	}

	// figure out where to start looking
	if (hd->baselba != PiCMDHD::INVALID_BASELBA)
	{
		if (hd->baselba < hd->imagesize)
		{
			scsi->address = hd->baselba + 2;
		}
		else
		{
			hd->baselba = PiCMDHD::INVALID_BASELBA;
			scsi->address = 2;
		}
	}
	else
	{
		scsi->address = 2;
	}
	hd->scanSector = 0;
	hd->scanTotal = hd->imagesize;
	// start searching, every 128 LBAs starting from 2 or known base
	while (scsi->address < hd->imagesize)
	{
		hd->scanSector = scsi->address;
		// stop if we hit the end of the file. The scan is incomplete, so
		// whether a signature is present is now unknown - that is a failure,
		// not a clean sweep.
		if (scsi_image_read_uncached(scsi) < 0)
		{
			result = -1;
			break;
		}
		// check for the CMD sig
		if (!cmdhd_has_sig(&(scsi->data_buf[256])))
		{
			hd->baselba = scsi->address - 2;
			// we found it, zero it out
			for (i = 0; i < 16; i++)
			{
				scsi->data_buf[0x1f0 + i] = 0;
			}
			// write it back. If that fails the signature is still there and
			// the disk is not formatted, so say so rather than reporting a
			// successful FORMAT UNIT over an untouched disk.
			result = scsi_image_write(scsi);
			break;
		}
		// otherwise, keep looking
		scsi->address += 128;
	}
	hd->scanTotal = 0;
	return result;
}

///////////////////////////////////////////////////////////////////////////////
// U11 i8255a hooks
///////////////////////////////////////////////////////////////////////////////

// Port A is the CMD parallel bus data; there is no CMD parallel bus (RAMLink)
// on a Pi so the lines are simply pulled up.
static void i8255a_set_pa(i8255a_state* ctx, u8 byte, s8 reg)
{
}

static u8 i8255a_get_pa(i8255a_state* ctx, s8 reg)
{
	return 0xff;
}

// Port B carries the CMD parallel bus handshake lines and the buttons.
// With no CMD parallel bus, PATN(PB7)/PCLK(PB6)/PREADY(PB0) read as 0
// (the bus lines are pulled up and these inputs see them inverted).
static void i8255a_set_pb(i8255a_state* ctx, u8 byte, s8 reg)
{
	PiCMDHD* hd = (PiCMDHD*)(ctx->p);

	hd->i8255a_o[1] = byte;
}

static u8 i8255a_get_pb(i8255a_state* ctx, s8 reg)
{
	PiCMDHD* hd = (PiCMDHD*)(ctx->p);

	return hd->i8255a_i[1] & 0x3e;
}

// Port C is for CMD Parallel bus, SCSI, and memory control (output only):
//  PC7 is for used for driving PREADY
//  PC6 is /PCLK
//  PC5 is /PEXT
//  PC4 is SCSI BSY
//  PC3 is SCSI RST
//  PC2 is SCSI ATN
//  PC1 is RAM mapping
//  PC0 is ROM control
static void i8255a_set_pc(i8255a_state* ctx, u8 byte, s8 reg)
{
	PiCMDHD* hd = (PiCMDHD*)(ctx->p);
	scsi_context_t* scsi = &hd->scsi;

	hd->i8255a_o[2] = byte;
	scsi->atn = ((byte & 4) != 0);
	scsi->rst = ((byte & 8) != 0);
	scsi->bsyi = ((byte & 16) != 0);
	scsi_process_noack(scsi);
}

static u8 i8255a_get_pc(i8255a_state* ctx, s8 reg)
{
	PiCMDHD* hd = (PiCMDHD*)(ctx->p);

	return hd->i8255a_i[2];
}

///////////////////////////////////////////////////////////////////////////////
// VIA port callbacks
///////////////////////////////////////////////////////////////////////////////

// U9 port A drives the SCSI data bus. Changes via the output register or the
// DDR propagate to the bus (the handshake itself happens on PRA access, in
// PiCMDHD::Read/Write).
static void Via9PortA_OnPortOut(void* pUserData, unsigned char status)
{
	PiCMDHD* hd = (PiCMDHD*)pUserData;

	scsi_set_bus(&hd->scsi, hd->via9.GetPortA()->GetOutput());
	scsi_process_noack(&hd->scsi);
}

// U9 port B outputs: PB4 = SEL, PB3 = data direction
static void Via9PortB_OnPortOut(void* pUserData, unsigned char status)
{
	PiCMDHD* hd = (PiCMDHD*)pUserData;

	hd->scsi.sel = (status & 0x10) ? 1 : 0;
	hd->scsi_dir = (status & 0x08) ? 1 : 0;
	scsi_process_noack(&hd->scsi);
}

void PiCMDHD::ResetFastSerialOut()
{
	txByte = 0xff;
	txBit = 0;
	txDelay = 0;
	txArmed = false;
	txLastClock = true;		// the shift clock idles high
	txClockStarted = false;
}

// U10 port B drives the IEC bus (like a 1541's $1800 VIA) and the fast serial
// direction buffer.
static void Via10PortB_OnPortOut(void* pUserData, unsigned char status)
{
	PiCMDHD* hd = (PiCMDHD*)pUserData;
	unsigned oldDirection = hd->fastSerialDirection;

	if (status & VIA10_PINS_FAST_SER_DIR)
		hd->fastSerialDirection = FAST_SERIAL_DIR_OUT;
	else
		hd->fastSerialDirection = FAST_SERIAL_DIR_IN;

	IEC_Bus::PortB_OnPortOut(0, status);

	if (oldDirection == FAST_SERIAL_DIR_OUT && hd->fastSerialDirection == FAST_SERIAL_DIR_IN)
	{
		// Back to input: release what the fast serial driver was holding.
		// Done after PortB_OnPortOut so DATA falls back to this write's PB1.
		hd->txArmed = false;
		IEC_Bus::EndFastSerialOut();
	}
	else if (oldDirection == FAST_SERIAL_DIR_IN && hd->fastSerialDirection == FAST_SERIAL_DIR_OUT)
	{
		hd->txClockStarted = false;
		hd->txLastClock = hd->via10.GetShiftClockOut();
	}
}

///////////////////////////////////////////////////////////////////////////////
// PiCMDHD
///////////////////////////////////////////////////////////////////////////////

PiCMDHD::PiCMDHD()
{
	Initialise();
}

void PiCMDHD::Initialise()
{
	romLoaded = false;
	scanNeeded = true;
	LEDs = 0;
	forcedDeviceID = 0;
	preloadMB = 0;
	ejectLog = false;
	headPosition = 0;
	imagesize = 0;
	baselba = INVALID_BASELBA;
	buttonWP = false;
	buttonSwap8 = false;
	buttonSwap9 = false;
	virtualButtonCountdown = 0;
	virtualButtonMask = 0;
	fastSerialDirection = FAST_SERIAL_DIR_IN;
	ResetFastSerialOut();
	runningRamCode = false;

	memset(ram, 0, sizeof(ram));
	memset(&scsi, 0, sizeof(scsi));
	scsi.p = this;

	memset(&i8255a, 0, sizeof(i8255a));
	i8255a.p = this;
	i8255a.set_pa = i8255a_set_pa;
	i8255a.set_pb = i8255a_set_pb;
	i8255a.set_pc = i8255a_set_pc;
	i8255a.get_pa = i8255a_get_pa;
	i8255a.get_pb = i8255a_get_pb;
	i8255a.get_pc = i8255a_get_pc;

	// Each VIA gets its own interrupt line; they are wire-ORed onto the CPU
	// IRQ in Update(). (Sharing one Interrupt object would let one VIA release
	// the other's assertion.)
	via9.ConnectIRQ(&via9IRQ);
	via10.ConnectIRQ(&via10IRQ);

	via9.GetPortA()->SetPortOut(this, Via9PortA_OnPortOut);
	via9.GetPortB()->SetPortOut(this, Via9PortB_OnPortOut);
	via10.GetPortB()->SetPortOut(this, Via10PortB_OnPortOut);

	// Unconnected U10 port B inputs read high.
	via10.GetPortB()->SetInput(0x40, true);

	scsi_reset(&scsi);
	// don't allow more than a 24-bit value -2 to be returned on disk query
	// as this will cause problems for CMDHD tools
	scsi.limit_imagesize = 0xfffffe;
	scsi.user_format = cmdhd_scsiformat;
	scsi.user_read = cmdhd_scsiread;
	scsi.user_write = cmdhd_scsiwrite;
}

bool PiCMDHD::SetROM(const unsigned char* data, unsigned size)
{
	romLoaded = false;

	if (size == 0x4000)
	{
		memcpy(rom, data, 0x4000);
		romLoaded = true;
	}
	else if (size == 0x8000)
	{
		// 32K dumps carry the 16K image twice; use the lower half.
		memcpy(rom, data, 0x4000);
		romLoaded = true;
	}
	return romLoaded;
}

void PiCMDHD::UpdateButtonInputs()
{
	u8 v = 0x7f;

	if (buttonWP) v &= ~0x08;
	if (buttonSwap8) v &= ~0x02;
	if (buttonSwap9) v &= ~0x04;
	v &= ~virtualButtonMask;

	i8255a_i[1] = v;
}

void PiCMDHD::SetWPButton(bool pressed)
{
	if (buttonWP != pressed)
	{
		buttonWP = pressed;
		UpdateButtonInputs();
	}
}

void PiCMDHD::SetSwap8Button(bool pressed)
{
	if (buttonSwap8 != pressed)
	{
		buttonSwap8 = pressed;
		UpdateButtonInputs();
	}
}

void PiCMDHD::SetSwap9Button(bool pressed)
{
	if (buttonSwap9 != pressed)
	{
		buttonSwap9 = pressed;
		UpdateButtonInputs();
	}
}

void PiCMDHD::Reset()
{
	int units;
	int i;

	// Write back a bounded amount before the drive restarts.
	//
	// Reset is a good moment to get dirty chunks onto the card - the machine
	// is usually about to be powered off or reconfigured, and the cache is the
	// only copy of anything acknowledged but not yet written. It is not a free
	// moment though: this path is reached from the IEC RESET line as well as
	// from the front panel button, and WaitUntilReset() returns as soon as the
	// host releases RESET. The computer is therefore already running and about
	// to poll a drive that cannot answer ATN while it is talking to the card.
	//
	// A full flush is unbounded - 32MB of cache is 8192 chunks, and at the 35ms
	// per access measured on this hardware that is minutes. So take a slice and
	// leave the rest to the idle path, which runs when the bus is genuinely
	// quiet. The slice is a quarter second of real time, which the host will
	// not notice on top of its own reset.
	ScsiImage::FlushSome(ScsiImage::RESET_FLUSH_MICROS);

	via9.Reset();
	via10.Reset();

	// setup default inputs to U11 (pullups/downs)
	i8255a_i[0] = 0xff;
	i8255a_i[1] = 0x7f;
	i8255a_i[2] = 0xe3;
	scsi_dir = 0;
	fastSerialDirection = FAST_SERIAL_DIR_IN;
	ResetFastSerialOut();
	runningRamCode = false;
	virtualButtonMask = 0;
	virtualButtonCountdown = 0;

	// The HD ROM does a series of hardware checks on reset if it doesn't
	// find a signature in memory; otherwise it skips to the boot loader.
	// Any virtually held buttons are released after this window.
	bool coldBoot = cmdhd_has_sig(&ram[0x9000]) != 0;

	// Look for the base lba again only if something has written to the disk
	// since the last look - that is the only way it can move. On a blank image
	// the scan reads the entire disk, so repeating it on every reset made
	// installing HDOS pay for it several times over.
	if (scanNeeded)
	{
		FindBaseLBA();
	}

	// count the number of connected drives
	units = 0;
	for (i = 0; i < SCSI_MAX_DISKS; i++)
	{
		if (disk[i].IsAttached())
		{
			units++;
		}
	}

	// if the image size is too small, put the drive in installation mode
	// (virtually hold SWAP8+SWAP9); but if there is more than one drive
	// connected, go to normal mode
	if (disk[0].IsAttached() && imagesize < 144)
	{
		if (units == 1)
		{
			virtualButtonMask = 0x06;
			virtualButtonCountdown = coldBoot ? 16000000 : 1000000;	// 2MHz cycles
			DEBUG_LOG("CMDHD: Image size too small, starting up in installation mode.\r\n");
		}
		else
		{
			// remove scsi ID 0
			disk[0].Detach();
		}
	}

	// Latch the mode the front panel asked for. The buttons are sampled as
	// the drive comes up, so this is the moment that decides it - and the
	// virtually held pair counts, since that is installation mode too.
	if ((buttonSwap8 && buttonSwap9) || virtualButtonMask == 0x06)
		panelMode = PANEL_INSTALL;
	else if (buttonWP)
		panelMode = PANEL_CONFIG;
	else
		panelMode = PANEL_NONE;

	UpdateButtonInputs();

	// propagate inputs to output
	i8255a_reset(&i8255a);

	m65c02.Reset();

	IEC_Bus::Reset();

	// On a real drive the outputs look like they are being pulled high (when
	// set to inputs) (taking an input from the front end of an inverter).
	IOPort* portB = via10.GetPortB();
	portB->SetInput(VIAPORTPINS_DATAOUT, true);
	portB->SetInput(VIAPORTPINS_CLOCKOUT, true);
	portB->SetInput(VIAPORTPINS_ATNAOUT, true);

	// CA1 (ATN, opposite polarity to the 1541) idles high while ATN is
	// released; initialise it so the first assertion is a falling edge.
	via10.InputCA1(true);
}

void PiCMDHD::FindBaseLBA()
{
	static u8 buf[512];
	u32 i;

	baselba = INVALID_BASELBA;

	if (!disk[0].IsAttached())
	{
		return;
	}

	// look for the configuration block, every 128 LBAs starting from 2
	i = 2;
	scanSector = 0;
	scanTotal = imagesize;
	while (i < imagesize)
	{
		scanSector = i;
		if (disk[0].ReadSectorUncached(i, buf) != 0)
		{
			break;
		}
		// the configuration block signature lives in the second half
		if (!cmdhd_has_sig(&buf[256]))
		{
			baselba = i - 2;
			break;
		}
		i += 128;
	}
	scanTotal = 0;
	scanNeeded = false;

	DEBUG_LOG("CMDHD: findbaselba=%u\r\n", baselba);
}

bool PiCMDHD::Insert(const char* filename, bool readOnly)
{
	Eject();

	if (!disk[0].Attach(filename, readOnly))
	{
		return false;
	}

	imagesize = disk[0].SizeInSectors();
	scanNeeded = true;
	FindBaseLBA();
	disk[0].PreloadCache(preloadMB * 1024 * 1024, &scanSector, &scanTotal);

	// look to see if there are more files with the same base name, but
	// s<ID><LUN> extensions: s01, ..., s10, ..., s67 (VICE convention)
	int len = (int)strlen(filename);
	if (len > 4 && len < 250 &&
		(filename[len - 1] == 'd' || filename[len - 1] == 'D') &&
		(filename[len - 2] == 'h' || filename[len - 2] == 'H') &&
		(filename[len - 3] == 'd' || filename[len - 3] == 'D') &&
		filename[len - 4] == '.')
	{
		char testname[256];
		int id, lun;

		for (id = 0; id < 7; id++)
		{
			// skip the first disk as it has the DHD extension
			for (lun = (id == 0) ? 1 : 0; lun < 8; lun++)
			{
				snprintf(testname, sizeof(testname), "%.*s%c%d%d",
					len - 3, filename,
					(filename[len - 3] == 'D') ? 'S' : 's', id, lun);
				if (disk[(id << 3) | lun].Attach(testname, readOnly))
				{
					DEBUG_LOG("CMDHD: attached %s as SCSI ID %d LUN %d\r\n", testname, id, lun);
				}
			}
		}
	}

	// hand the images to the scsi module
	for (int i = 0; i < SCSI_MAX_DISKS; i++)
	{
		scsi.file[i] = disk[i].IsAttached() ? &disk[i] : 0;
	}

#if PICMD_EMMC_WAIT_DIAGNOSTICS
	// Exclude mount/preload. Include emulation and the final detach flush.
	EMMCResetWaitStats();
#endif
	return true;
}

// Where the drive's CPU actually is, written into the eject report.
//
// Eject() runs after the emulation loop has left, so the 6502 is frozen
// wherever it was when you pressed the exit button. After a wedge - the drive
// not returning from turbo code a utility uploaded with M-W/M-E, say - this
// records where it is stuck instead of leaving it to be guessed at.
//
// Memory is read through the drive's own map, so ROM reads as ROM. I/O space
// ($8000-$8FFF) is skipped: reads there have side effects, and a diagnostic
// that changes what it is measuring is worse than none.
void PiCMDHD::WriteDriveState(FIL* report)
{
	char line[128];
	UINT written;
	int n;

	#define DUMP_LINE(...) \
		do { \
			n = snprintf(line, sizeof(line), __VA_ARGS__); \
			if (n > 0 && (unsigned)n < sizeof(line)) \
				f_write(report, line, (UINT)n, &written); \
		} while (0)

	u16 PC; u8 SP, A, X, Y, P;
	m65c02.GetRegs(PC, SP, A, X, Y, P);

	// $0300-$07FF is the drive's RAM, $C000 up is its ROM. Anything else and
	// the CPU is somewhere it has no business being.
	const char* where =
		(PC >= 0x0300 && PC < 0x0800) ? "uploaded RAM code" :
		(PC >= 0xC000) ? "ROM (HDOS)" : "neither RAM nor ROM";

	DUMP_LINE("\r\nDRIVE CPU: PC=%04x A=%02x X=%02x Y=%02x SP=%02x P=%02x - %s\r\n",
		(unsigned)PC, (unsigned)A, (unsigned)X, (unsigned)Y,
		(unsigned)SP, (unsigned)P, where);

	// Two windows: what the CPU is executing, and HDOS's zero page.
	for (int region = 0; region < 2; ++region)
	{
		u16 from = region ? 0x0000 : (u16)((PC & 0xfff0) - 0x80);
		DUMP_LINE("\r\n%s ($%04x-$%04x):\r\n",
			region ? "Zero page" : "Memory around PC",
			(unsigned)from, (unsigned)(u16)(from + 0xff));
		for (u32 a = 0; a < 0x100; a += 16)
		{
			char row[96];
			int len = snprintf(row, sizeof(row), "%04x:", (unsigned)(u16)(from + a));
			for (u32 b = 0; b < 16 && len > 0 && (unsigned)len < sizeof(row); b++)
			{
				u16 ad = (u16)(from + a + b);
				u8 v = (ad >= 0x8000 && ad < 0x9000) ? 0 : Read(ad);
				len += snprintf(row + len, sizeof(row) - len, " %02x", (unsigned)v);
			}
			if (len > 0 && (unsigned)len < sizeof(row) - 2)
			{
				row[len++] = '\r'; row[len++] = '\n';
				f_write(report, row, (UINT)len, &written);
			}
		}
	}

	DUMP_LINE("\r\nVIA U9 (SCSI) regs 0-15:");
	for (u32 r = 0; r < 16; r++) DUMP_LINE(" %02x", (unsigned)via9.Peek(r));
	DUMP_LINE("\r\nVIA U10 (IEC) regs 0-15:");
	for (u32 r = 0; r < 16; r++) DUMP_LINE(" %02x", (unsigned)via10.Peek(r));
	DUMP_LINE("\r\nPPI U11 out %02x %02x %02x  in %02x %02x %02x  LEDs %02x\r\n",
		(unsigned)i8255a_o[0], (unsigned)i8255a_o[1], (unsigned)i8255a_o[2],
		(unsigned)i8255a_i[0], (unsigned)i8255a_i[1], (unsigned)i8255a_i[2],
		(unsigned)LEDs);

	DUMP_LINE("SCSI state %u target %u lun %u cmd %02x status %u seq %u\r\n",
		(unsigned)scsi.state, (unsigned)scsi.target, (unsigned)scsi.lun,
		(unsigned)scsi.command, (unsigned)scsi.status, (unsigned)scsi.seq);
	DUMP_LINE("SCSI req %u ack %u bsyo %u bsyi %u sel %u cd %u io %u msg %u atn %u rst %u\r\n",
		(unsigned)scsi.req, (unsigned)scsi.ack, (unsigned)scsi.bsyo,
		(unsigned)scsi.bsyi, (unsigned)scsi.sel, (unsigned)scsi.cd,
		(unsigned)scsi.io, (unsigned)scsi.msg, (unsigned)scsi.atn,
		(unsigned)scsi.rst);
	DUMP_LINE("SCSI address %u blocks %u cmd_buf %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\r\n",
		(unsigned)scsi.address, (unsigned)scsi.blocks,
		scsi.cmd_buf[0], scsi.cmd_buf[1], scsi.cmd_buf[2], scsi.cmd_buf[3],
		scsi.cmd_buf[4], scsi.cmd_buf[5], scsi.cmd_buf[6], scsi.cmd_buf[7],
		scsi.cmd_buf[8], scsi.cmd_buf[9]);

	#undef DUMP_LINE
}

void PiCMDHD::Eject()
{
	bool hadImage = disk[0].IsAttached();
	u32 lostBefore = ScsiImage::UnflushedSectors();
	u32 errorsBefore = ScsiImage::WriteErrorCount();
	for (int i = 0; i < SCSI_MAX_DISKS; i++)
	{
		disk[i].Detach();
		scsi.file[i] = 0;
	}
	// Written only after every image has finished its final flush/close.
	// Keep the latest eject result; a failing/unwritable card may also refuse
	// this file, so the in-memory write-error counter remains authoritative.
	if (hadImage && ejectLog)
	{
#if PICMD_EMMC_WAIT_DIAGNOSTICS
		// Snapshot before opening the report: its own writes must not count.
		EMMCWaitStats waits = EMMCGetWaitStats();
#endif
		FIL report;
		if (f_open(&report, "PICMD-EJECT.LOG", FA_CREATE_ALWAYS | FA_WRITE) == FR_OK)
		{
			char line[128];
			int n = snprintf(line, sizeof(line),
				"UNFLUSHED SECTORS AT DETACH: %u\r\nWRITE ERRORS DURING DETACH: %u\r\n",
				ScsiImage::UnflushedSectors() - lostBefore,
				ScsiImage::WriteErrorCount() - errorsBefore);
			UINT written;
			if (n > 0 && (unsigned)n < sizeof(line))
				f_write(&report, line, (UINT)n, &written);
			// Fast serial needs SRQ both ways. in=0 after a session that used
			// the drive means nothing ever moved SRQ at the Pi - on a
			// Pi1541io usually the optional R13/R14/R15/Q5 channel not being
			// fitted. See IEC_Bus::GetSRQInEdges.
			n = snprintf(line, sizeof(line),
				"SRQ EDGES: in=%u out=%u\r\n",
				IEC_Bus::GetSRQInEdges(), IEC_Bus::GetSRQOutEdges());
			if (n > 0 && (unsigned)n < sizeof(line))
				f_write(&report, line, (UINT)n, &written);
#if PICMD_EMMC_WAIT_DIAGNOSTICS
			n = snprintf(line, sizeof(line),
				"EMMC fast=%u calls=%llu total_us=%llu max_us=%u timeouts=%u\r\n",
				(unsigned)PICMD_EMMC_FAST_POLL, (unsigned long long)waits.calls,
				(unsigned long long)waits.totalMicros, waits.maxMicros, waits.timeouts);
			if (n > 0 && (unsigned)n < sizeof(line))
				f_write(&report, line, (UINT)n, &written);
#endif
#if PICMD_LOOP_DIAGNOSTICS
			for (unsigned phase = 0; phase != 2; ++phase) {
				const LoopTimingBucket& b = cmdLoopTiming.bucket[phase];
				n = snprintf(line, sizeof(line),
					"LOOP house=%u loops=%llu over_1us=%llu max_us=%u pc=%04x\r\n",
					phase, (unsigned long long)b.loops, (unsigned long long)b.overruns,
					(unsigned)b.maxUs, (unsigned)b.maxPC);
				if (n > 0 && (unsigned)n < sizeof(line)) f_write(&report, line, (UINT)n, &written);
				n = snprintf(line, sizeof(line),
					"SENDER_V2 house=%u loops=%llu over_1us=%llu max_us=%u pc=%04x\r\n",
					phase, (unsigned long long)b.geosLoops, (unsigned long long)b.geosOverruns,
					(unsigned)b.geosMaxUs, (unsigned)b.geosMaxPC);
				if (n > 0 && (unsigned)n < sizeof(line)) f_write(&report, line, (UINT)n, &written);
			}
#endif
			WriteDriveState(&report);
			f_close(&report);
		}
	}
	imagesize = 0;
	baselba = INVALID_BASELBA;
	scanNeeded = true;
}

///////////////////////////////////////////////////////////////////////////////
// Memory map (see VICE cmdhd.c cmdhd_read/cmdhd_store)
///////////////////////////////////////////////////////////////////////////////

u8 PiCMDHD::Read(u16 address)
{
	u8 value;
	u8 reg;

	// Decode bits 15-12
	switch ((address >> 12) & 15)
	{
	case 0x0:
	case 0x1:
	case 0x2:
	case 0x3:
		return ram[address];
	case 0x4:
	case 0x5:
	case 0x6:
	case 0x7:
		// Since the ROM wants to read/write the RAM at 0xC000-0xFFFF,
		// when PC1 = 0, RAM from 0xC000-0xFFFF maps to 0x4000-0x7FFF
		if (i8255a_o[2] & 2)
		{
			return ram[(address & 0x3fff) | 0x4000];
		}
		else
		{
			return ram[(address & 0x3fff) | 0xC000];
		}
	case 0x8:
		// Decode bits 11-8
		switch ((address >> 8) & 15)
		{
		case 0x0: // 0x80xx U10
		case 0x1: // 0x81xx U10
			reg = address & 15;
#if PICMD_PORT_READ_SAMPLE
			if (reg == VIA_REG_ORB)
				IEC_Bus::ReadBusInputsCMDHD();
#elif !PICMD_SECOND_SAMPLE
			if (reg == VIA_REG_ORB)
				IEC_Bus::SampleIECInsNow();
#endif
			return via10.Read(reg);
		case 0x4: // 0x84xx U9
		case 0x5: // 0x85xx U9
			reg = address & 15;
			if (reg == VIA_REG_ORA || reg == VIA_REG_ORA_NH)
			{
				// Reading the SCSI data bus; PRA accesses generate ACK.
				via9.GetPortA()->SetInput(scsi_get_bus(&scsi));
				value = via9.Read(reg);
				if (scsi.state != SCSI_STATE_BUSFREE && reg == VIA_REG_ORA)
				{
					scsi_process_ack(&scsi);
				}
				else
				{
					scsi_process_noack(&scsi);
				}
				return value;
			}
			else if (reg == VIA_REG_ORB)
			{
				// Build the status byte presented by U13.
				u8 temp, state;

				if ((via9.GetFCR() & 0xf0) == 0xf0)
				{
					temp = scsi.sel & scsi.bsyo;
				}
				else
				{
					temp = (!scsi.sel) & scsi.bsyo;
				}

				// mask scsi state to cmd specific pld value
				switch (scsi.state)
				{
					case SCSI_STATE_DATAOUT:
						state = CMD_STATE_DATAOUT;
						break;
					case SCSI_STATE_DATAIN:
						state = CMD_STATE_DATAIN;
						break;
					case SCSI_STATE_COMMAND:
						state = CMD_STATE_COMMAND;
						break;
					case SCSI_STATE_STATUS:
						state = CMD_STATE_STATUS;
						break;
					case SCSI_STATE_MESSAGEOUT:
						state = CMD_STATE_MESSAGEOUT;
						break;
					case SCSI_STATE_MESSAGEIN:
						state = CMD_STATE_MESSAGEIN;
						break;
					default:
						state = CMD_STATE_STATUS;
				}

				via9.GetPortB()->SetInput((u8)((scsi.req << 7) | (scsi.ack << 6) | (temp << 5) |
					(scsi.sel << 4) | (scsi_dir << 3) | (state & 7)));
				value = via9.Read(reg);
				scsi_process_noack(&scsi);
				return value;
			}
			return via9.Read(reg);
		case 0x8: // 0x88xx U11
		case 0x9: // 0x89xx U11
			return i8255a_read(&i8255a, address & 3);
		case 0xc: // 0x8cxx RTC
		case 0xd: // 0x8dxx RTC
			return rtc.Read(address & 15);
		default:
			return ram[address];
		}
	case 0x9:
	case 0xa:
	case 0xb:
		return ram[address];
	case 0xc:
	case 0xd:
	case 0xe:
	case 0xf:
	default:
		// ROM is enabled when PC0 is 1, else RAM
		if (i8255a_o[2] & 1)
		{
			return rom[address & 0x3fff];
		}
		else
		{
			return ram[address];
		}
	}
	return 0xff;
}

void PiCMDHD::Write(u16 address, u8 value)
{
	u8 reg;

	// Decode bits 15-12
	switch ((address >> 12) & 15)
	{
	case 0x0:
	case 0x1:
	case 0x2:
	case 0x3:
		ram[address] = value;
		break;
	case 0x4:
	case 0x5:
	case 0x6:
	case 0x7:
		// Since the ROM wants to read/write the RAM at 0xC000-0xFFFF,
		// when PC1 = 0, RAM from 0xC000-0xFFFF maps to 0x4000-0x7FFF
		if (i8255a_o[2] & 2)
		{
			ram[(address & 0x3fff) | 0x4000] = value;
		}
		else
		{
			ram[(address & 0x3fff) | 0xC000] = value;
		}
		break;
	case 0x8:
		// Since the kernel is loaded into RAM from the HD on startup, if
		// U20 bit 5 = 0 then the memory (not IO) above 0x8000 is protected
		// from being written to
		switch ((address >> 8) & 15)
		{
		case 0x0: // 0x80xx U10
		case 0x1: // 0x81xx U10
			if ((address & 15) == VIA_REG_SR)
			{
				// A byte to send by fast serial; see Update. Bit 7 goes on
				// DATA straight away, the SR write restarts the shift clock
				// high, and SRQ follows it from now on.
				txByte = value;
				txBit = 0;
				txDelay = 0;
				txArmed = true;
				txClockStarted = false;
				txLastClock = true;
			}
			via10.Write(address & 15, value);
			break;
		case 0x4: // 0x84xx U9
		case 0x5: // 0x85xx U9
			reg = address & 15;
			via9.Write(reg, value);
			// PRA accesses generate the SCSI ACK handshake.
			// (The data bus itself is updated in the port A callback.)
			if (reg == VIA_REG_ORA)
			{
				if (scsi.state != SCSI_STATE_BUSFREE)
				{
					scsi_process_ack(&scsi);
				}
				else
				{
					scsi_process_noack(&scsi);
				}
			}
			break;
		case 0x8: // 0x88xx U11
		case 0x9: // 0x89xx U11
			i8255a_store(&i8255a, address & 3, value);
			break;
		case 0xc: // 0x8cxx RTC
		case 0xd: // 0x8dxx RTC
			rtc.Write(address & 15, value);
			break;
		case 0xf: // 0x8fxx U20
			// Although page 0x8F is RAM, all writes also go to U20.
			// The OS often reads from 0x8f00 to get past values to OR/AND them.
			LEDs = value;
			ram[(address & 255) | 0x8f00] = value;
			break;
		case 0xe: // 0x8exx unprotected RAM
			ram[(address & 255) | 0x8e00] = value;
			break;
		default:
			// Everything else writes to RAM if the write switch is on
			if (LEDs & 32)
			{
				ram[address] = value;
			}
			break;
		}
		break;
	case 0x9:
	case 0xa:
	case 0xb:
	case 0xc:
	case 0xd:
	case 0xe:
	case 0xf:
		if (LEDs & 32)
		{
			ram[address] = value;
		}
		break;
	}
}

///////////////////////////////////////////////////////////////////////////////
// Per cycle update
///////////////////////////////////////////////////////////////////////////////

void PiCMDHD::Update()
{
	via9.Execute();
	via10.Execute();

	// Track whether the drive is running code it was sent with M-W/M-E - the
	// GEOS and Wheels turbo routines - rather than HDOS in ROM. GetPC() can
	// show an operand or an I/O address part way through an instruction, so
	// only the drive's RAM ($0300-$07FF) and its ROM ($C000+) are taken as a
	// change; anything between is ignored rather than guessed at.
	{
		u16 pc = m65c02.GetPC();
		if (pc >= 0x0300 && pc < 0x0800)
			runningRamCode = true;
		else if (pc >= 0xC000)
			runningRamCode = false;
	}

	// Wire-OR the two VIA IRQ outputs onto the CPU IRQ line.
	if (via9IRQ.IsAsserted() || via10IRQ.IsAsserted())
		m65c02.IRQ.Assert();
	else
		m65c02.IRQ.Release();

	// Fast serial via U10's shift register. PB5 sets the buffer direction.
	if (fastSerialDirection == FAST_SERIAL_DIR_OUT)
	{
		// CB1 (the shift clock) goes to SRQ, the bits to DATA.
		//
		// Worked out on a real C128 by reading a known directory back with
		// GET#, which showed exactly where the C128 takes each bit:
		//  - SRQ follows CB1: low while CB1 is low, released while it is
		//    high, and released while no byte is being sent. A stray edge
		//    ahead of a byte is taken as its first bit, so SRQ only follows
		//    the clock once that byte has been written to the SR (between
		//    bytes HDOS reads the SR in shift-in mode, which restarts the
		//    VIA's bit count, and then selects T2 shift-out - so the clock
		//    can start running on the old SR contents before the new byte is
		//    written).
		//  - The C128 takes DATA on SRQ's rising edge. DATA changing on that
		//    edge raced (mostly (byte << 1) | bit 0); DATA changing just after
		//    the falling edge - the 6522's own CB2 timing, one cycle after
		//    the fall - came in one bit late. So each bit goes on DATA a
		//    quarter of a period after the falling edge, clear of both, and
		//    bit 7 as soon as the byte is written.
		// txByte/txBit follow the VIA's shift register for that reason
		// instead of using CB2 directly.
		const u8 TX_DELAY = 3;	// 2MHz cycles after the fall; HDOS's T2 = 5 gives a 14 cycle period
		bool clock = via10.GetShiftClockOut();
		if (txLastClock && !clock)
		{
			if (txClockStarted)		// the first fall comes before bit 7 is due
				txDelay = TX_DELAY;
			txClockStarted = true;
		}
		txLastClock = clock;
		if (txDelay && --txDelay == 0 && txBit < 7)
			txBit++;

		bool bit = ((txByte << txBit) & 0x80) != 0;
		IEC_Bus::SetFastSerialData(!bit);				// true = pull DATA low
		IEC_Bus::SetFastSerialSRQ(txArmed && !clock);	// true = pull SRQ low
	}
	else
	{
		// DATA is sent to CB2, SRQ is sent to CB1, both as they are on the
		// bus. GetPI_Data() and GetPI_SRQ() are true when the line is low.
		//
		// CB1 used to be given GetPI_SRQ() as it stands, i.e. the inverted
		// clock, and the VIA shifted in on CB1's falling edge; the two
		// mistakes cancelled out. With the shift edge corrected to the data
		// sheet's rising edge the inverted clock made the VIA sample DATA
		// exactly where the C128's CIA changes it (bit-level diagnostics on
		// real hardware: DATA pin 55 read as 54, 33 as 3b).
		via10.InputCB2Level(!IEC_Bus::GetPI_Data());
		via10.InputCB1Level(!IEC_Bus::GetPI_SRQ());
	}

}

void PiCMDHD::SlowTick(u32 emulatedCycles)
{
	rtc.Tick();
	if (virtualButtonCountdown)
	{
		if (virtualButtonCountdown > emulatedCycles)
			virtualButtonCountdown -= emulatedCycles;
		else
		{
			virtualButtonCountdown = 0;
			virtualButtonMask = 0;
			UpdateButtonInputs();
		}
	}
}
