// Pi1541 - A Commodore 1541 disk drive emulator
// Copyright(C) 2018 Stephen White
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

#include "defs.h"
#include <string.h>
#include <strings.h>
#include "types.h"
#include "timer.h"
#include "stb_image.h"
extern "C"
{
#include "rpi-aux.h"
#include "rpi-i2c.h"
#include "rpi-gpio.h"
#include "startup.h"
#include "cache.h"
#include "rpi-mailbox-interface.h"
#include "interrupt.h"
#include <uspi.h>
#include "rpi-mailbox.h"
}
#include "inputmappings.h"
#include "options.h"
#include "iec_bus.h"
#include "diskio.h"
#include "emmc.h"
#include "picmdhd.h"
#include "looptiming.h"
#if PICMD_LOOP_DIAGNOSTICS && !defined(RPI3)
#error PICMD_LOOP_DIAGNOSTICS currently supports the Pi 3 timer path only
#endif
#include "scsi.h"
#include "screen.h"
#include "filebrowser.h"
#include "screenlcd.h"
#include "spinlock.h"

#include "logo.h"
#include "ssd_logo.h"

unsigned versionMajor = 1;
unsigned versionMinor = 24;

#define COLOUR_BLACK RGBA(0, 0, 0, 0xff)
#define COLOUR_WHITE RGBA(0xff, 0xff, 0xff, 0xff)
#define COLOUR_RED RGBA(0xff, 0, 0, 0xff)
#define COLOUR_GREEN RGBA(0, 0xff, 0, 0xff)
#define COLOUR_CYAN RGBA(0, 0xff, 0xff, 0xff)
#define COLOUR_MAGENTA RGBA(0xff, 0, 0xff, 0xff)
#define COLOUR_YELLOW RGBA(0xff, 0xff, 0x00, 0xff)

enum EmulatingMode
{
	IEC_COMMANDS,
	EMULATING_CMDHD
};

volatile EmulatingMode emulating;

typedef void(*func_ptr)();

const long int tempBufferSize = 1024;
char tempBuffer[tempBufferSize];
// Filename the CMD HD boot ROM was loaded from, shown by the browser next to
// the device number. The ROM itself lives in PiCMDHD.
char cmdhdRomName[256] = { 0 };

const long int CBMFont_size = 4096;
unsigned char CBMFontData[4096];
unsigned char* CBMFont = 0;

#define LCD_LOGO_MAX_SIZE 1024
u8 LcdLogoFile[LCD_LOGO_MAX_SIZE];

u8 s_u8Memory[0xc000];

int numberOfUSBMassStorageDevices = 0;
PiCMDHD piCMDHD;
CEMMCDevice	m_EMMC;
Screen screen;
ScreenLCD* screenLCD = 0;
Options options;
const char* fileBrowserSelectedName;
InputMappings* inputMappings;
#if not defined(EXPERIMENTALZERO)
Keyboard* keyboard;
#endif
bool USBKeyboardDetected = false;
//bool resetWhileEmulating = false;
u16 pc;
#if defined(RPI2)
u32 clockCycles1MHz;
#endif

#if not defined(EXPERIMENTALZERO)
SpinLock core0RefreshingScreen;
#endif
unsigned int screenWidth = 1024;
unsigned int screenHeight = 768;

const char* termainalTextRed = "\E[31m";
const char* termainalTextNormal = "\E[0m";

// Hooks required for USPi library
extern "C"
{
	void LogWrite(const char *pSource, unsigned Severity, const char *pMessage, ...)
	{
		va_list args;
		va_start(args, pMessage);
		vprintf(pMessage, args);
		va_end(args);
	}

	int GetMACAddress(unsigned char Buffer[6])
	{
		rpi_mailbox_property_t* mp;

		RPI_PropertyInit();
		RPI_PropertyAddTag(TAG_GET_BOARD_MAC_ADDRESS);
		RPI_PropertyProcess();

		if ((mp = RPI_PropertyGet(TAG_GET_BOARD_MAC_ADDRESS)))
		{
			for (int i = 0; i < 6; ++i)
			{
				Buffer[i] = mp->data.buffer_8[i];
			}
			return 1;
		}

		return 0;
	}

	int SetPowerStateOn(unsigned id)
	{
		volatile u32* mailbox;
		u32 result;

		mailbox = (u32*)(PERIPHERAL_BASE | 0xB880);
		while (mailbox[6] & 0x80000000);
		mailbox[8] = 0x80;
		do {
			while (mailbox[6] & 0x40000000);
		} while (((result = mailbox[0]) & 0xf) != 0);
		return result == 0x80;
	}

	int GetTemperature(unsigned& value)
	{
		rpi_mailbox_property_t* mp;

		RPI_PropertyInit();
		RPI_PropertyAddTag(TAG_GET_TEMPERATURE);
		RPI_PropertyProcess();

		value = 0;
		if ((mp = RPI_PropertyGet(TAG_GET_TEMPERATURE)))
		{
			value = mp->data.buffer_32[1];
			return 1;
		}

		return 0;
	}

	void usDelay(unsigned nMicroSeconds)
	{
		unsigned before;
		unsigned after;
		for (u32 count = 0; count < nMicroSeconds; ++count)
		{
			before = read32(ARM_SYSTIMER_CLO);
			do
			{
				after = read32(ARM_SYSTIMER_CLO);
			} while (after == before);
		}
	}

	void MsDelay(unsigned nMilliSeconds)
	{
		usDelay(nMilliSeconds * 1000);
	}

	unsigned StartKernelTimer(unsigned nHzDelay, TKernelTimerHandler* pHandler, void* pParam, void* pContext)
	{
		return TimerStartKernelTimer(nHzDelay, pHandler, pParam, pContext);
	}

	void CancelKernelTimer(unsigned hTimer)
	{
		TimerCancelKernelTimer(hTimer);
	}

	typedef void TInterruptHandler(void* pParam);

	// USPi uses USB IRQ 9
	void ConnectInterrupt(unsigned nIRQ, TInterruptHandler* pHandler, void *pParam)
	{
		InterruptSystemConnectIRQ(nIRQ, pHandler, pParam);
	}
}

// Hooks for FatFs
//
// Timestamps for files the Pi writes come from the drive's own emulated RTC,
// so a disk image and the eject report carry the same time the drive is
// showing. Returning 0, as this used to, gave everything the FAT epoch - which
// is why every file the emulator had ever written was dated 1980.
//
// The RTC free runs from the system timer and is set by the computer with the
// T-W commands; PICMD-RTC.TXT then carries it across a power cycle. Until it
// has been set once it reads the default date, which is no worse than before.
//
// Read without a lock: the emulation core can be part way through a Tick()
// here. The worst case is one file stamped a second out, which is not worth
// stalling the 1MHz loop for.
DWORD get_fattime()
{
	u8 s, m, h, d, mo, y, wd;
	piCMDHD.rtc.GetDateTime(s, m, h, d, mo, y, wd);

	// The RTC keeps two digits. FAT counts from 1980 and cannot go below it,
	// so 80-99 is the 1900s and 00-79 the 2000s, giving 1980-2079.
	unsigned year = (y >= 80) ? (1900u + y) : (2000u + y);
	if (year < 1980) year = 1980;

	// Each FAT field is a fixed width and the register writes do not bound
	// every one of them - the day's tens digit takes two bits, so a guest can
	// leave it reading 39. Shifted into place that runs out of the 5 bit day
	// field and corrupts the month beside it, so clamp before packing rather
	// than trust the clock.
	if (mo < 1 || mo > 12) mo = 1;
	if (d < 1 || d > 31) d = 1;
	if (h > 23) h = 0;
	if (m > 59) m = 0;
	if (s > 59) s = 0;

	return ((DWORD)(year - 1980) << 25)
		| ((DWORD)mo << 21)
		| ((DWORD)d << 16)
		| ((DWORD)h << 11)
		| ((DWORD)m << 5)
		| ((DWORD)(s >> 1));
}

// The Pi has no battery backed clock, so the emulated RTC restarts at its
// default date every power up unless the last known time is kept somewhere.
// This is not accurate time - it is the time the drive was last used, which
// for file timestamps beats 2026-01-01, and is roughly what a CMD HD with a
// tired battery does.
//
// Plain text on purpose: it is small, it can be read or corrected with any
// editor, and a file that does not parse is ignored rather than trusted.
#define RTC_SAVE_PATH "/PICMD-RTC.TXT"

static void SaveRtcTime()
{
	u8 s, m, h, d, mo, y, wd;
	piCMDHD.rtc.GetDateTime(s, m, h, d, mo, y, wd);

	char text[64];
	int n = snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u %u\r\n",
		(unsigned)((y >= 80) ? 1900 + y : 2000 + y), (unsigned)mo, (unsigned)d,
		(unsigned)h, (unsigned)m, (unsigned)s, (unsigned)wd);
	if (n <= 0 || (unsigned)n >= sizeof(text))
		return;

	FIL f;
	if (f_open(&f, RTC_SAVE_PATH, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
		return;		// a full or write protected card is not worth complaining about
	UINT written;
	f_write(&f, text, (UINT)n, &written);
	f_close(&f);
}

static void LoadRtcTime()
{
	FIL f;
	if (f_open(&f, RTC_SAVE_PATH, FA_READ) != FR_OK)
		return;		// first run, or nobody has set the clock yet
	char text[64];
	UINT got = 0;
	FRESULT res = f_read(&f, text, sizeof(text) - 1, &got);
	f_close(&f);
	if (res != FR_OK || got < 19)
		return;
	text[got] = 0;

	// Fixed layout, parsed by position rather than with sscanf: the format is
	// ours, and this way a short or corrupt file cannot run off the end.
	for (int i = 0; i < 19; ++i)
	{
		bool digit = (i != 4 && i != 7 && i != 10 && i != 13 && i != 16);
		if (digit && (text[i] < '0' || text[i] > '9'))
			return;
	}
	unsigned year = (text[0]-'0')*1000 + (text[1]-'0')*100 + (text[2]-'0')*10 + (text[3]-'0');
	unsigned mo   = (text[5]-'0')*10 + (text[6]-'0');
	unsigned d    = (text[8]-'0')*10 + (text[9]-'0');
	unsigned h    = (text[11]-'0')*10 + (text[12]-'0');
	unsigned m    = (text[14]-'0')*10 + (text[15]-'0');
	unsigned s    = (text[17]-'0')*10 + (text[18]-'0');
	unsigned wd   = (got > 20 && text[20] >= '0' && text[20] <= '6') ? (unsigned)(text[20]-'0') : 0;

	if (year < 1980 || year > 2079)
		return;
	piCMDHD.rtc.SetDateTime((u8)s, (u8)m, (u8)h, (u8)d, (u8)mo, (u8)(year % 100), (u8)wd);
}

void InitialiseHardware()
{
#if defined(RPI3)
	RPI_GpioVirtInit();
	RPI_TouchInit();
#endif

#if not defined(EXPERIMENTALZERO)
	screen.Open(screenWidth, screenHeight, 16);
#endif
	RPI_PropertyInit();
	RPI_PropertyAddTag(TAG_GET_MAX_CLOCK_RATE, ARM_CLK_ID);
	RPI_PropertyProcess();

	rpi_mailbox_property_t* mp;
	u32 MaxClk = 0;
	if ((mp = RPI_PropertyGet(TAG_GET_MAX_CLOCK_RATE)))
	{
		MaxClk = mp->data.buffer_32[1];
	}
	RPI_PropertyInit();
	RPI_PropertyAddTag(TAG_SET_CLOCK_RATE, ARM_CLK_ID, MaxClk);
	RPI_PropertyProcess();

#if defined(RPI2)
	// Enable clock cycle counter
	asm volatile ("mcr p15,0,%0,c9,c12,0" :: "r" (0b0001));
	asm volatile ("mcr p15,0,%0,c9,c12,1" :: "r" ((1 << 31)));

	clockCycles1MHz = MaxClk / 1000000;
#endif
}

void InitialiseLCD()
{
	FILINFO filLcdIcon;

	int i2cBusMaster = options.I2CBusMaster();
	int i2cLcdAddress = options.I2CLcdAddress();
	int i2cLcdFlip = options.I2CLcdFlip();
	int i2cLcdOnContrast = options.I2CLcdOnContrast();
	int i2cLcdDimContrast = options.I2CLcdDimContrast();
	int i2cLcdDimTime = options.I2CLcdDimTime();
	int i2cLcdUseCBMChar = options.I2cLcdUseCBMChar();
	LCD_MODEL i2cLcdModel = options.I2CLcdModel();

	if (i2cLcdModel)
	{
		int width = 128;
		int height = 64;
		if (i2cLcdModel == LCD_1306_128x32)
			height = 32;
		screenLCD = new ScreenLCD();
		// new is noexcept in this build and returns malloc's result, so it can
		// hand back null instead of throwing.
		if (!screenLCD || !screenLCD->Open(width, height, 1, i2cBusMaster, i2cLcdAddress, i2cLcdFlip, i2cLcdModel, i2cLcdUseCBMChar))
		{
			// No panel. Everything downstream tests screenLCD for null and
			// carries on without one, so this costs the display and nothing
			// else - which beats dying on the first PrintText.
			DEBUG_LOG("LCD: could not open display, continuing without it\r\n");
			delete screenLCD;
			screenLCD = 0;
			return;
		}
		screenLCD->SetContrast(i2cLcdOnContrast);
		screenLCD->ClearInit(0); // sh1106 needs this

		bool logo_done = false;
		if ((height == 64) && (strcasecmp(options.GetLcdLogoName(), "cmd") == 0))
		{
			// No version string over this one, unlike the 1541ii logo. The
			// artwork occupies rows 9-53 and PlotCharacter replaces whole
			// character cells rather than compositing into them, so a line of
			// the 8x16 font at row 0 covers rows 0-15 and takes the top off
			// the mark. The only blank band is rows 56-63, which is half a
			// character too short. The version is on the HDMI splash and in
			// the no-logo fallback below.
			screenLCD->PlotRawImage(logo_ssd_cmd, 0, 0, width, height);
			logo_done = true;
		}
		else if ( (height == 64) && (strcasecmp(options.GetLcdLogoName(), "1541ii") == 0) )
		{
			screenLCD->PlotRawImage(logo_ssd_1541ii, 0, 0, width, height);
			snprintf(tempBuffer, tempBufferSize, "Pi-CMD V%d.%02d", versionMajor, versionMinor);
			screenLCD->PrintText(false, 16, 0, tempBuffer, 0xffffffff);
			logo_done = true;
		}
		else if (( height == 64) && (strcasecmp(options.GetLcdLogoName(), "1541classic") == 0) )
		{
			screenLCD->PlotRawImage(logo_ssd_1541classic, 0, 0, width, height);
			logo_done = true;
		}
		else if (f_stat(options.GetLcdLogoName(), &filLcdIcon) == FR_OK && filLcdIcon.fsize <= LCD_LOGO_MAX_SIZE)
		{
			FIL fp;
			FRESULT res;

			res = f_open(&fp, filLcdIcon.fname, FA_READ);
			if (res == FR_OK)
			{
				u32 bytesRead;
				f_read(&fp, LcdLogoFile, LCD_LOGO_MAX_SIZE, &bytesRead);
				f_close(&fp);
				screenLCD->PlotRawImage(LcdLogoFile, 0, 0, width, height);
				logo_done = true;
			}
		}

		if (!logo_done)
		{
			snprintf(tempBuffer, tempBufferSize, "Pi-CMD V%d.%02d", versionMajor, versionMinor);
			int x = (width - 8*strlen(tempBuffer) ) /2;
			int y = (height-16)/2;
			screenLCD->PrintText(false, x, y, tempBuffer, 0x0);
		}
		screenLCD->RefreshScreen();
	}
	else
	{
		screenLCD = 0;
	}
}

// Which LCD text row the track/temperature line uses. The CMD HD's front panel
// lamps take the rows above it, so this moves down out of their way.
static u32 lcdTrackRow = 0;

void UpdateLCD(const char* track, unsigned temperature)
{
	if (screenLCD)
	{
#if not defined(EXPERIMENTALZERO)
		core0RefreshingScreen.Acquire();
#endif

		IEC_Bus::WaitMicroSeconds(100);

		// A whole-disk scan blocks the emulated CPU, so the lamps and the track
		// number cannot change while one runs. Show its progress instead, or the
		// drive looks hung for as long as it takes.
		if (piCMDHD.IsScanning())
		{
			snprintf(tempBuffer, tempBufferSize, "SCANNING %2d%%", piCMDHD.ScanPercent());
		}
		else if (piCMDHD.IsBootRomAnswering())
		{
			// Device 30: the boot ROM has the bus rather than HDOS. Which of
			// the three that is depends on what the front panel asked for at
			// reset, not on the device number.
			switch (piCMDHD.GetFrontPanelMode())
			{
				case PiCMDHD::PANEL_INSTALL:
					snprintf(tempBuffer, tempBufferSize, "INSTALL MODE"); break;
				case PiCMDHD::PANEL_CONFIG:
					snprintf(tempBuffer, tempBufferSize, "CONFIG MODE"); break;
				default:
					snprintf(tempBuffer, tempBufferSize, "NO INSTALL"); break;
			}
		}
		else if (options.DisplayTemperature())
			snprintf(tempBuffer, tempBufferSize, "%s %02dC", track, temperature);
		else
			snprintf(tempBuffer, tempBufferSize, "%s", track);

		// Pad to the full row. These strings are different lengths - "NO INSTALL"
		// is shorter than "SCANNING 97%" - and PrintText only paints the
		// characters it is given, so without this the tail of the longer one
		// survives underneath the shorter.
		u32 cols = screenLCD->Width() / screenLCD->GetFontWidth();
		if (cols > tempBufferSize - 1)
			cols = tempBufferSize - 1;
		for (u32 pad = strlen(tempBuffer); pad < cols; ++pad)
			tempBuffer[pad] = ' ';
		tempBuffer[cols] = 0;

		screenLCD->PrintText(false, 0, lcdTrackRow * screenLCD->GetFontHeight(), tempBuffer, 0, RGBA(0xff, 0xff, 0xff, 0xff));
		screenLCD->RefreshRows(lcdTrackRow, 1);

		IEC_Bus::WaitMicroSeconds(100);
#if not defined(EXPERIMENTALZERO)
		core0RefreshingScreen.Release();
#endif
	}
}

// Show the CMD HD's front panel indicator lamps on the LCD.
//
// The panel is monochrome, so a lit lamp cannot be a different colour - it is
// drawn as an inverse video block instead, which reads clearly at a glance.
// (ScreenLCD::PrintText treats any non zero background colour as inverse.)
// Only redrawn when a lamp actually changes, to keep I2C traffic off core 0.
static void UpdateLCDLamps(void)
{
#if not defined(EXPERIMENTALZERO)
	static u8 oldLamps = 0xff;
	static bool oldPower = false;
	static u32 oldSrqEdges = 0;
	static u32 lastSrqTime = 0;
	static bool srqSeen = false;
	static bool oldFastSerial = false;

	if (!screenLCD || !options.GetCMDHDLcdLamps())
		return;

	if (emulating != EMULATING_CMDHD)
	{
		oldPower = false;
		oldLamps = 0xff;		// force a redraw when emulation next starts
		srqSeen = false;
		return;
	}

	// The real front panel has no fast serial lamp, and this panel is
	// monochrome - a lit lamp is inverse video, so there is no second colour
	// to give it. It shows in the ACTIVE lamp's name instead: FAST while SRQ
	// is moving, the ordinary ACTIVE when it is not. Held for half a second
	// after the last edge, because the edges arrive in bursts and an
	// unlatched indicator would never be visible. This function is called
	// from UpdateScreen() as fast as core 0 goes round, so the hold is timed
	// rather than counted. Unsigned subtraction handles the 1MHz timer's
	// ~71 minute wrap.
	u32 srqEdges = IEC_Bus::GetSRQInEdges() + IEC_Bus::GetSRQOutEdges();
	u32 now = read32(ARM_SYSTIMER_CLO);
	if (srqEdges != oldSrqEdges)
	{
		oldSrqEdges = srqEdges;
		lastSrqTime = now;
		srqSeen = true;
	}
	bool fastSerial = srqSeen && (u32)(now - lastSrqTime) < 500000;

	u8 lamps = piCMDHD.LEDs;
	if (lamps == oldLamps && oldPower && fastSerial == oldFastSerial)
		return;
	oldLamps = lamps;
	oldPower = true;
	oldFastSerial = fastSerial;

	u32 fontHeight = screenLCD->GetFontHeight();
	u32 rows = screenLCD->Height() / fontHeight;
	if (rows == 0)
		return;

	// The first four lamps get a full width field; the last three share the
	// bottom row as short tags, because three names will not fit across
	// sixteen characters. Only the first four therefore have a wide form.
	static const u32 WIDE_LAMPS = 4;

	bool on[7];
	const char* wide[WIDE_LAMPS];
	const char* narrow[7];

	on[0] = true;								// POWER - the drive is running
	on[1] = piCMDHD.IsActivityLEDOn();
	on[2] = piCMDHD.IsErrorLEDOn();
	on[3] = piCMDHD.IsWriteProtectLEDOn();
	on[4] = piCMDHD.IsSwap8LEDOn();
	on[5] = piCMDHD.IsSwap9LEDOn();
	on[6] = piCMDHD.IsGeosLEDOn();

	wide[0] = "POWER";   narrow[0] = "PWR";
	// "ACT FAST" is exactly the eight columns of the wide field, "FAST" the
	// four of the narrow one, so neither layout has to move.
	wide[1] = fastSerial ? "ACT FAST" : "ACTIVE";
	narrow[1] = fastSerial ? "FAST" : "ACT";
	wide[2] = "ERROR";   narrow[2] = "ERR";
	wide[3] = "WR PROT"; narrow[3] = "WP";
	                     narrow[4] = "D8";
	                     narrow[5] = "D9";
	                     narrow[6] = "GEOS";

	core0RefreshingScreen.Acquire();
	IEC_Bus::WaitMicroSeconds(100);

	u32 lampRows;
	if (rows >= 4)
	{
		// 16 characters across. Use two wide fields on the first rows, then a
		// compact final row so GEOS still fits on 128x64 panels.
		lampRows = 3;
		for (int i = 0; i < 4; ++i)
		{
			snprintf(tempBuffer, tempBufferSize, "%-8s", wide[i]);
			screenLCD->PrintText(false, (i & 1) ? 8 * 8 : 0, (i >> 1) * fontHeight,
				tempBuffer, 0, on[i] ? RGBA(0xff, 0xff, 0xff, 0xff) : 0);
		}

		// Three four character tags cover columns 0-11 of a sixteen column
		// row, so blank the row first - otherwise columns 12-15 keep the
		// browser or logo pixels that were there when emulation started,
		// and nothing ever clears them because this function returns early
		// whenever the lamp state is unchanged.
		snprintf(tempBuffer, tempBufferSize, "%-16s", "");
		screenLCD->PrintText(false, 0, 2 * fontHeight, tempBuffer, 0, 0);

		for (int i = 4; i < 7; ++i)
		{
			snprintf(tempBuffer, tempBufferSize, "%-4s", narrow[i]);
			screenLCD->PrintText(false, (i - 4) * 4 * 8, 2 * fontHeight,
				tempBuffer, 0, on[i] ? RGBA(0xff, 0xff, 0xff, 0xff) : 0);
		}
	}
	else
	{
		// Only room for a couple of rows: four short tags each, with GEOS on
		// the second row so 128x32 panels can still show it.
		lampRows = 2;
		for (int i = 0; i < 4; ++i)
		{
			snprintf(tempBuffer, tempBufferSize, "%-4s", narrow[i]);
			screenLCD->PrintText(false, i * 4 * 8, 0,
				tempBuffer, 0, on[i] ? RGBA(0xff, 0xff, 0xff, 0xff) : 0);
		}

		// Three four character tags cover columns 0-11 of a sixteen column
		// row, so blank the row first - otherwise columns 12-15 keep the
		// browser or logo pixels that were there when emulation started,
		// and nothing ever clears them because this function returns early
		// whenever the lamp state is unchanged.
		snprintf(tempBuffer, tempBufferSize, "%-16s", "");
		screenLCD->PrintText(false, 0, fontHeight, tempBuffer, 0, 0);

		for (int i = 4; i < 7; ++i)
		{
			snprintf(tempBuffer, tempBufferSize, "%-4s", narrow[i]);
			screenLCD->PrintText(false, (i - 4) * 4 * 8, fontHeight,
				tempBuffer, 0, on[i] ? RGBA(0xff, 0xff, 0xff, 0xff) : 0);
		}
	}
	screenLCD->RefreshRows(0, lampRows);

	// Keep the track/temperature line below the lamps if there is room for it.
	lcdTrackRow = (rows > lampRows) ? lampRows : 0;

	IEC_Bus::WaitMicroSeconds(100);
	core0RefreshingScreen.Release();
#endif
}

// This runs on core0 and frees up core1 to just run the emulator.
// Care must be taken not to crowd out the shared cache with core1 as this could slow down core1 so that it no longer can perform its duties in the 1us timings it requires.
void UpdateScreen()
{
#if not defined(EXPERIMENTALZERO)
	bool oldLED = false;
	bool oldMotor = false;
	bool oldATN = false;
	bool oldDATA = false;
	bool oldCLOCK = false;
	bool oldSRQ = false;
	bool refreshLCDStatusDisplay;

	u32 oldTrack = 0;
	u8 oldLamps = 0xff;
	u32 oldWriteErrors = 0;
	u32 textColour = COLOUR_BLACK;
	u32 bgColour = COLOUR_WHITE;
	u32 oldTemperature = 0;

	RGBA atnColour = COLOUR_YELLOW;
	RGBA dataColour = COLOUR_GREEN;
	RGBA clockColour = COLOUR_CYAN;
	RGBA SRQColour = COLOUR_MAGENTA;
	RGBA BkColour = FileBrowser::Colour(VIC2_COLOUR_INDEX_BLUE);

	int height = screen.ScaleY(60);
	int screenHeight = screen.Height();
	int screenWidthM1 = screen.Width() - 1;
	int top, top2, top3;
	int bottom;
	int graphX = 0;
  //bool refreshUartStatusDisplay;
	unsigned temperature = 0;

	const long int tempBufferTrackSize = 16;
	char tempBufferTrack[tempBufferTrackSize];

	top = screenHeight - height / 2;
	bottom = screenHeight - 1;

	top2 = top - (bottom - top);
	top3 = top2 - (bottom - top);

	while (1)
	{
		bool value;
		u32 y = screen.ScaleY(STATUS_BAR_POSITION_Y);

		//RPI_UpdateTouch();
		//refreshUartStatusDisplay = false;

		bool led = false;
		bool motor = false;

		refreshLCDStatusDisplay = false;

		if (emulating == EMULATING_CMDHD)
		{
			led = piCMDHD.IsActivityLEDOn();
			motor = piCMDHD.IsErrorLEDOn();	// The CMD HD has no motor; show the error LED here instead.
		}

		value = led;
		if (value != oldLED)
		{
//			SetACTLed(value);
			oldLED = value;
			snprintf(tempBuffer, tempBufferSize, "%d", value);
			screen.PrintText(false, 4 * 8, y, tempBuffer, value ? COLOUR_RED : textColour, bgColour);
			//refreshUartStatusDisplay = true;
		}

		value = motor;
		if (value != oldMotor)
		{
			oldMotor = value;
			snprintf(tempBuffer, tempBufferSize, "%d", value);
			screen.PrintText(false, 12 * 8, y, tempBuffer, textColour, bgColour);
			//refreshUartStatusDisplay = true;
		}

		// The CMD HD's front panel indicator lamps. The board only has one LED
		// but the drive signals a lot through these six (configuration mode,
		// FPPS partition digits, write protect state, errors), so show them.
		if (emulating == EMULATING_CMDHD)
		{
			u8 lamps = piCMDHD.LEDs;
			// The write error count belongs on this line too. A failed flush
			// means data the computer was told had landed did not, and until
			// now the only trace of that was a debug log nobody reads - the
			// count existed and was displayed nowhere. It is sticky on
			// purpose: this is the one number worth noticing after the fact.
			u32 writeErrors = ScsiImage::WriteErrorCount();

			if (lamps != oldLamps || writeErrors != oldWriteErrors)
			{
				oldLamps = lamps;
				oldWriteErrors = writeErrors;
				snprintf(tempBuffer, tempBufferSize, "%s %s %s %s %s %s %s",
					piCMDHD.IsActivityLEDOn() ? "ACT" : "   ",
					piCMDHD.IsErrorLEDOn() ? "ERR" : "   ",
					piCMDHD.IsSwap8LEDOn() ? "SW8" : "   ",
					piCMDHD.IsSwap9LEDOn() ? "SW9" : "   ",
					piCMDHD.IsWriteProtectLEDOn() ? "WP" : "  ",
					piCMDHD.IsGeosLEDOn() ? "GEOS" : "    ",
					writeErrors ? "WRITE FAIL" : "          ");
				screen.PrintText(false, 0, y - screen.GetFontHeight(), tempBuffer, textColour, bgColour);
			}
		}

		if (options.GraphIEC())
			screen.DrawLineV(graphX, top3, bottom, BkColour);

		value = IEC_Bus::GetPI_Atn();
		if (options.GraphIEC())
		{
			bottom = top2 - 2;
			if (value ^ oldATN)
			{
				screen.DrawLineV(graphX, top3, bottom, atnColour);
			}
			else
			{
				if (value) screen.PlotPixel(graphX, top3, atnColour);
				else screen.PlotPixel(graphX, bottom, atnColour);
			}
		}
		if (value != oldATN)
		{
			oldATN = value;
			snprintf(tempBuffer, tempBufferSize, "%d", value);
			screen.PrintText(false, 29 * 8, y, tempBuffer, textColour, bgColour);
			//refreshUartStatusDisplay = true;
		}

		value = IEC_Bus::GetPI_Data();
		if (options.GraphIEC())
		{
			bottom = top - 2;
			if (value ^ oldDATA)
			{
				screen.DrawLineV(graphX, top2, bottom, dataColour);
			}
			else
			{
				if (value) screen.PlotPixel(graphX, top2, dataColour);
				else screen.PlotPixel(graphX, bottom, dataColour);
			}
		}
		if (value != oldDATA)
		{
			oldDATA = value;
			snprintf(tempBuffer, tempBufferSize, "%d", value);
			screen.PrintText(false, 35 * 8, y, tempBuffer, textColour, bgColour);
			//refreshUartStatusDisplay = true;
		}

		value = IEC_Bus::GetPI_Clock();
		if (options.GraphIEC())
		{
			bottom = screenHeight - 1;
			if (value ^ oldCLOCK)
			{
				screen.DrawLineV(graphX, top, bottom, clockColour);
			}
			else
			{
				if (value) screen.PlotPixel(graphX, top, clockColour);
				else screen.PlotPixel(graphX, bottom, clockColour);
			}
		}
		if (value != oldCLOCK)
		{
			oldCLOCK = value;
			snprintf(tempBuffer, tempBufferSize, "%d", value);
			screen.PrintText(false, 41 * 8, y, tempBuffer, textColour, bgColour);
			//refreshUartStatusDisplay = true;
		}

		//value = IEC_Bus::GetPI_SRQ();
		//if (options.GraphIEC())
		//{
		//	if (value ^ oldSRQ)
		//	{
		//		screen.DrawLineV(graphX, 0, 100, SRQColour);
		//	}
		//	else
		//	{
		//		if (value) screen.PlotPixel(graphX, 0, SRQColour);
		//		else screen.PlotPixel(graphX, 100, SRQColour);
		//	}
		//}
		//if (value != oldSRQ)
		//{
		//	oldSRQ = value;
		////	snprintf(tempBuffer, tempBufferSize, "%d", value);
		////	screen.PrintText(false, 41 * 8, y, tempBuffer, textColour, bgColour);
		////	//refreshUartStatusDisplay = true;
		//}

		if (graphX++ > screenWidthM1) graphX = 0;
// black vertical line ahead of graph
		if (options.GraphIEC())
			screen.DrawLineV(graphX, top3, bottom, COLOUR_BLACK);

		u32 track;
		if (emulating == EMULATING_CMDHD)
		{
			// Show the rough head position (0-199) like VICE's track indicator.
			track = piCMDHD.GetHeadPosition();
			if (track != oldTrack)
			{
				oldTrack = track;
				snprintf(tempBufferTrack, tempBufferTrackSize, "%03d ", oldTrack);
				screen.PrintText(false, 20 * 8, y, tempBufferTrack, textColour, bgColour);
				//refreshUartStatusDisplay = true;
				refreshLCDStatusDisplay = true;
			}
		}
		if (emulating != IEC_COMMANDS)
		{
			if (options.DisplayTemperature())
			{
				if (GetTemperature(temperature))
				{
					temperature /= 1000;
					if (temperature != oldTemperature)
					{
						oldTemperature = temperature;
						//DEBUG_LOG("%0x %d %d\r\n", temp, temp, temp / 1000);
						snprintf(tempBuffer, tempBufferSize, "%02d", temperature);
						screen.PrintText(false, 43 * 8, y, tempBuffer, textColour, bgColour);
						refreshLCDStatusDisplay = true;
					}
				}
			}

			// Nothing else changes while a whole-disk scan runs - that is the
			// point of showing it - so ask for the refresh ourselves.
			static u8 oldDeviceNumber = 0xff;
			u8 deviceNumber = piCMDHD.GetDeviceNumber();
			if (deviceNumber != oldDeviceNumber)
			{
				oldDeviceNumber = deviceNumber;
				refreshLCDStatusDisplay = true;
				if (deviceNumber == 30)
				{
					const char* what;
					switch (piCMDHD.GetFrontPanelMode())
					{
						case PiCMDHD::PANEL_INSTALL: what = "INSTALL MODE - ready for HD-TOOLS   "; break;
						case PiCMDHD::PANEL_CONFIG:  what = "CONFIG MODE                         "; break;
						default:                     what = "NO INSTALL - no HDOS on this image  "; break;
					}
					snprintf(tempBuffer, tempBufferSize, "device 30: %s", what);
				}
				else if (deviceNumber)
					snprintf(tempBuffer, tempBufferSize, "device %-2d                      ", deviceNumber);
				else
					snprintf(tempBuffer, tempBufferSize, "                               ");
				screen.PrintText(false, 0, y - 32, tempBuffer, textColour, bgColour);
			}

			// Longest the emulated CPU has been stuck inside one SD access.
			// The drive cannot answer ATN while that happens, so if this creeps
			// into the milliseconds the computer will start seeing the drive
			// disappear mid-transfer.
			static u32 oldWorstStall = 0xffffffff;
			u32 worstStall = ScsiImage::WorstStallMicros();
			if (worstStall != oldWorstStall)
			{
				oldWorstStall = worstStall;
				snprintf(tempBuffer, tempBufferSize, "worst SD stall %u.%03u ms   ",
					worstStall / 1000, worstStall % 1000);
				screen.PrintText(false, 0, y - 48, tempBuffer, textColour, bgColour);
			}

			static u32 oldScanPercent = 0xffffffff;
			if (piCMDHD.IsScanning())
			{
				u32 pc = piCMDHD.ScanPercent();
				if (pc != oldScanPercent)
				{
					oldScanPercent = pc;
					refreshLCDStatusDisplay = true;
					snprintf(tempBuffer, tempBufferSize, "scanning disk %3d%% ", pc);
					screen.PrintText(false, 0, y - 16, tempBuffer, textColour, bgColour);
				}
			}
			else if (oldScanPercent != 0xffffffff)
			{
				oldScanPercent = 0xffffffff;
				refreshLCDStatusDisplay = true;
				snprintf(tempBuffer, tempBufferSize, "                    ");
				screen.PrintText(false, 0, y - 16, tempBuffer, textColour, bgColour);
			}

			// The lamps go first: they own the rows above the track line
			// and set which row that line uses.
			UpdateLCDLamps();

			if (refreshLCDStatusDisplay)
			{
				UpdateLCD(tempBufferTrack, temperature);
			}
		}


		//if (options.GetSupportUARTInput())
		//	UpdateUartControls(refreshUartStatusDisplay, oldLED, oldMotor, oldATN, oldDATA, oldCLOCK, oldTrack, romIndex);

		// Go back to sleep. The USB irq will wake us up again.
		__asm ("WFE");
	}
#endif
}

//--------------------------------------------------------------------------------------
// This is an implementation of FNV-1a
// (http://www.isthe.com/chongo/tech/comp/fnv/)
//--------------------------------------------------------------------------------------
u32 HashBuffer(const void* pBuffer, u32 length)
{
	u8*	pu8Buffer = (u8*)pBuffer;
	u32	hash = 0x811c9dc5U;

	while (length)
	{
		hash ^= *pu8Buffer++;
		hash *= 16777619U;
		--length;
	}
	return hash;
}

EmulatingMode BeginEmulating(FileBrowser* fileBrowser, const char* filenameForIcon)
{
	const char* imagePath = fileBrowser->SelectedDHDPath();

	if (imagePath && imagePath[0])
	{
		fileBrowser->ShowMountStatus("Mounting", filenameForIcon);
		bool readOnly = fileBrowser->SelectedDHDReadOnly();
		if (piCMDHD.Insert(imagePath, readOnly))
		{
			fileBrowser->DisplayDHDInfo(imagePath, piCMDHD.imagesize, filenameForIcon);
			return EMULATING_CMDHD;
		}
		DEBUG_LOG("Failed to attach %s\r\n", imagePath);
	}
	fileBrowser->ClearSelections();
	fileBrowser->RefeshDisplay();
	fileBrowser->ShowMountStatus("Mount failed", filenameForIcon, false);
	inputMappings->WaitForClearButtons();
	return IEC_COMMANDS;
}

// The SD driver calls this while it spins waiting for the card. An access can
// take tens of milliseconds, and for all of it the emulated CPU is stopped
// inside a single instruction - so nothing refreshes the serial bus outputs
// and the drive appears to have been unplugged.
//
// On a real CMD HD that cannot happen: the 6522 acknowledges ATN in hardware,
// through the ATNA gate, whatever the CPU is doing. Servicing that gate here
// is what makes the emulation keep the same promise.
//
// It matters more than it sounds. A stall during an ordinary load is
// invisible, because the computer is waiting for the drive to talk and that
// wait is untimed. The same stall while the computer is asserting ATN is
// fatal: no DATA in response and the KERNAL reports ?DEVICE NOT PRESENT.
static void ServiceIECWhileCardBusy(void)
{
	if (emulating != EMULATING_CMDHD)
		return;
	// ReadEmulationModeCMDHD dereferences both without checking.
	if (!IEC_Bus::port || !IEC_Bus::VIA)
		return;

	IEC_Bus::ReadEmulationModeCMDHD();
	IEC_Bus::RefreshOutsCMDHD();
}

void CheckAutoMountImage(EXIT_TYPE reset_reason , FileBrowser* fileBrowser)
{
	const char* autoMountImageName = options.GetAutoMountImageName();
	// An empty option selects the first image at startup. Eject must remain
	// in the browser until the user explicitly selects another image.
	if (reset_reason == EXIT_UNKNOWN || reset_reason == EXIT_AUTOLOAD ||
		(reset_reason == EXIT_RESET && autoMountImageName[0] != 0))
	{
		fileBrowser->SelectAutoMountImage(autoMountImageName);
	}
}

#if !defined(RPI2)
// Sub-microsecond busy-wait for pacing the CMD HD's two 2MHz cycles (option
// CMDHDHalfCycle), calibrated against the 1MHz system timer at start up.
// The ARM generic timer ticks far slower than CNTFRQ claims on this build - a
// whole loop measures 0 ticks - so there is no sub-microsecond clock to wait
// on and a calibrated spin is what is left.
static void __attribute__((noinline)) SpinWait(u32 n)
{
	for (volatile u32 i = 0; i < n; i++)
		;
}

static inline void WaitForTick(void)
{
	u32 t = read32(ARM_SYSTIMER_CLO);
	while (read32(ARM_SYSTIMER_CLO) == t)
		;
}

// SpinWait iterations per microsecond
static u32 CalibrateSpin(void)
{
	const u32 chunk = 64;
	u32 count = 0;
	WaitForTick();
	u32 start = read32(ARM_SYSTIMER_CLO);
	while ((u32)(read32(ARM_SYSTIMER_CLO) - start) < 2000)
	{
		SpinWait(chunk);
		count += chunk;
	}
	return count / 2000;
}

// System timer polls per microsecond, as done by the sync loop - this is how
// the idle time left in each microsecond gets measured.
static u32 CalibratePoll(void)
{
	u32 count = 0;
	WaitForTick();
	u32 start = read32(ARM_SYSTIMER_CLO);
	while ((u32)(read32(ARM_SYSTIMER_CLO) - start) < 2000)
		count++;
	return count / 2000;
}
#endif

// The CMD HD's four front panel buttons are mapped onto the board's buttons
// while emulating. The defaults are (all remappable in options.txt);-
//   button 1 = SWAP 8
//   button 2 = SWAP 9
//   button 3 = WRITE PROTECT
//   button 4 = RESET
//   button 5 = exit emulation (back to the file browser; not a CMD HD button)
//
// SWAP 8, SWAP 9 and WRITE PROTECT are momentary, exactly like the real front
// panel, so HDOS sees the press and decides what it means. RESET takes effect
// when the button is released, which is what lets the hardware's configuration
// combinations work: hold WRITE PROTECT (or a SWAP button) down, tap RESET, and
// the drive samples the held buttons as it starts up.
EXIT_TYPE EmulateCMDHD(FileBrowser* fileBrowser)
{
	EXIT_TYPE exitReason = EXIT_UNKNOWN;
	bool oldLED = false;
	unsigned ctBefore = 0;
	unsigned ctAfter = 0;
	int resetCount = 0;

	// Idle flush state. Locals rather than statics inside the loop: they used
	// to persist across calls, so a failing image that had backed the retry
	// off to half a minute handed that delay to whatever was mounted next -
	// and a healthy image would then sit on acknowledged writes for thirty
	// seconds before its first flush, for a fault that was not its own.
	static const u32 FLUSH_IDLE_LOOPS = 500000;			// ~0.5s at this loop's 1MHz
	static const u32 FLUSH_MAX_LOOPS = 32000000;		// ~32s
	u32 lastAccessCount = 0;
	static const u32 SLOW_TICK_EVERY = 256;
	u32 slowTick = 0;
	u32 quietLoops = 0;
	bool rtcSaveNeeded = false;
	u32 flushAfterLoops = FLUSH_IDLE_LOOPS;

	unsigned buttonSwap8 = options.GetCMDHDButtonSwap8();
	unsigned buttonSwap9 = options.GetCMDHDButtonSwap9();
	unsigned buttonWP = options.GetCMDHDButtonWP();
	unsigned buttonReset = options.GetCMDHDButtonReset();
	unsigned buttonExit = options.GetCMDHDButtonExit();

	bool resetButtonPrev = false;
	bool exitButtonPrev = false;

	// Half-cycle pacing (options.txt: CMDHDHalfCycle = 1).
	//
	// Normally both 2MHz cycles of a microsecond run back to back and the loop
	// then idles, so every bus access the drive makes lands on a whole-
	// microsecond grid, up to 0.5us from where a real drive makes it. The
	// bit-banged turbos GEOS and Wheels upload into the drive clock two bits
	// per access of port B on fixed cycle counts, so that offset moves where
	// the computer finds each symbol. With pacing on, the second cycle waits
	// for the half microsecond, and the housekeeping runs only every 16th loop
	// so that the loop still fits inside its microsecond.
	//
	// Timing fix (options.txt: CMDHDTimingFix = 1).
	//
	// A loop that overruns its microsecond - USB keyboard, buttons, idle
	// flush, interrupts - used to lose that time for good, so every later
	// access in the same byte came late and the computer read the symbol
	// before it. Short overruns are now caught up straight away, and the
	// housekeeping is kept out of the way while the drive runs uploaded code.
	//
	// Both default off. See PR #22 (pottendo, F1relight), where these were
	// developed against the C128, and tools/geos-partition-test for the
	// matching one-symbol-lag signature seen on a C64.
#if !defined(RPI2)
	const u32 spinPerUs = CalibrateSpin();
	const u32 pollPerUs = CalibratePoll();
	const bool pacing = options.GetCMDHDHalfCycle() && spinPerUs >= 4 && pollPerUs >= 2;
#else
	const bool pacing = false;		// no system-timer poll loop on this target
#endif
	const bool timingFix = options.GetCMDHDTimingFix() != 0;
	const u32 housekeepStep = pacing ? 16 : 1;
	u32 housekeep = 0;
	u32 spin = 0;				// busy-wait before cycle 2, in spin iterations
	u32 polls = 0;				// sync loop polls this loop (idle time)
	u32 idleSum = 0, windowLoops = 0, windowOverruns = 0;
	unsigned lastCt = 1;
	u32 turboLoops = 0;
	bool forceExit = false;		// EXIT seen directly while in turbo code
	u32 rawExitHeld = 0;		// ms the EXIT button has been seen down
	u32 rawResetHeld = 0;		// same for RESET

	inputMappings->directDiskSwapRequest = 0;
	// Force an update on all the buttons now before we start emulation mode.
	IEC_Bus::ReadBrowseMode();

	piCMDHD.m65c02.SetBusFunctions(read65C02CMDHD, write65C02CMDHD);

	IEC_Bus::VIA = &piCMDHD.via10;
	IEC_Bus::port = piCMDHD.via10.GetPortB();
	piCMDHD.Reset();	// will call IEC_Bus::Reset();

	IEC_Bus::LetSRQBePulledHigh();
	IEC_Bus::ResetSRQActivity();	// count only this emulation session

#if PICMD_LOOP_DIAGNOSTICS
	cmdLoopTiming.Reset();
#endif


#if defined(RPI2)
	asm volatile ("mrc p15,0,%0,c9,c13,0" : "=r" (ctBefore));
#else
	ctBefore = read32(ARM_SYSTIMER_CLO);
#endif

	while (exitReason == EXIT_UNKNOWN)
	{
#if PICMD_LOOP_DIAGNOSTICS
		const u16 timingPC = piCMDHD.m65c02.GetPC();
		bool timingHousekeeping = false;
#endif
		IEC_Bus::ReadEmulationModeCMDHD();

		// The CMD HD's 65C02 runs at 2MHz; two CPU cycles per 1MHz loop.
		// No half-cycle wait on the loop that also does the housekeeping, so
		// that one still fits inside its microsecond.
		const bool housekeepingLoop = ((slowTick + 1) & (SLOW_TICK_EVERY - 1)) == 0;
		for (int cycle2MHz = 0; cycle2MHz < 2; ++cycle2MHz)
		{
#if !defined(RPI2)
			if (cycle2MHz == 1 && spin && !housekeepingLoop)
				SpinWait(spin);
#endif
			if (PICMD_SECOND_SAMPLE && !PICMD_PORT_READ_SAMPLE && cycle2MHz)
				IEC_Bus::ReadBusInputsCMDHD();
			piCMDHD.m65c02.Step();
			piCMDHD.Update();
		}

		IEC_Bus::RefreshOutsCMDHD();	// Now output all outputs.

		// Keep housekeeping out of a turbo transfer (CMDHDTimingFix). Every
		// 4096th loop it runs anyway, so a drive stuck in RAM code cannot
		// lock the browser out for good.
		bool inTurbo = timingFix && piCMDHD.runningRamCode &&
			((++turboLoops & 4095) != 0);
		// While housekeeping is skipped the debounced buttons hardly ever get
		// read - a press would have to last over a minute to register - so a
		// drive sitting in uploaded (or runaway) code looked like a hung Pi.
		// Look at EXIT and RESET directly instead, once a millisecond: held
		// for 50ms and released does what the debounced button does.
		if (inTurbo && (turboLoops & 1023) == 0)
		{
			u32 lev = read32(ARM_GPIO_GPLEV0);
			bool exitNow = buttonExit < 5 && (lev & ButtonPinFlags[buttonExit]) == 0;
			bool resetNow = buttonReset < 5 && (lev & ButtonPinFlags[buttonReset]) == 0;
			if (exitNow)
				rawExitHeld += (rawExitHeld < 1000);
			else
			{
				if (rawExitHeld >= 50)
					forceExit = true;
				rawExitHeld = 0;
			}
			if (resetNow)
				rawResetHeld += (rawResetHeld < 1000);
			else
			{
				if (rawResetHeld >= 50)
				{
					piCMDHD.Reset();
					resetCount = 0;
#if defined(RPI2)
					asm volatile ("mrc p15,0,%0,c9,c13,0" : "=r" (ctBefore));
#else
					ctBefore = read32(ARM_SYSTIMER_CLO);
#endif
				}
				rawResetHeld = 0;
			}
		}
		if (forceExit)
			inTurbo = false;	// run the housekeeping now; it does the exit

		// Mechanical inputs and housekeeping do not need a 1 MHz cadence.
		// Button debounce uses real timestamps; only the virtual holds use cycles.
		if (!inTurbo && (++slowTick & (SLOW_TICK_EVERY - 1)) == 0)
		{
#if PICMD_LOOP_DIAGNOSTICS
			timingHousekeeping = true;
#endif
			piCMDHD.SlowTick(SLOW_TICK_EVERY * 2);
			// The user setting the clock with T-W is the one moment worth
			// persisting; the write itself happens in the idle window below.
			if (piCMDHD.rtc.TakeTimeWasSet())
				rtcSaveNeeded = true;
			IEC_Bus::OutputLED = piCMDHD.IsActivityLEDOn();
#if defined(RPI3)
			if (IEC_Bus::OutputLED ^ oldLED)
			{
				SetACTLed(IEC_Bus::OutputLED);
				oldLED = IEC_Bus::OutputLED;
			}
#endif

			// Push cached writes to the card only once nothing has touched the disk
			// and ATN has been released for a while. Any SD access freezes the
			// emulated CPU - 35ms has been measured - and while it is frozen the
			// drive cannot acknowledge ATN, so the computer decides it has gone
			// away. Doing this on a timer instead landed it between SCSI commands,
			// which is the worst possible moment.
			{
				u32 accessCount = ScsiImage::AccessCounter();
				if (accessCount != lastAccessCount || IEC_Bus::IsAtnAsserted())
				{
					lastAccessCount = accessCount;
					quietLoops = 0;
				}
				else if ((quietLoops += SLOW_TICK_EVERY) >= flushAfterLoops)
				{
					quietLoops = 0;

					// Idle window - safe to touch the card.
					//
					// Back off when it will not take the data. A card that is full
					// or failing fails every time, and retrying twice a second
					// freezes the emulated CPU for the length of each attempt, so
					// the drive drops off the bus over and over for a write that
					// is never going to land. Doubling up to a ceiling keeps the
					// retries going without making the fault worse than the
					// original problem.
					// Piggyback the clock on the same idle window. The guest
					// only writes the RTC when someone sets the time, so this
					// is rare, and doing it here rather than at the moment of
					// the write keeps a card access off the bus.
					if (rtcSaveNeeded)
					{
						rtcSaveNeeded = false;
						SaveRtcTime();
					}

					ScsiImage::FlushResult result = ScsiImage::FlushIdle(IEC_Bus::IsAtnAsserted);
					if (result == ScsiImage::FLUSH_ERROR)
					{
						flushAfterLoops <<= 1;
						if (flushAfterLoops > FLUSH_MAX_LOOPS)
							flushAfterLoops = FLUSH_MAX_LOOPS;
					}
					else
					{
						flushAfterLoops = FLUSH_IDLE_LOOPS;
						if (result == ScsiImage::FLUSH_MORE)
							quietLoops = flushAfterLoops;
					}
				}
			}

			IEC_Bus::ReadGPIOUserInput();

			// SWAP 8, SWAP 9 and WRITE PROTECT are momentary, just like the real
			// front panel; HDOS samples them and decides what they mean.
			if (buttonSwap8 < 5) piCMDHD.SetSwap8Button(IEC_Bus::GetInputButton(buttonSwap8));
			if (buttonSwap9 < 5) piCMDHD.SetSwap9Button(IEC_Bus::GetInputButton(buttonSwap9));
			if (buttonWP < 5) piCMDHD.SetWPButton(IEC_Bus::GetInputButton(buttonWP));

			// RESET fires when the button is released, so that holding one of the
			// other buttons down while tapping RESET reproduces the real drive's
			// start up configuration combinations.
			if (buttonReset < 5)
			{
				bool resetButtonNow = IEC_Bus::GetInputButton(buttonReset);
				if (resetButtonPrev && !resetButtonNow)
				{
					piCMDHD.Reset();
					resetCount = 0;
#if defined(RPI2)
					asm volatile ("mrc p15,0,%0,c9,c13,0" : "=r" (ctBefore));
#else
					ctBefore = read32(ARM_SYSTIMER_CLO);
#endif
					resetButtonPrev = false;
					continue;
				}
				resetButtonPrev = resetButtonNow;
			}

			// Other core will check the uart (as it is slow) (could enable uart irqs - will they execute on this core?)
#if not defined(EXPERIMENTALZERO)
			inputMappings->CheckKeyboardEmulationMode(0, 0);
#endif

			// Note: we deliberately do not use CheckButtonsEmulationMode()/Exit()
			// here as those map the browser's buttons onto disk swapping and would
			// steal the CMD HD's front panel buttons.
			bool exitEmulation = forceExit;
			if (buttonExit < 5)
			{
				bool exitButtonNow = IEC_Bus::GetInputButton(buttonExit);
				if (exitButtonPrev && !exitButtonNow)
					exitEmulation = true;
				exitButtonPrev = exitButtonNow;
			}
#if not defined(EXPERIMENTALZERO)
			exitEmulation |= inputMappings->KeyboardEscape();
#endif
			bool exitDoAutoLoad = inputMappings->AutoLoad();

			if (exitEmulation || exitDoAutoLoad)
			{
				if (exitEmulation)
					exitReason = EXIT_KEYBOARD;
				if (exitDoAutoLoad)
					exitReason = EXIT_AUTOLOAD;
			}

		} // slow tick; IEC reset detection still runs every microsecond

		// A reset on the IEC bus resets the drive but, unlike a floppy drive
		// in a caddy workflow, a hard drive stays attached; keep emulating.
		bool reset = IEC_Bus::IsReset();
		if (reset)
			resetCount++;
		else
			resetCount = 0;

		if (resetCount > 10)
		{
			IEC_Bus::WaitUntilReset();
			piCMDHD.Reset();
			resetCount = 0;
#if defined(RPI2)
			asm volatile ("mrc p15,0,%0,c9,c13,0" : "=r" (ctBefore));
#else
			ctBefore = read32(ARM_SYSTIMER_CLO);
#endif
			continue;
		}

		bool overrun = false;
#if defined(RPI2)
		do  // Sync to the 1MHz clock
		{
			asm volatile ("mrc p15,0,%0,c9,c13,0" : "=r" (ctAfter));
		} while ((ctAfter - ctBefore) < clockCycles1MHz);
#else
		polls = 0;
		do	// Sync to the 1MHz clock
		{
			ctAfter = read32(ARM_SYSTIMER_CLO);
			polls++;
			unsigned ct = ctAfter - ctBefore;
			lastCt = ct;
			if (ct > 1)
			{
				// If this ever occurs then we have taken too long (ie >1us) and lost a cycle.
				// Cycle accuracy is now in jeopardy. If this occurs during critical communication loops then emulation can fail!
				//DEBUG_LOG("!");
				overrun = true;
			}
		} while (ctAfter == ctBefore);
#endif
#if PICMD_LOOP_DIAGNOSTICS
		cmdLoopTiming.Observe(ctBefore, ctAfter, timingHousekeeping, timingPC);
#endif
		ctBefore = ctAfter;

#if !defined(RPI2)
		// Catch up a short overrun (CMDHDTimingFix): run the microseconds that
		// were missed now, back to back, so the drive is in step with real
		// time again. Long stalls - an SD card access - are left alone, since
		// racing through tens of milliseconds would do more harm than the
		// stall itself.
		if (timingFix && lastCt >= 2 && lastCt <= 8)
		{
			for (unsigned us = 1; us < lastCt; ++us)
			{
				IEC_Bus::ReadEmulationModeCMDHD();
				for (int cycle2MHz = 0; cycle2MHz < 2; ++cycle2MHz)
				{
					if (PICMD_SECOND_SAMPLE && !PICMD_PORT_READ_SAMPLE && cycle2MHz)
						IEC_Bus::ReadBusInputsCMDHD();
					piCMDHD.m65c02.Step();
					piCMDHD.Update();
				}
				IEC_Bus::RefreshOutsCMDHD();
			}
			ctBefore = read32(ARM_SYSTIMER_CLO);
		}
		lastCt = 1;

		// Size the half-cycle wait from the idle time of the last 1024 loops:
		// with the loop's own work W (without the wait), cycle 1 starts at the
		// tick and cycle 2 should start half a microsecond later, so wait about
		// 500ns - W/2. Back off when loops start running over a microsecond.
		if (pacing && !overrun)
		{
			idleSum += polls;
			if (++windowLoops == 1024)
			{
				u32 idleNs = (u32)((u64)idleSum * 1000 / pollPerUs / windowLoops);
				u32 workNs = idleNs < 1000 ? 1000 - idleNs : 0;
				u32 spinNs = (u32)((u64)spin * 1000 / spinPerUs);
				u32 baseNs = workNs > spinNs ? workNs - spinNs : 0;
				u32 targetNs = baseNs < 1000 ? 500 - baseNs / 2 : 0;
				if (baseNs + targetNs > 850)
					targetNs = baseNs < 850 ? 850 - baseNs : 0;
				if (windowOverruns > windowLoops / 100)
					targetNs = spinNs / 2;		// too long: halve the wait
				spin = targetNs * spinPerUs / 1000;
				idleSum = 0;
				windowLoops = 0;
				windowOverruns = 0;
			}
		}
		else if (pacing)
			windowOverruns++;
#else
		(void)overrun;
#endif
	}

	// Make sure everything is flushed to the SD card before leaving.
	if (rtcSaveNeeded)
		SaveRtcTime();
	piCMDHD.Eject();

	return exitReason;
}

void emulator()
{
#if not defined(EXPERIMENTALZERO)
	Keyboard* keyboard = Keyboard::Instance();
#endif
	FileBrowser* fileBrowser;
	EXIT_TYPE exitReason = EXIT_UNKNOWN;

	fileBrowser = new FileBrowser(inputMappings, cmdhdRomName, options.DisplayPNGIcons(), &screen, screenLCD, options.ScrollHighlightRate());


	emulating = IEC_COMMANDS;
	while (1)
	{
		if (emulating == IEC_COMMANDS)
		{
			IEC_Bus::VIA = 0;
			IEC_Bus::port = 0;

			IEC_Bus::Reset();

			IEC_Bus::LetSRQBePulledHigh();
#if not defined(EXPERIMENTALZERO)
			core0RefreshingScreen.Acquire();
#endif
			IEC_Bus::WaitMicroSeconds(100);

			fileBrowser->ClearScreen();

			fileBrowserSelectedName = 0;
			fileBrowser->ClearSelections();

#if not defined(EXPERIMENTALZERO)
			core0RefreshingScreen.Release();
#endif

			inputMappings->Reset();
#if not defined(EXPERIMENTALZERO)
			inputMappings->SetKeyboardBrowseLCDScreen(screenLCD && options.KeyboardBrowseLCDScreen());
#endif
			CheckAutoMountImage(exitReason, fileBrowser);
			bool autoSelected = fileBrowser->SelectionsMade();
			if (autoSelected)
			{
				emulating = BeginEmulating(fileBrowser, fileBrowser->LastSelectionName());
			}
			else
			{
				fileBrowser->RefeshDisplay();
				if (exitReason == EXIT_UNKNOWN && options.GetAutoMountImageName()[0])
					fileBrowser->ShowMountStatus("Image not found", options.GetAutoMountImageName(), false);
			}

			while (emulating == IEC_COMMANDS)
			{
				// Refresh button/GPIO state every iteration. Without this the
				// file browser's buttons only reflect whatever
				// WaitForClearButtons() last polled right before this loop
				// was entered, and never update again - so after returning
				// from CMD HD emulation (or any other exit path), the disk
				// selection screen looks normal but nothing responds to
				// button presses.
				//
				// Upstream Pi1541 got this for free: its browse loop called
				// SimulateIECUpdate(), and iec_commands.cpp called
				// ReadBrowseMode() from half a dozen places. Removing browse
				// mode took the GPIO refresh with it, which is why the loss
				// was not obvious in review.
				IEC_Bus::ReadBrowseMode();

				fileBrowser->Update();
				if (fileBrowser->SelectionsMade())
					emulating = BeginEmulating(fileBrowser, fileBrowser->LastSelectionName());
				usDelay(1);
			}
		}
		else
		{
			exitReason = EmulateCMDHD(fileBrowser);

			DEBUG_LOG("Exited emulation\r\n");

			IEC_Bus::WaitUntilReset();
			emulating = IEC_COMMANDS;
	
			if ((exitReason == EXIT_RESET) && options.GetOnResetChangeToStartingFolder())
				fileBrowser->DisplayRoot(); // TO CHECK

			inputMappings->WaitForClearButtons();
			// No screen-lock release here: this path did not acquire it.
		}
	}
	delete fileBrowser;
}

//static void MouseHandler(unsigned nButtons,
//	int nDisplacementX,		// -127..127
//	int nDisplacementY)		// -127..127
//{
//	DEBUG_LOG("Mouse: %x %d %d\r\n", nButtons, nDisplacementX, nDisplacementY);
//}

#ifdef HAS_MULTICORE
extern "C" 
{
	void run_core() 
	{
		enable_MMU_and_IDCaches();
		_enable_unaligned_access();

		DEBUG_LOG("emulator running on core %d\r\n", _get_core());
		emulator();
	}
}
static void start_core(int core, func_ptr func)
{
	write32(0x4000008C + 0x10 * core, (unsigned int)func);
	__asm ("SEV");	// and wake it up.
}
#endif

// Load the CMD HD boot ROM. Accepts 16K images and 32K dumps (which contain
// the 16K image twice).
static bool AttemptToLoadROM(const char* ROMName)
{
	FIL fp;
	static unsigned char bootROM[0x8000];

	char ROMName2[256] = "/roms/";

	if (ROMName[0] != '/')	// not a full path, prepend /roms/
		strncat (ROMName2, ROMName, 240);
	else
		ROMName2[0] = 0;

	if ( (FR_OK == f_open(&fp, ROMName, FA_READ))
		|| (FR_OK == f_open(&fp, ROMName2, FA_READ)) )
	{
		u32 bytesRead;
		SetACTLed(true);
		f_read(&fp, bootROM, sizeof(bootROM), &bytesRead);
		SetACTLed(false);
		f_close(&fp);

		if (piCMDHD.SetROM(bootROM, bytesRead))
		{
			strncpy(cmdhdRomName, ROMName, sizeof(cmdhdRomName) - 1);
			DEBUG_LOG("Opened CMD HD boot ROM %s (%d bytes)\r\n", ROMName, bytesRead);
			return true;
		}
		DEBUG_LOG("CMD HD boot ROM %s has the wrong size (%d bytes; expected 16384 or 32768)\r\n", ROMName, bytesRead);
		return false;
	}
	else
	{
		DEBUG_LOG("COULD NOT OPEN ROM FILE;- %s!\r\n", ROMName);
		return false;
	}
}

static void DisplayLogo()
{
#if not defined(EXPERIMENTALZERO)
	int w;
	int h;
	int channels_in_file;
	stbi_uc* image = stbi_load_from_memory((stbi_uc const*)I__logo_png, I__logo_png_size, &w, &h, &channels_in_file, 0);

	// A failed decode returns null, and PlotImage would walk it.
	if (image)
	{
		screen.PlotImage((u32*)image, 0, 0, w, h);
		stbi_image_free(image);
	}

	snprintf(tempBuffer, tempBufferSize, "V%d.%02d", versionMajor, versionMinor);
	screen.PrintText(false, 20, 180, tempBuffer, FileBrowser::Colour(VIC2_COLOUR_INDEX_BLUE));
#endif
}

static void LoadOptions()
{
	FIL fp;
	FRESULT res;

	res = f_open(&fp, "options.txt", FA_READ);
	if (res == FR_OK)
	{
		u32 bytesRead = 0;
		SetACTLed(true);
		FRESULT readRes = f_read(&fp, s_u8Memory, sizeof(s_u8Memory) - 1, &bytesRead);
		SetACTLed(false);
		f_close(&fp);

		if (readRes != FR_OK)
			return;

		// Process walks this as a C string. The read used to be allowed to
		// fill the buffer completely, leaving nothing to terminate it, so a
		// large enough options.txt sent the parser off the end into whatever
		// follows. One byte held back and a terminator written costs nothing.
		s_u8Memory[bytesRead] = 0;

		options.Process((char*)s_u8Memory);

		screenWidth = options.ScreenWidth();
		screenHeight = options.ScreenHeight();
	}
}

void DisplayOptions(int y_pos)
{
#if not defined(EXPERIMENTALZERO)
	// print confirmation of parsed options
	snprintf(tempBuffer, tempBufferSize, "ignoreReset = %d\r\n", options.IgnoreReset());
	screen.PrintText(false, 0, y_pos += 16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
	snprintf(tempBuffer, tempBufferSize, "splitIECLines = %d\r\n", options.SplitIECLines());
	screen.PrintText(false, 0, y_pos += 16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
	snprintf(tempBuffer, tempBufferSize, "invertIECInputs = %d\r\n", options.InvertIECInputs());
	screen.PrintText(false, 0, y_pos += 16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
	snprintf(tempBuffer, tempBufferSize, "invertIECOutputs = %d\r\n", options.InvertIECOutputs());
	screen.PrintText(false, 0, y_pos += 16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
	snprintf(tempBuffer, tempBufferSize, "i2cLcdAddress = %d\r\n", options.I2CLcdAddress());
	screen.PrintText(false, 0, y_pos += 16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
	snprintf(tempBuffer, tempBufferSize, "i2cLcdFlip = %d\r\n", options.I2CLcdFlip());
	screen.PrintText(false, 0, y_pos += 16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
	snprintf(tempBuffer, tempBufferSize, "LCDName = %s\r\n", options.GetLCDName());
	screen.PrintText(false, 0, y_pos += 16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
	snprintf(tempBuffer, tempBufferSize, "LcdLogoName = %s\r\n", options.GetLcdLogoName());
	screen.PrintText(false, 0, y_pos += 16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
#endif
}

void DisplayI2CScan(int y_pos)
{
#if not defined(EXPERIMENTALZERO)
	int BSCMaster = options.I2CBusMaster();

	snprintf(tempBuffer, tempBufferSize, "Scanning i2c bus %d ...\r\n", BSCMaster);
	screen.PrintText(false, 0, y_pos , tempBuffer, COLOUR_WHITE, COLOUR_BLACK);

	RPI_I2CInit(BSCMaster, 1);

	int count=0;
	int ptr = 0;
	ptr = snprintf (tempBuffer+ptr, tempBufferSize-ptr, "Found ");
	for (int address = 0; address<128; address++)
	{
		if (RPI_I2CScan(BSCMaster, address))
		{
			ptr += snprintf (tempBuffer+ptr, tempBufferSize-ptr, "%3d ", address);
			count++;
		}
	}
	if (count == 0)
		ptr += snprintf (tempBuffer+ptr, tempBufferSize-ptr, "Nothing");

	screen.PrintText(false, 0, y_pos+16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
#endif
}

static void CheckOptions()
{
	FIL fp;
	FRESULT res;

	u32 widthText, heightText;
	u32 widthScreen = screen.Width();
	u32 heightScreen = screen.Height();
	u32 xpos, ypos;

#if not defined(EXPERIMENTALZERO)
	const char* FontROMName = options.GetRomFontName();
	if (FontROMName)
	{
		char FontROMName2[256] = "/roms/";

		if (FontROMName[0] != '/')	// not a full path, prepend /roms/
			strncat (FontROMName2, FontROMName, 240);
		else
			FontROMName2[0] = 0;

		//DEBUG_LOG("%d Rom Name = %s\r\n", ROMIndex, ROMName);
		if ( (FR_OK == f_open(&fp, FontROMName, FA_READ))
			|| (FR_OK == f_open(&fp, FontROMName2, FA_READ)) )
		{
			u32 bytesRead;

			screen.Clear(COLOUR_BLACK);
			snprintf(tempBuffer, tempBufferSize, "Loading Font ROM %s\r\n", FontROMName);
			screen.MeasureText(false, tempBuffer, &widthText, &heightText);
			xpos = (widthScreen - widthText) >> 1;
			ypos = (heightScreen - heightText) >> 1;
			screen.PrintText(false, xpos, ypos, tempBuffer, COLOUR_WHITE, COLOUR_RED);

			SetACTLed(true);
			res = f_read(&fp, CBMFontData, CBMFont_size, &bytesRead);
			SetACTLed(false);
			f_close(&fp);
			if (res == FR_OK && bytesRead == CBMFont_size)
			{
				CBMFont = CBMFontData;
			}
			//DEBUG_LOG("Read ROM %s from options\r\n", ROMName);
		}
	}
#endif
	// Load the CMD HD boot ROM. Try the name from options.txt first, then
	// some common names.
	const char* ROMNameCMDHD = options.GetRomNameCMDHD();

	if (!(ROMNameCMDHD && ROMNameCMDHD[0] && AttemptToLoadROM(ROMNameCMDHD))
		&& !AttemptToLoadROM("cmdhd-bootrom.bin")
		&& !AttemptToLoadROM("bootromCMDHD-v2-80.bin")
		&& !AttemptToLoadROM("cmd_hd_bootrom_v2.80.bin")
		&& !AttemptToLoadROM("cmdhd.rom"))
	{
		snprintf(tempBuffer, tempBufferSize, "No CMD HD boot ROM found!\r\nPlease copy a CMD HD boot ROM (16K or 32K, eg v2.80) into the root folder\r\nof the SD card and name it 'cmdhd-bootrom.bin'\r\n(or set CMDHDRomName in options.txt).");
		screen.MeasureText(false, tempBuffer, &widthText, &heightText);
		xpos = (widthScreen - widthText) >> 1;
		ypos = (heightScreen - heightText) >> 1;
		do
		{
			screen.Clear(COLOUR_RED);
			IEC_Bus::WaitMicroSeconds(20000);
			screen.PrintText(false, xpos, ypos, tempBuffer, COLOUR_WHITE, COLOUR_RED);
			IEC_Bus::WaitMicroSeconds(100000);
		}
		while (1);
	}

	// Carry the clock over from the last session. A drive reset does not touch
	// the RTC - a real CMD HD's is battery backed - so this survives until the
	// power goes off, and PICMD-RTC.TXT picks it up again next time.
	LoadRtcTime();

	// Options for the CMD HD emulation itself.
	piCMDHD.SetForcedDeviceID((u8)options.GetCMDHDDeviceID());
	piCMDHD.SetPreloadMB(options.GetCMDHDPreloadMB());
	piCMDHD.SetEjectLog(options.GetCMDHDEjectLog() != 0);
	u32 cacheMB = options.GetCMDHDCacheMB();
	if (cacheMB > 512) cacheMB = 512;
	ScsiImage::InitCache(cacheMB * 1024 * 1024);
	EMMCBlockingWaitHook = ServiceIECWhileCardBusy;

	inputMappings->INPUT_BUTTON_ENTER = options.GetButtonEnter();
	inputMappings->INPUT_BUTTON_UP = options.GetButtonUp();
	inputMappings->INPUT_BUTTON_DOWN = options.GetButtonDown();
	inputMappings->INPUT_BUTTON_BACK = options.GetButtonBack();
	inputMappings->INPUT_BUTTON_INSERT = options.GetButtonInsert();
}

void Reboot_Pi()
{
	if (screenLCD)
		screenLCD->ClearInit(0);
	reboot_now();
}

bool SwitchDrive(const char* drive)
{
	FRESULT res;

	res = f_chdrive(drive);
	DEBUG_LOG("chdrive %s res %d\r\n", drive, res);
	return res == FR_OK;
}

void UpdateFirmwareToSD()
{
#if not defined(EXPERIMENTALZERO)
	const char* firmwareName = "kernel.img";
	DIR dir;
	FILINFO filInfo;
	FRESULT res;
	u32 widthText, heightText;
	u32 widthScreen = screen.Width();
	u32 heightScreen = screen.Height();
	u32 xpos, ypos;

	if (SwitchDrive("USB01:"))
	{
		char cwd[1024];
		if (f_getcwd(cwd, 1024) == FR_OK)
		{
			f_chdir("\\");

			// f_findfirst returns FR_OK when there is no match too, leaving
			// fname empty and the rest of filInfo untouched - so testing the
			// result alone let a missing kernel.img through and handed an
			// uninitialised fsize to malloc.
			bool found = (f_findfirst(&dir, &filInfo, ".", firmwareName) == FR_OK) &&
				(filInfo.fname[0] != 0);
			f_closedir(&dir);

			// Sanity check the size before going anywhere near the working
			// kernel. Nothing here validated the source at all, so a truncated
			// or one byte kernel.img on the stick read fine, wrote fine, and
			// replaced a bootable machine with an unbootable one - the exact
			// outcome the temporary-file dance was added to prevent. There is
			// no header to check (a kernel image is raw ARM code from byte
			// zero), but a real one is a few hundred KB, so a floor well below
			// any genuine build and a ceiling well above one rejects the
			// obviously wrong without guessing at content.
			// Compared at FSIZE_t's own width, before any cast. exFAT is
			// enabled in ffconf.h, so fsize is 64 bit - and casting first
			// meant a file of 4GiB plus something plausible wrapped straight
			// into the accepted range, after which only that low prefix was
			// read and installed as the kernel.
			static const FSIZE_t FIRMWARE_MIN_SIZE = 64 * 1024;
			static const FSIZE_t FIRMWARE_MAX_SIZE = 8 * 1024 * 1024;

			if (found && (filInfo.fsize < FIRMWARE_MIN_SIZE || filInfo.fsize > FIRMWARE_MAX_SIZE))
			{
				DEBUG_LOG("firmware: %s on USB is %llu bytes, not a plausible kernel - ignoring\r\n",
					firmwareName, (unsigned long long)filInfo.fsize);
				found = false;
			}

			if (found)
			{
				char* mem = (char*)malloc((u32)filInfo.fsize);
				if (mem)
				{
					FIL fp;
					u32 bytes;
					res = f_open(&fp, firmwareName, FA_READ);
					if (res == FR_OK)
					{
						screen.Clear(COLOUR_BLACK);
						snprintf(tempBuffer, tempBufferSize, "Checking firmware on USB.\r\n");
						screen.MeasureText(false, tempBuffer, &widthText, &heightText);
						xpos = (widthScreen - widthText) >> 1;
						ypos = (heightScreen - heightText) >> 1;
						screen.PrintText(false, xpos, ypos, tempBuffer, COLOUR_WHITE, COLOUR_RED);

						res = f_read(&fp, mem, (u32)filInfo.fsize, &bytes);
						f_close(&fp);
						if ((res == FR_OK) && ((u32)filInfo.fsize == bytes))
						{
							if (SwitchDrive("SD:"))
							{
								if (f_chdir("\\") == FR_OK)
								{
									// Compare sizes before contents. The old loop read fixed 256
									// byte blocks with the result ignored, which went wrong three
									// ways: a shorter file on the card hit EOF, returned zero
									// bytes, never advanced the index and span forever; a size
									// that is not a multiple of 256 read past the end of the USB
									// image; and a longer file with the same leading bytes
									// counted as identical.
									bool same = false;
									FILINFO sdInfo;
									if (f_stat(firmwareName, &sdInfo) == FR_OK &&
										(u32)sdInfo.fsize == (u32)filInfo.fsize)
									{
										if (FR_OK == f_open(&fp, firmwareName, FA_READ))
										{
											char buffer[256];
											u32 offset = 0;
											same = true;
											while (same && offset < (u32)filInfo.fsize)
											{
												unsigned want = (u32)filInfo.fsize - offset;
												if (want > sizeof(buffer))
													want = sizeof(buffer);

												unsigned bytesRead = 0;
												if (f_read(&fp, buffer, want, &bytesRead) != FR_OK || bytesRead != want)
												{
													// Could not read it all, so we do not know it matches.
													same = false;
													break;
												}

												if (memcmp(buffer, mem + offset, want) != 0)
													same = false;

												offset += want;
											}
											f_close(&fp);
										}
									}

									screen.Clear(COLOUR_BLACK);
									if (!same)
									{
										snprintf(tempBuffer, tempBufferSize, "Updating firmware.\r\n");
										screen.MeasureText(false, tempBuffer, &widthText, &heightText);
										xpos = (widthScreen - widthText) >> 1;
										ypos = (heightScreen - heightText) >> 1;
										screen.PrintText(false, xpos, ypos, tempBuffer, COLOUR_WHITE, COLOUR_RED);

										// Write a temporary file and only put it in place once it
										// is known to be complete. FA_CREATE_ALWAYS on kernel.img
										// destroyed the working kernel before the replacement
										// existed, so a full or failing card left the machine with
										// a truncated image and nothing to boot. The write and the
										// close were both unchecked as well.
										const char* tempName = "kernel.new";
										bool written = false;

										if (FR_OK == f_open(&fp, tempName, FA_CREATE_ALWAYS | FA_WRITE))
										{
											bytes = 0;
											FRESULT wres = f_write(&fp, mem, (u32)filInfo.fsize, &bytes);
											FRESULT cres = f_close(&fp);
											written = (wres == FR_OK) && (cres == FR_OK) && (bytes == (u32)filInfo.fsize);
										}

										// Keep the old kernel until the new one is in
										// place. Deleting it first and then renaming
										// left nothing at all if the rename failed -
										// and the error path deleted the replacement
										// too, so a failure there was still an
										// unbootable card. Moving it aside instead
										// means the worst case is a machine that
										// needs kernel.bak renamed back by hand.
										const char* backupName = "kernel.bak";
										bool updated = false;

										if (written)
										{
											f_unlink(backupName);		// clear any stale backup

											if (f_rename(firmwareName, backupName) == FR_OK)
											{
												if (f_rename(tempName, firmwareName) == FR_OK)
												{
													// Keep kernel.bak rather than
													// deleting it. It costs one
													// kernel of card space and is
													// the only way back if the new
													// image turns out not to boot -
													// at which point there is no
													// working machine to fix it
													// from. The next update
													// replaces it.
													updated = true;
												}
												else
												{
													// Put the working kernel back.
													f_rename(backupName, firmwareName);
												}
											}
										}

										if (updated)
										{
											DEBUG_LOG("firmware: updated %s\r\n", firmwareName);
										}
										else
										{
											f_unlink(tempName);
											DEBUG_LOG("firmware: update failed, keeping the existing kernel\r\n");
											snprintf(tempBuffer, tempBufferSize, "Firmware update FAILED.\r\n");
											screen.PrintText(false, xpos, ypos, tempBuffer, COLOUR_WHITE, COLOUR_RED);
										}
									}
								}
							}
						}
					}
					else
					{
						DEBUG_LOG("failed to open file %s %d\r\n", firmwareName, (int)res);
					}
					free(mem);
				}
			}

			SwitchDrive("USB01:");
			f_chdir(cwd);
		}
	}
#endif
}

void DisplayMessage(int x, int y, bool LCD, const char* message, u32 textColour, u32 backgroundColour)
{
#if not defined(EXPERIMENTALZERO)
	char buffer[256] = { 0 };

	if (!LCD)
	{
		x = screen.ScaleX(x);
		y = screen.ScaleY(y);

		screen.PrintText(false, x, y, (char*)message, textColour, backgroundColour);
	}
	else if (screenLCD)
	{
		RGBA BkColour = RGBA(0, 0, 0, 0xFF);

		core0RefreshingScreen.Acquire();

		screenLCD->Clear(BkColour);
		screenLCD->PrintText(false, x, y, (char*)message, textColour, backgroundColour);
		screenLCD->SwapBuffers();

		core0RefreshingScreen.Release();
	}
#else
	RGBA BkColour = RGBA(0, 0, 0, 0xFF);

	screenLCD->Clear(BkColour);
	screenLCD->PrintText(false, x, y, (char*)message, textColour, backgroundColour);
	screenLCD->SwapBuffers();

#endif
}

extern "C"
{
	void kernel_main(unsigned int r0, unsigned int r1, unsigned int atags)
	{
		FRESULT res;
		FATFS fileSystemSD;
		FATFS fileSystemUSB[16];

		m_EMMC.Initialize();

#if not defined(EXPERIMENTALZERO)
		RPI_AuxMiniUartInit(115200, 8);
#endif

		disk_setEMM(&m_EMMC);
		f_mount(&fileSystemSD, "SD:", 1);

		LoadOptions();

		InitialiseHardware();
		enable_MMU_and_IDCaches();
		_enable_unaligned_access();

		write32(ARM_GPIO_GPCLR0, 0xFFFFFFFF);

		DisplayLogo();

		InitialiseLCD();
#if not defined(EXPERIMENTALZERO)
		int y_pos = 184;
		snprintf(tempBuffer, tempBufferSize, "Copyright(C) 2018 Stephen White");
		screen.PrintText(false, 0, y_pos+=16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
		snprintf(tempBuffer, tempBufferSize, "This program comes with ABSOLUTELY NO WARRANTY.");
		screen.PrintText(false, 0, y_pos+=16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);
		snprintf(tempBuffer, tempBufferSize, "This is free software, and you are welcome to redistribute it.");
		screen.PrintText(false, 0, y_pos+=16, tempBuffer, COLOUR_WHITE, COLOUR_BLACK);

		if (options.I2CScan())
			DisplayI2CScan(y_pos+=32);

		if (options.ShowOptions())
			DisplayOptions(y_pos+=32);

#endif
		//if (!options.QuickBoot())
			//IEC_Bus::WaitMicroSeconds(3 * 1000000);

		InterruptSystemInitialize();
#if not defined(EXPERIMENTALZERO)
		TimerSystemInitialize();

		USPiInitialize();

		DEBUG_LOG("\r\n");

		numberOfUSBMassStorageDevices = USPiMassStorageDeviceAvailable();
		DEBUG_LOG("%d USB Mass Storage Devices found\r\n", numberOfUSBMassStorageDevices);

		USBKeyboardDetected = USPiKeyboardAvailable();
		if (!USBKeyboardDetected)
			DEBUG_LOG("Keyboard not found\r\n");
		else
			DEBUG_LOG("Keyboard found\r\n");

		//if (!USPiMouseAvailable())
		//	DEBUG_LOG("Mouse not found\r\n");
		//else
		//	DEBUG_LOG("Mouse found\r\n");

		keyboard = new Keyboard();
#endif
		inputMappings = new InputMappings();
		//USPiMouseRegisterStatusHandler(MouseHandler);


		CheckOptions();

		IEC_Bus::SetSplitIECLines(options.SplitIECLines());
		IEC_Bus::SetInvertIECInputs(options.InvertIECInputs());
		IEC_Bus::SetInvertIECOutputs(options.InvertIECOutputs());
		IEC_Bus::SetIgnoreReset(options.IgnoreReset());
		IEC_Bus::SetAtnOutGPIO(options.GetCMDHDAtnOutGPIO());
#if not defined(EXPERIMENTALZERO)
		for (int USBDriveIndex = 0; USBDriveIndex < numberOfUSBMassStorageDevices; ++USBDriveIndex)
		{
			char USBDriveId[16];
			disk_setUSB(USBDriveIndex);
			sprintf(USBDriveId, "USB%02d:", USBDriveIndex + 1);
			res = f_mount(&fileSystemUSB[USBDriveIndex], USBDriveId, 1);
		}
		if (numberOfUSBMassStorageDevices > 0)
		{
			if (SwitchDrive("USB01:"))
				UpdateFirmwareToSD();
		}
#endif
		ChangeToImageFolder();



		IEC_Bus::Initialise();
		if (screenLCD)
			screenLCD->ClearInit(0);

#ifdef HAS_MULTICORE
		start_core(3, _spin_core);
		start_core(2, _spin_core);
#ifdef USE_MULTICORE
		start_core(1, _init_core);
		UpdateScreen();		// core0 now loops here where it will handle interrupts and passively update the screen.
		while (1);
#else
		start_core(1, _spin_core);
#endif
#endif
#ifndef USE_MULTICORE
		emulator();	// If only one core the emulator runs on it now.
#endif
	}
}

