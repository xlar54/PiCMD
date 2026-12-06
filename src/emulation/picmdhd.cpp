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
#if defined (__CIRCLE__)
using namespace CMD;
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
#define VIA_REG_ORA_NH 15
#define VIA_REG_SR     10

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
#if defined (DEBUG_FAST_SERIAL)		
		hd->diagDirIn++;
#endif		
		IEC_Bus::EndFastSerialOut();
	}
	else if (oldDirection == FAST_SERIAL_DIR_IN && hd->fastSerialDirection == FAST_SERIAL_DIR_OUT)
	{
		hd->txClockStarted = false;
		hd->txLastClock = hd->via10.GetShiftClockOut();
#if defined (DEBUG_FAST_SERIAL)		
		hd->diagDirOut++;
#endif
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

void PiCMDHD::ResetFastSerialOut()
{
	txByte = 0xff;
	txBit = 0;
	txDelay = 0;
	txArmed = false;
	txLastClock = true;		// the shift clock idles high
	txClockStarted = false;
}

#if defined (DEBUG_FAST_SERIAL)
///////////////////////////////////////////////////////////////////////////////
// Diagnostics
///////////////////////////////////////////////////////////////////////////////

void PiCMDHD::DiagReset()
{
	diagEventPos = 0;
	diagCycles = 0;
	diagTracePos = 0;
	diagPrevPC = 0;
	diagLastAtn = false;
	diagInRam = false;
	diagOrbWrites = 0;
	diagLastOrbRead = 0xff;
	diagDirOut = 0;
	diagDirIn = 0;
	diagHalfTicks = 0;
	diagLoops = 0;
	diagOverruns = 0;
	diagSpinPerUs = 0;
	diagPollPerUs = 0;
	diagSpinNs = 0;
	diagBaseNs = 0;
	diagTimingFix = 0;
	diagCatchups = 0;
	memset(diagAcr, 0, sizeof(diagAcr));
	memset(diagSrReads, 0, sizeof(diagSrReads));
	memset(diagSrWrites, 0, sizeof(diagSrWrites));
}

void PiCMDHD::DiagLog(u8 type, u8 a, u8 b, u32 x)
{
	DiagEntry& e = diagEvents[diagEventPos++ & (DIAG_EVENTS - 1)];
	e.type = type;
	e.a = a;
	e.b = b;
	e.t = diagCycles;
	e.x = x;
}

bool PiCMDHD::DiagWrite(const char* filename)
{
	static char text[262144];
	int n = 0;
	u32 i;

	#define APPEND(...) \
		do { if (n < (int)sizeof(text)) n += snprintf(text + n, sizeof(text) - n, __VA_ARGS__); } while (0)

	APPEND("Pi-CMD diagnostics (pottendo build)\r\n\r\n");
	APPEND("mode  ACR-writes  SR-reads  SR-writes\r\n");
	for (i = 0; i < 8; i++)
		APPEND("%4u  %10u  %8u  %9u\r\n", (unsigned)i, (unsigned)diagAcr[i],
			(unsigned)diagSrReads[i], (unsigned)diagSrWrites[i]);
	APPEND("PB5 IN->OUT %u  OUT->IN %u\r\n", (unsigned)diagDirOut, (unsigned)diagDirIn);
	APPEND("Half-cycle pacing: %s\r\n", diagHalfTicks ? "ON" : "off");
	APPEND("Loops %u, overruns (>1us) %u\r\n", (unsigned)diagLoops, (unsigned)diagOverruns);
	APPEND("Calibration: %u spin iterations/us, %u timer polls/us\r\n",
		(unsigned)diagSpinPerUs, (unsigned)diagPollPerUs);
	APPEND("Loop work without wait ~%u ns, wait before cycle 2 %u ns (last window)\r\n",
		(unsigned)diagBaseNs, (unsigned)diagSpinNs);
	APPEND("Timing fix: %s, short overruns caught up: %u\r\n",
		diagTimingFix ? "ON" : "off", (unsigned)diagCatchups);

	APPEND("\r\nEvents, oldest first (time in us; R/W fast serial byte (m = shift mode), A+/A- ATN,\r\n"
		"STALL emulation stopped, CODE drive runs uploaded code at PC, HDOS back in ROM after n port B writes):\r\n");
	u32 count = diagEventPos < DIAG_EVENTS ? diagEventPos : DIAG_EVENTS;
	u32 start = diagEventPos - count;
	for (i = 0; i < count; i++)
	{
		const DiagEntry& e = diagEvents[(start + i) & (DIAG_EVENTS - 1)];
		unsigned us = (unsigned)(e.t / 2);
		char c = (e.a >= 0x20 && e.a < 0x7f) ? (char)e.a : '.';
		switch (e.type)
		{
		case 1: APPEND("%10u R %02x %c m%u\r\n", us, (unsigned)e.a, c, (unsigned)e.b); break;
		case 2: APPEND("%10u W %02x %c m%u\r\n", us, (unsigned)e.a, c, (unsigned)e.b); break;
		case 3: APPEND("%10u A+\r\n", us); break;
		case 4: APPEND("%10u A-\r\n", us); break;
		case 5: APPEND("%10u STALL %u us\r\n", us, (unsigned)e.x); break;
		case 6: APPEND("%10u CODE $%04x\r\n", us, (unsigned)e.x); break;
		case 7: APPEND("%10u HDOS (%u port B writes)\r\n", us, (unsigned)e.x); break;
		// port B as seen by uploaded code; t in 2MHz cycles for precision.
		// bits: 0 DATA in, 1 DATA out, 2 CLK in, 3 CLK out, 4 ATNA, 7 ATN in
		case 8: APPEND("%10u   rd %02x  @%04x  cyc %u\r\n", us, (unsigned)e.a, (unsigned)e.x, (unsigned)e.t); break;
		case 9: APPEND("%10u   WR %02x  @%04x  cyc %u\r\n", us, (unsigned)e.a, (unsigned)e.x, (unsigned)e.t); break;
		}
	}

	u16 PC; u8 SP, A, X, Y, P;
	m65c02.GetRegs(PC, SP, A, X, Y, P);
	APPEND("\r\nDrive CPU at exit: PC=%04x A=%02x X=%02x Y=%02x SP=%02x P=%02x\r\n",
		(unsigned)PC, (unsigned)A, (unsigned)X, (unsigned)Y, (unsigned)SP, (unsigned)P);
	APPEND("\r\nPC jump targets, oldest first:\r\n");
	count = diagTracePos < DIAG_TRACE ? diagTracePos : DIAG_TRACE;
	start = diagTracePos - count;
	for (i = 0; i < count; i++)
		APPEND("%04x%s", (unsigned)diagTrace[(start + i) & (DIAG_TRACE - 1)], ((i & 15) == 15) ? "\r\n" : " ");

	// Where the CPU is stuck: the code around PC (read through the drive's
	// own memory map, so ROM shows as ROM), the VIAs and the SCSI bus.
	{
		u16 from = (u16)((PC & 0xfff0) - 0x80);
		APPEND("\r\n\r\nMemory around PC ($%04x-$%04x):\r\n", (unsigned)from, (unsigned)(u16)(from + 0xff));
		for (u32 a = 0; a < 0x100; a += 16)
		{
			APPEND("%04x:", (unsigned)(u16)(from + a));
			for (u32 b = 0; b < 16; b++)
			{
				u16 ad = (u16)(from + a + b);
				// don't touch I/O ($8000-$8FFF) - reads there have side effects
				u8 v = (ad >= 0x8000 && ad < 0x9000) ? 0 : Read(ad);
				APPEND(" %02x", (unsigned)v);
			}
			APPEND("\r\n");
		}
		APPEND("\r\nVIA U9 (SCSI)  regs 0-15:");
		for (u32 r = 0; r < 16; r++) APPEND(" %02x", (unsigned)via9.Peek(r));
		APPEND("\r\nVIA U10 (IEC)  regs 0-15:");
		for (u32 r = 0; r < 16; r++) APPEND(" %02x", (unsigned)via10.Peek(r));
		APPEND("\r\nPPI U11 out %02x %02x %02x  in %02x %02x %02x   LEDs %02x\r\n",
			(unsigned)i8255a_o[0], (unsigned)i8255a_o[1], (unsigned)i8255a_o[2],
			(unsigned)i8255a_i[0], (unsigned)i8255a_i[1], (unsigned)i8255a_i[2], (unsigned)LEDs);
		APPEND("SCSI state %u target %u lun %u cmd %02x status %u req %u ack %u bsyo %u bsyi %u sel %u cd %u io %u msg %u atn %u rst %u\r\n",
			(unsigned)scsi.state, (unsigned)scsi.target, (unsigned)scsi.lun, (unsigned)scsi.command,
			(unsigned)scsi.status, (unsigned)scsi.req, (unsigned)scsi.ack, (unsigned)scsi.bsyo,
			(unsigned)scsi.bsyi, (unsigned)scsi.sel, (unsigned)scsi.cd, (unsigned)scsi.io,
			(unsigned)scsi.msg, (unsigned)scsi.atn, (unsigned)scsi.rst);
		APPEND("SCSI address %u blocks %u seq %u cmd_buf %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\r\n",
			(unsigned)scsi.address, (unsigned)scsi.blocks, (unsigned)scsi.seq,
			scsi.cmd_buf[0], scsi.cmd_buf[1], scsi.cmd_buf[2], scsi.cmd_buf[3], scsi.cmd_buf[4],
			scsi.cmd_buf[5], scsi.cmd_buf[6], scsi.cmd_buf[7], scsi.cmd_buf[8], scsi.cmd_buf[9]);
	}

	// GEOS' format command jumped to $0C7C - show that page too
	APPEND("\r\nDrive RAM $0C00-$0CFF:\r\n");
	for (u32 a = 0x0c00; a < 0x0d00; a += 16)
	{
		APPEND("%04x:", (unsigned)a);
		for (u32 b = 0; b < 16; b++)
			APPEND(" %02x", (unsigned)ram[a + b]);
		APPEND("\r\n");
	}

	APPEND("\r\n\r\nDrive RAM $0000-$08FF:\r\n");
	for (u32 a = 0; a < 0x0900; a += 16)
	{
		APPEND("%04x:", (unsigned)a);
		for (u32 b = 0; b < 16; b++)
			APPEND(" %02x", (unsigned)ram[a + b]);
		APPEND("\r\n");
	}
	#undef APPEND

	if (n > (int)sizeof(text) - 1)
		n = (int)sizeof(text) - 1;

	FIL fp;
	UINT written = 0;
	if (f_open(&fp, filename, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
		return false;
	FRESULT res = f_write(&fp, text, (UINT)n, &written);
	f_close(&fp);
	return res == FR_OK && written == (UINT)n;
}
#endif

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
#if defined (__CIRCLE__)
// specific interface to enable Pi1541 distinguish IEC_Bus classes (for now)
bool PiCMDHD::GetPI_Atn(void) { return IEC_Bus::GetPI_Atn(); }
bool PiCMDHD::GetPI_Data(void) { return IEC_Bus::GetPI_Data(); }
bool PiCMDHD::GetPI_Clock(void) { return IEC_Bus::GetPI_Clock(); }
bool PiCMDHD::GetPI_SRQ(void) { return IEC_Bus::GetPI_SRQ(); }
#endif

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

	return true;
}

void PiCMDHD::Eject()
{
	for (int i = 0; i < SCSI_MAX_DISKS; i++)
	{
		disk[i].Detach();
		scsi.file[i] = 0;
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
			if (reg == VIA_REG_ORB)
			{
				IEC_Bus::SampleIECInsNow();	// event-driven DATA/CLOCK sample, see iec_bus.h
#if defined (DEBUG_FAST_SERIAL)				
				if (diagInRam)
				{
					// diagnostics: what uploaded turbo code reads on port B,
					// logged when it changes (polling loops would flood it)
					value = via10.Read(reg);
					if (value != diagLastOrbRead)
					{
						diagLastOrbRead = value;
						DiagLog(8, value, 0, m65c02.GetPC());
					}
					return value;
				}
#endif				
			}
			if (reg == VIA_REG_SR)
			{
				u8 mode = via10.GetShiftMode();
				value = via10.Read(reg);
#if defined (DEBUG_FAST_SERIAL)				
				diagSrReads[mode]++;
				DiagLog(1, value, mode, 0);
#endif				
				return value;
			}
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
			reg = address & 15;
			if (reg == VIA_REG_SR)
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
#if defined (DEBUG_FAST_SERIAL)				
				diagSrWrites[via10.GetShiftMode()]++;
				DiagLog(2, value, via10.GetShiftMode(), 0);
#endif				
			}
#if defined (DEBUG_FAST_SERIAL)			
			else if (reg == 11)		// ACR
				diagAcr[(value >> 2) & 7]++;
			else if (reg == VIA_REG_ORB && diagInRam)
			{
				diagOrbWrites++;
				DiagLog(9, value, 0, m65c02.GetPC());
			}
#endif			
			via10.Write(reg, value);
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
		via10.InputCB2(!IEC_Bus::GetPI_Data());
		via10.InputCB1(!IEC_Bus::GetPI_SRQ());
	}

#if defined (DEBUG_FAST_SERIAL)
	// Diagnostics: drive CPU jumps, uploaded code (M-W/M-E, e.g. GEOS and
	// Wheels turbo routines in drive RAM) starting and ending, and ATN.
	diagCycles++;
	{
		u16 pc = m65c02.GetPC();
		if (pc != diagPrevPC && pc != (u16)(diagPrevPC + 1) && pc != (u16)(diagPrevPC + 2) && pc != (u16)(diagPrevPC + 3))
			diagTrace[diagTracePos++ & (DIAG_TRACE - 1)] = pc;
		diagPrevPC = pc;

		// GetPC() can show an operand or I/O address part way through an
		// instruction, so only RAM code ($0300-$07FF) or ROM ($C000+) count
		// as a change of where the drive is running.
		bool inRam = diagInRam;
		if (pc >= 0x0300 && pc < 0x0800)
			inRam = true;
		else if (pc >= 0xC000)
			inRam = false;
		if (inRam != diagInRam)
		{
			diagInRam = inRam;
			if (inRam)
			{
				diagOrbWrites = 0;
				DiagLog(6, 0, 0, pc);
			}
			else
				DiagLog(7, 0, 0, diagOrbWrites);
		}

		bool atn = IEC_Bus::GetPI_Atn();
		if (atn != diagLastAtn)
		{
			diagLastAtn = atn;
			DiagLog(atn ? 3 : 4, 0, 0, 0);
		}
	}
#endif

	// Installation mode holds SWAP8+SWAP9 virtually for a while after reset.
	if (virtualButtonCountdown)
	{
		if (--virtualButtonCountdown == 0)
		{
			virtualButtonMask = 0;
			UpdateButtonInputs();
		}
	}
}
