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

#ifndef IEC_BUS_H
#define IEC_BUS_H

#include "defs.h"
#include "debug.h"
#include "m6522.h"

#include "rpi-gpio.h"
#if !defined (__CIRCLE__)
#include "rpihardware.h"
#endif

#if defined (__CIRCLE__)
using namespace CMD_6522;
#if defined(__CIRCLE__)
extern unsigned out_pr1;
#else
const unsigned out_pr1 = 0;
#endif
namespace CMD
{
#endif /* defined (__CIRCLE__) */	

#define INPUT_BUTTON_DEBOUNCE_THRESHOLD 20000
#define INPUT_BUTTON_REPEAT_THRESHOLD 460000

/* moved to variables in InputMapping
#define INPUT_BUTTON_ENTER 0
#define INPUT_BUTTON_UP 1
#define INPUT_BUTTON_DOWN 2
#define INPUT_BUTTON_BACK 3
#define INPUT_BUTTON_INSERT 4
*/

// DIN ATN is inverted and then connected to pb7 and ca1
//	- also input to xor with ATNAout pb4
//		- output of xor is inverted and connected to DIN pin 5 DATAout (OC so can only pull low)
// VIA ATNin pb7 input to xor
// VIA ATNin ca1 output from inverted DIN 3 ATN
// DIN DATA is inverted and then connected to pb1
// VIA DATAin pb0 output from inverted DIN 5 DATA
// VIA DATAout pb1 inverted and then connected to DIN DATA
// DIN CLK is inverted and then connected to pb2
// VIA CLKin pb2 output from inverted DIN 4 CLK
// VIA CLKout pb3 inverted and then connected to DIN CLK

// $1800
// PB 0		data in
// PB 1		data out
// PB 2		clock in
// PB 3		clock out
// PB 4		ATNA
// PB 5,6	device address
// PB 7,CA1	ATN IN

// If ATN and ATNA are out of sync
//	- VIA's DATA IN will automatically set high and hence the DATA line will be pulled low (activated)
// If ATN and ATNA are in sync
//	- the output from the XOR gate will be low and the output of its inverter will go high
//	- when this occurs the DATA line must be still able to be pulled low via the PC or VIA's inverted PB1 (DATA OUT)
//
// Therefore in the same vein if PB7 is set to output it could cause the input of the XOR to be pulled low
//

// NOTE ABOUT SRQ
// SRQ is a little bit different.
// The 1581 does not pull it high. Only the 128 pulls it high.
// 
#if defined(HAS_40PINS)
enum PIGPIO
{
	// Original Non-split lines
	PIGPIO_ATN = 2,			// 3
	PIGPIO_CLOCK = 17,		// 11
	PIGPIO_DATA = 18,		// 12
	PIGPIO_SRQ = 19,		// 35
	PIGPIO_RESET = 3,		// 5


	// Pinout for those that want to split the lines (and the common ones like buttons, sound and LED)
	// 0 IDSC			//28
	// 1 IDSD			//27
	// 2 I2C_SDA		//3
	// 3 I2C_CLK		//5
	PIGPIO_IN_BUTTON4 = 4,	// 07 Common
	PIGPIO_IN_BUTTON5 = 5,	// 29 Common
	//PIGPIO_OUT_RESET = 6,	// 31 
	PIGPIO_OUT_SPI0_RS = 6,	// 31 
	// 7 SPI0_CS1		//26
	// 8 SPI0_CS0		//24
	// 9 SPI0_MISO		//21
	// 10 SPI0_MOSI		//19
	// 11 SPI0_CLK		//23
	PIGPIO_OUT_ATN = 12,	// 32
	PIGPIO_OUT_SOUND = 13,	// 33 Common
	// 14 TX			//8
	// 15 RX			//10
	PIGPIO_OUT_LED = 16,	// 36 Common
	PIGPIO_OUT_CLOCK = 17,	// 11
	PIGPIO_OUT_DATA = 18,	// 12
	PIGPIO_OUT_SRQ = 19,	// 35
	PIGPIO_IN_RESET = 20,	// 38
	PIGPIO_IN_SRQ = 21,		// 40
	PIGPIO_IN_BUTTON2 = 22,	// 15 Common
	PIGPIO_IN_BUTTON3 = 23,	// 16 Common
	PIGPIO_IN_ATN = 24,		// 18
	PIGPIO_IN_DATA = 25,	// 22
	PIGPIO_IN_CLOCK = 26,	// 37
	PIGPIO_IN_BUTTON1 = 27	// 13 Common
};
#else
//Added GPIO bindings for Raspberry Pi 1B Rev 1/2 (only 26 I/O ports)
enum PIGPIO
{
	// Original Non-split lines
	// Raspberry Pi 1B Rev 2 has GPIO0/1 in place of GPIO2/3
#if defined(RPI1BREV1)	
	PIGPIO_ATN = 0,			// 3
	PIGPIO_RESET = 1,		// 5
#else
	PIGPIO_ATN = 2,			// 3
	PIGPIO_RESET = 3,		// 5
#endif
	PIGPIO_CLOCK = 17,		// 11
	PIGPIO_DATA = 18,		// 12
	PIGPIO_SRQ = 19,		// 35  not connected yet

	// Pinout for those that want to split the lines (and the common ones like buttons, sound and LED)
	// Funktion = 	GPIO	// Hardware PIN
	// 0 IDSC				// 28
	// 1 IDSD				// 27
	// 2 I2C_SDA			// 3
	// 3 I2C_CLK			// 5
	PIGPIO_IN_BUTTON4 = 4,	// 07 Common
	//GPIO = 5,				// 29 Common
	//PIGPIO_OUT_RESET = 6,	// 31
	PIGPIO_OUT_SPI0_RS = 6,	// 31 not connected yet
	// 7 SPI0_CS1			// 26
	PIGPIO_IN_BUTTON5 =  9,	// 21
	PIGPIO_IN_RESET = 20,	// 38
	PIGPIO_IN_CLOCK = 10,	// 19
	PIGPIO_OUT_LED = 7,	    // 26
	PIGPIO_OUT_ATN = 12,	// 32 not connected yet
	PIGPIO_OUT_SOUND = 11,  // 23
	// 14 TX				// 8
	// 15 RX  				// 10
	//GPIO = 16,			// 36 Common
	PIGPIO_OUT_CLOCK = 17,	// 11
	PIGPIO_OUT_DATA = 18,	// 12
	PIGPIO_OUT_SRQ = 19,	// 35 not connected yet
	//GPIO 20,				// 38
	PIGPIO_IN_SRQ = 21,		// 40 not connected yet
	PIGPIO_IN_BUTTON2 = 22,	// 15 Common
	PIGPIO_IN_BUTTON3 = 23,	// 16 Common
	PIGPIO_IN_ATN = 24,		// 18
	PIGPIO_IN_DATA = 25,	// 22
	//GPIO 26,				// 37
#if defined(RPI1BREV1)
	PIGPIO_IN_BUTTON1 = 21	// 13 Common
#else
	PIGPIO_IN_BUTTON1 = 27	// 13 Common
#endif
};
#endif



enum PIGPIOMasks
{
	// Non-split lines
	//PIGPIO_MASK_IN_ATN = 1 << PIGPIO_ATN,
	//PIGPIO_MASK_IN_DATA = 1 << PIGPIO_DATA,
	//PIGPIO_MASK_IN_CLOCK = 1 << PIGPIO_CLOCK,
	//PIGPIO_MASK_IN_SRQ = 1 << PIGPIO_SRQ,
	//PIGPIO_MASK_IN_RESET = 1 << PIGPIO_RESET,

	// Split lines
	//PIGPIO_MASK_IN_ATN = 1 << PIGPIO_IN_ATN,
	//PIGPIO_MASK_IN_DATA = 1 << PIGPIO_IN_DATA,
	//PIGPIO_MASK_IN_CLOCK = 1 << PIGPIO_IN_CLOCK,
	//PIGPIO_MASK_IN_SRQ = 1 << PIGPIO_IN_SRQ,
	//PIGPIO_MASK_IN_RESET = 1 << PIGPIO_IN_RESET,

	PIGPIO_MASK_IN_BUTTON1 = 1 << PIGPIO_IN_BUTTON1,
	PIGPIO_MASK_IN_BUTTON2 = 1 << PIGPIO_IN_BUTTON2,
	PIGPIO_MASK_IN_BUTTON3 = 1 << PIGPIO_IN_BUTTON3,
	PIGPIO_MASK_IN_BUTTON4 = 1 << PIGPIO_IN_BUTTON4,
	PIGPIO_MASK_IN_BUTTON5 = 1 << PIGPIO_IN_BUTTON5,
	PIGPIO_MASK_ANY_BUTTON = PIGPIO_MASK_IN_BUTTON1 | PIGPIO_MASK_IN_BUTTON2 | PIGPIO_MASK_IN_BUTTON3 | PIGPIO_MASK_IN_BUTTON4 | PIGPIO_MASK_IN_BUTTON5
};

static const unsigned ButtonPinFlags[5] = { PIGPIO_MASK_IN_BUTTON1, PIGPIO_MASK_IN_BUTTON2, PIGPIO_MASK_IN_BUTTON3, PIGPIO_MASK_IN_BUTTON4, PIGPIO_MASK_IN_BUTTON5 };

///////////////////////////////////////////////////////////////////////////////////////////////
// Original Non-split lines
///////////////////////////////////////////////////////////////////////////////////////////////
// I kind of stuffed up selecting what pins should be what.
// Originally I wanted the hardware interface to be as simple as possible and was focused on all the connections down one end of the Pi header.
// Also, originally I was only worried about ATN, DATA, CLOCK and RESET. Buttons were optional. With DATA and CLOCK only needing to go output.
// With hindsight (now wanting to support NIBTools ATN should have been put in the same pin group as DATA and CLOCK);
// This now requires 2 GPIO writes as PIN2 is in SEL0 and pins 17 and 18 are in SEL1.
//GPFSEL0
//	9	8	7	6	5	4	3	2	1	0
// 000 000 000 000 000 000 000 001 000 000
// To support NIBTools ATN can be made an output as well
static const u32 PI_OUTPUT_MASK_GPFSEL0 = ~((1 << (PIGPIO_ATN * 3)));
//GPFSEL1           RX  TX
//	19	18	17	16	15	14	13	12	11	10
// 000 001 001 000 000 000 000 000 000 000	(bits 21 and 24 for GPIO 17 and 18 as outputs)
//static const u32 PI_OUTPUT_MASK_GPFSEL1 = ~((1 << 21) | (1 << 24));
// 000 001 001 001 000 000 001 000 000 000	(bits 21 and 24 for GPIO 17 and 18 as outputs)
//static const u32 PI_OUTPUT_MASK_GPFSEL1 = ~((1 << ((PIGPIO_OUT_SOUND - 10) * 3)) | (1 << ((PIGPIO_OUT_LED - 10) * 3)) | (1 << ((PIGPIO_CLOCK - 10) * 3)) | (1 << ((PIGPIO_DATA - 10) * 3)));
static const u32 PI_OUTPUT_MASK_GPFSEL1 = ~((1 << ((PIGPIO_CLOCK - 10) * 3)) | (1 << ((PIGPIO_DATA - 10) * 3)));
///////////////////////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////////////////////
// Pinout for those that want to split the lines (and the common ones like buttons, sound and LED)
///////////////////////////////////////////////////////////////////////////////////////////////
// OUT (need 7)
//  CLK
//  DATA
//  SRQ
//  ATN
//  RST
//  LED
//  SND

// IN (need 10)
//  CLK
//  DATA
//  ATN
//  RST
//  SRQ 
//  BTN1
//  BTN2
//  BTN3
//  BTN4
//  BTN5

//GPFSEL0
//  S   S   S                    
//  P   P   P               I   I
//  I   I   I               2   2
//  0   0   0               C   C
//  M   C   C               S   S   I   I
//  I   E   E               C   D   D   D
//  S   0   1   W   R   R   L   A   S   S
//  O           RST B5  B4  1   1   D   C
//	9	8	7	6	5	4	3	2	1	0
//GPFSEL1
//                  RX  TX          S   S
//                  RX  TX          P   P
//                  RX  TX          I   I
//                  RX  TX          0   0
//                  RX  TX              M
//                  RX  TX          C   O
//  W   W   W   W   RX  TX  W   W   L   S
//  SRQ DTA CLK LED RX  TX  SND ATN K   I
//	19	18	17	16	15	14	13	12	11	10
//GPFSEL2
//  X   X                           
//  X   X                           
//  X   X                           
//  X   X                           
//  X   X                           
//  X   X                           
//  X   X   R   R   R   R    R   R  R   R 
//  X   X   B1  CLK DTA ATN B3  B2  SRQ RST  
//	29	28	27	26	25	24	23	22	21	20
// 000 000 000 000 000 000 000 000 000 000
///////////////////////////////////////////////////////////////////////////////////////////////

enum VIAPortPins
{
	VIAPORTPINS_DATAIN = 0x01,	//pb0
	VIAPORTPINS_DATAOUT = 0x02,	//pb1
	VIAPORTPINS_CLOCKIN = 0x04,	//pb2
	VIAPORTPINS_CLOCKOUT = 0x08,//pb3
	VIAPORTPINS_ATNAOUT = 0x10,	//pb4
	VIAPORTPINS_ATNOUT = 0x40,	//pb6 - CMD HD only. A 1541 uses pb5/pb6 as
								//device number jumpers, but the CMD HD keeps
								//its device number on disk, so CMD wired pb6
								//as an ATN *output*. HDOS asserts it (and
								//expects to see its own assertion back on CA1)
								//while performing the front panel SWAP.
	VIAPORTPINS_ATNIN = 0x80	//bp7
};

typedef bool(*CheckStatus)();

class IEC_Bus
{
public:
	static inline void Initialise(void)
	{
		volatile int index; // Force a real delay in the loop below.

		// Clear all outputs to 0
		write32(ARM_GPIO_GPCLR0, 0xFFFFFFFF);

		if (!splitIECLines)
		{
			// This means that when any pin is turn to output it will output a 0 and pull lines low (ie an activation state on the IEC bus)
			// Note: on the IEC bus you never output a 1 you simply tri state and it will be pulled up to a 1 (ie inactive state on the IEC bus) if no one else is pulling it low.

			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_SOUND, FS_OUTPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_LED, FS_OUTPUT);

			// Take a copy of GPFSEL1 now that the pin functions are set the way
			// this build wants them.
			//
			// RefreshIECOutsNow rewrites the whole register on this wiring -
			// that is how it drives DATA and CLOCK, by switching them between
			// input and output - and it builds the new value from this copy.
			// The copy was hard coded to 0 (the two lines above it that would
			// have filled it in were commented out), so every refresh wrote
			// zeroes into the function bits of GPIO 10-19 and put SOUND (13),
			// LED (16) and the UART pins back to input, undoing the two calls
			// immediately above. The activity LED and the sound output have
			// therefore never worked on non split wiring.
			myOutsGPFSEL1 = read32(ARM_GPIO_GPFSEL1);
		}
		else
		{
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_BUTTON4, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_BUTTON5, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_RESET, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_SRQ, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_BUTTON2, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_BUTTON3, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_ATN, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_DATA, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_CLOCK, FS_INPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_IN_BUTTON1, FS_INPUT);


			//RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_RESET, FS_OUTPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_SPI0_RS, FS_OUTPUT);
			
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_ATN, FS_OUTPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_SOUND, FS_OUTPUT);
			// Note: the ATN output pin is deliberately NOT configured here. It
			// is open collector and idles as an input (released); RefreshAtnOut
			// briefly turns it into an output to pull ATN low. See there.
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_LED, FS_OUTPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_CLOCK, FS_OUTPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_DATA, FS_OUTPUT);
			RPI_SetGpioPinFunction((rpi_gpio_pin_t)PIGPIO_OUT_SRQ, FS_OUTPUT);
		}
	
#if not defined(EXPERIMENTALZERO)
#if !defined (__CIRCLE__)
		// Set up audio.
		write32(CM_PWMDIV, CM_PASSWORD + 0x2000);
		write32(CM_PWMCTL, CM_PASSWORD + CM_ENAB + CM_SRC_OSCILLATOR);	// Use Default 100MHz Clock
		// Set PWM
		write32(PWM_RNG1, 0x1B4);	// 8bit 44100Hz Mono
		write32(PWM_RNG2, 0x1B4);
		write32(PWM_CTL, PWM_USEF2 + PWM_PWEN2 + PWM_USEF1 + PWM_PWEN1 + PWM_CLRF1);
#endif
#endif

		for (index = 0; index < buttonCount; ++index)
		{
			InputButton[index] = false;
			InputButtonPrev[index] = false;
			buttonPressed[index] = false;
			inputRepeatThreshold[index] = INPUT_BUTTON_REPEAT_THRESHOLD;
			inputRepeat[index] = 0;
			inputRepeatPrev[index] = 0;
		}

		// Enable the internal pullups for the input button pins using the method described in BCM2835-ARM-Peripherals manual.
		RPI_GpioBase->GPPUD = 2;
		for (index = 0; index < 150; ++index)
		{
		}
		RPI_GpioBase->GPPUDCLK0 = PIGPIO_MASK_IN_BUTTON1 | PIGPIO_MASK_IN_BUTTON2 | PIGPIO_MASK_IN_BUTTON3 | PIGPIO_MASK_IN_BUTTON4 | PIGPIO_MASK_IN_BUTTON5;
		for (index = 0; index < 150; ++index)
		{
		}
		RPI_GpioBase->GPPUD = 0;
		RPI_GpioBase->GPPUDCLK0 = 0;
	}

	static inline void LetSRQBePulledHigh()
	{
		SRQSetToOut = IEC_Bus::invertIECInputs;
		RefreshOutsCMDHD();
	}

#if defined(EXPERIMENTALZERO)
	static inline bool AnyButtonPressed()
	{
		return ((gplev0 & PIGPIO_MASK_ANY_BUTTON) != PIGPIO_MASK_ANY_BUTTON);
	}
#endif

	// Debounce/repeat timing here is measured in real elapsed microseconds
	// (via ARM_SYSTIMER_CLO), not in call count. INPUT_BUTTON_DEBOUNCE_THRESHOLD
	// and INPUT_BUTTON_REPEAT_THRESHOLD were written as raw counter increments
	// on the assumption that this is called about once per microsecond - true
	// for the CMD HD emulation loop (~1MHz), but the file browser's polling
	// loop calls this at a much slower and less consistent rate (it also does
	// directory scanning/screen drawing per iteration), so a normal press
	// never accumulated anywhere near 20000 *calls* and buttons appeared
	// completely unresponsive while browsing. Using elapsed time instead
	// makes the debounce feel the same regardless of which loop is calling
	// it.
	//
	// nowUs is passed in rather than read here: this runs once per button per
	// call of ReadGPIOUserInput(), and in emulation mode that is the ~1MHz
	// loop, which otherwise touches no system timer register at all. Reading
	// ARM_SYSTIMER_CLO is an uncached peripheral access, so sampling it once
	// for all five buttons keeps it off the per-button path - and gives every
	// button a consistent timestamp, which is marginally more correct too.
	//
	// The subtraction below is deliberately unsigned: ARM_SYSTIMER_CLO is the
	// low 32 bits of the 1MHz counter and wraps every ~71.6 minutes, and u32
	// wraparound makes the elapsed time come out right across that boundary.
	// It looks like a bug and is not - please leave it alone.
	static void UpdateButton(int index, unsigned gplev0, u32 nowUs)
	{
		bool inputcurrent = (gplev0 & ButtonPinFlags[index]) == 0;

		InputButtonPrev[index] = InputButton[index];
		inputRepeatPrev[index] = inputRepeat[index];

		if (inputcurrent)
		{
			if (!buttonPressed[index])
			{
				buttonPressed[index] = true;
				pressStartTime[index] = nowUs;		// start of this press streak
			}

			u32 heldUs = nowUs - pressStartTime[index];

			if (!InputButton[index] && heldUs >= INPUT_BUTTON_DEBOUNCE_THRESHOLD)
			{
				InputButton[index] = true;
				inputRepeatThreshold[index] = INPUT_BUTTON_DEBOUNCE_THRESHOLD + INPUT_BUTTON_REPEAT_THRESHOLD;
				inputRepeat[index]++;
			}

			if (InputButton[index] && heldUs >= inputRepeatThreshold[index])
			{
				inputRepeat[index]++;
				inputRepeatThreshold[index] += INPUT_BUTTON_REPEAT_THRESHOLD / inputRepeat[index];
			}
		}
		else
		{
			InputButton[index] = false;
			buttonPressed[index] = false;
			inputRepeatThreshold[index] = INPUT_BUTTON_REPEAT_THRESHOLD;
			inputRepeat[index] = 0;
			inputRepeatPrev[index] = 0;
		}
	}

	


	static void ReadBrowseMode(void);
	static void ReadGPIOUserInput(void);
	static void ReadEmulationModeCMDHD(void);

	static void WaitUntilReset(void)
	{
		unsigned gplev0;
		do
		{
			gplev0 = read32(ARM_GPIO_GPLEV0);
			Resetting = !ignoreReset && ((gplev0 & PIGPIO_MASK_IN_RESET) == \
				 (invertIECInputs ? PIGPIO_MASK_IN_RESET : 0));

			if (Resetting)
				IEC_Bus::WaitMicroSeconds(100);
		}
		while (Resetting);
	}

	// Out going
	static void PortB_OnPortOut(void* pUserData, unsigned char status);

	// Push only DATA and CLOCK to the physical pins right now, skipping SRQ,
	// LED, sound and ATN-out. This is called both from the once-per-loop
	// RefreshOutsCMDHD() below and - event-driven - from PortB_OnPortOut(),
	// so a CPU write to U10 ORB/DDRB reaches the wire inside the same
	// emulated cycle instead of waiting up to ~1us for the next periodic
	// refresh. That ~1us of slack was enough to occasionally misalign
	// GEOS's 2-bit-per-sample turbo protocol, whose symbol gaps run only
	// ~8-11us - so a whole microsecond of latency is a large fraction of one
	// symbol, and the receiver can sample the wrong half of a bit pair.
	static inline void RefreshIECOutsNow(void)
	{
		if (!splitIECLines)
		{
			unsigned outputs = 0;
#if defined(__CIRCLE__)
			// same pattern as in V1.25f, easier to add printer
			static const unsigned outlist[4] = {
				0,
				FS_OUTPUT << ((PIGPIO_DATA - 10) * 3),
				FS_OUTPUT << ((PIGPIO_CLOCK - 10) * 3),
				FS_OUTPUT << ((PIGPIO_DATA - 10) * 3) |
					FS_OUTPUT << ((PIGPIO_CLOCK - 10) * 3)};
			unsigned sel =
				AtnaDataSetToOut | DataSetToOut |
				(ClockSetToOut << 1) | out_pr1;

			write32(ARM_GPIO_GPFSEL1, (myOutsGPFSEL1 & PI_OUTPUT_MASK_GPFSEL1) | outlist[sel]);				
#else
			if (AtnaDataSetToOut || DataSetToOut) outputs |= (FS_OUTPUT << ((PIGPIO_DATA - 10) * 3));
			if (ClockSetToOut) outputs |= (FS_OUTPUT << ((PIGPIO_CLOCK - 10) * 3));

			unsigned nValue = (myOutsGPFSEL1 & PI_OUTPUT_MASK_GPFSEL1) | outputs;
			write32(ARM_GPIO_GPFSEL1, nValue);
#endif
			// A single GPFSEL1 write changes both lines at once, so the
			// ordering problem handled below cannot arise here. ATN out still
			// has to be refreshed though - it lives in a different GPFSEL
			// register and is driven the same way on split and non split
			// wiring alike.
			RefreshAtnOut();
			return;
		}

		// Kept in bus terms - asserted means "pulling the line low" - for as
		// long as possible. Which physical level that is depends on the
		// buffer: with an inverting one (7406, invertIECOutputs = 1) asserting
		// drives the pin high; with a non inverting one (7407) it drives it
		// low. Deciding the write order below in bus terms rather than pin
		// terms is what keeps this correct for both.
		unsigned assertBits = 0;
		unsigned releaseBits = 0;
#if defined(__CIRCLE__)
		if (AtnaDataSetToOut || DataSetToOut || (out_pr1 & 0x01)) assertBits |= 1 << PIGPIO_OUT_DATA;
		else releaseBits |= 1 << PIGPIO_OUT_DATA;

		if (ClockSetToOut || (out_pr1 & 0x02)) assertBits |= 1 << PIGPIO_OUT_CLOCK;
		else releaseBits |= 1 << PIGPIO_OUT_CLOCK;
#else
		if (AtnaDataSetToOut || DataSetToOut) assertBits |= 1 << PIGPIO_OUT_DATA;
		else releaseBits |= 1 << PIGPIO_OUT_DATA;

		if (ClockSetToOut) assertBits |= 1 << PIGPIO_OUT_CLOCK;
		else releaseBits |= 1 << PIGPIO_OUT_CLOCK;
#endif

		// GPSET0/GPCLR0 are two separate register writes, not one atomic
		// change. If this call moves one line from released to asserted and
		// the other from asserted to released at the same time, writing them
		// in the "wrong" order leaves a few-cycle window where the old level
		// of one line is combined with the new level of the other - exactly
		// the kind of transient a 2-bit-per-sample GEOS turbo read can latch
		// as a corrupted nibble. Release before assert only in that case; keep
		// the original assert-then-release order otherwise.
		bool newlyAsserted = (assertBits & ~oldAssertBits) != 0;
		bool newlyReleased = (releaseBits & ~oldReleaseBits) != 0;

		u32 assertReg = invertIECOutputs ? ARM_GPIO_GPSET0 : ARM_GPIO_GPCLR0;
		u32 releaseReg = invertIECOutputs ? ARM_GPIO_GPCLR0 : ARM_GPIO_GPSET0;

		if (newlyAsserted && newlyReleased)
		{
			write32(releaseReg, releaseBits);
			write32(assertReg, assertBits);
		}
		else
		{
			write32(assertReg, assertBits);
			write32(releaseReg, releaseBits);
		}

		oldAssertBits = assertBits;
		oldReleaseBits = releaseBits;

		// ATN out on this wiring too, so both configurations push it at the
		// same moment. The non split path above does it before returning, and
		// this one used to leave it for the next periodic RefreshOutsCMDHD -
		// so the event driven push that exists to get a change onto the wire
		// inside the current cycle applied to DATA and CLOCK but not to ATN,
		// for no stated reason. RefreshAtnOut only touches GPFSEL when the
		// state actually changes, so this costs nothing when it has not.
		RefreshAtnOut();
	}

	// Sample only DATA and CLOCK from the physical pins right now, skipping
	// ATN, SRQ, reset and buttons. This is called - event-driven - right
	// before the CPU's read of U10 ORB is resolved (see PiCMDHD::Read), in
	// addition to the once-per-loop ReadEmulationModeCMDHD() below, so a
	// transition that happened on the wire during the current emulated cycle
	// is visible to that same read instead of only showing up on the next
	// periodic sample. ATN is deliberately left alone here: its CA1
	// edge/ATNA-gate handling must stay on the periodic path only, or it can
	// double-fire - a full periodic-style refresh on every half-cycle was
	// tried first and broke BASIC LOAD for exactly that reason.
	//
	// The cost is that a single LDA ORB can now mix ages: pb0/pb2 come from
	// this sample while pb7 (ATN in) still holds whatever the last periodic
	// read saw, up to ~1us earlier. Real hardware takes all three off one pin
	// snapshot. Testing across GEOS 2.0, GDOS64 and WHEELS has not shown this
	// biting, but it is the first thing to suspect if an ATN handshake ever
	// desyncs here.
	static inline void SampleIECInsNow(void)
	{
		if (!port)
			return;

		unsigned lev = read32(ARM_GPIO_GPLEV0);

		if (AtnaDataSetToOut || DataSetToOut)
		{
			PI_Data = true;
			port->SetInput(VIAPORTPINS_DATAIN, true);	// simulate the read in software
		}
		else
		{
			bool DATAIn = (lev & PIGPIO_MASK_IN_DATA) == (invertIECInputs ? PIGPIO_MASK_IN_DATA : 0);
			PI_Data = DATAIn;
			port->SetInput(VIAPORTPINS_DATAIN, DATAIn);
		}

		if (ClockSetToOut)
		{
			PI_Clock = true;
			port->SetInput(VIAPORTPINS_CLOCKIN, true);	// simulate the read in software
		}
		else
		{
			bool CLOCKIn = (lev & PIGPIO_MASK_IN_CLOCK) == (invertIECInputs ? PIGPIO_MASK_IN_CLOCK : 0);
			PI_Clock = CLOCKIn;
			port->SetInput(VIAPORTPINS_CLOCKIN, CLOCKIn);
		}
	}

	// Refresh all outputs including SRQ (fast serial).
	static inline void RefreshOutsCMDHD(void)
	{
		unsigned set = 0;
		unsigned clear = 0;
		unsigned tmp;

		RefreshIECOutsNow();	// DATA/CLOCK, event-driven ordering-safe path

		if (splitIECLines)
		{
			if (SRQSetToOut) set |= 1 << PIGPIO_OUT_SRQ;	// fast clock is pulled high but we have an inverter in our hardware so to compensate we invert in software now
			else clear |= 1 << PIGPIO_OUT_SRQ;

			if (!invertIECOutputs) {
				tmp = set;
				set = clear;
				clear = tmp;
			}
		}

		if (OutputLED) set |= 1 << PIGPIO_OUT_LED;
		else clear |= 1 << PIGPIO_OUT_LED;

		if (OutputSound) set |= 1 << PIGPIO_OUT_SOUND;
		else clear |= 1 << PIGPIO_OUT_SOUND;

		write32(ARM_GPIO_GPSET0, set);
		write32(ARM_GPIO_GPCLR0, clear);
		
		// ATN out is handled by RefreshIECOutsNow above, on both wirings.
	}

	// The CMD HD can drive ATN itself (U10 pb6) while swapping device numbers,
	// which no Commodore floppy drive ever does. ATN is open collector, so the
	// pin is driven the same way Pi1541 drives the non split lines: its output
	// latch is always 0, so making it an output pulls the line low and making
	// it an input again releases it. That is safe on any wiring because the pin
	// is never driven high, so it cannot fight the host or another device.
	//
	// On a Pi1541io the ATN line reaches the Pi through a BSS138 bidirectional
	// level shifter, so the very pin used to read ATN (GPIO 24) can drive it
	// too - no board modification needed.
	static inline void RefreshAtnOut(void)
	{
		if (!atnOutGPIO)
			return;

		static bool lastAtnSetToOut = false;
		if (AtnSetToOut == lastAtnSetToOut)
			return;					// GPFSEL is shared, so only touch it on a change
		lastAtnSetToOut = AtnSetToOut;

		u32 reg = ARM_GPIO_GPFSEL0 + ((atnOutGPIO / 10) * 4);
		u32 shift = (atnOutGPIO % 10) * 3;
		u32 value = read32(reg) & ~(7 << shift);
		if (AtnSetToOut)
			value |= (FS_OUTPUT << shift);
		write32(reg, value);
	}

	static void WaitMicroSeconds(u32 amount)
	{
		u32 count;

		for (count = 0; count < amount; ++count)
		{
			unsigned before;
			unsigned after;
			// We try to update every micro second and use as a rough timer to count micro seconds
			before = read32(ARM_SYSTIMER_CLO);
			do
			{
				after = read32(ARM_SYSTIMER_CLO);
			} while (after == before);
		}
	}

	///////////////////////////////////////////////////////////////////////////////////////////////
	// Fast Serial
	// value = true pulls DATA low. The fast serial driver and PB1 both pull
	// DATA through open collector outputs, so they OR on the wire; this used to
	// overwrite DataSetToOut and so threw PB1's state away while sending.
	// Pushed to the pin straight away, like PortB_OnPortOut does.
	static inline void SetFastSerialData(bool value)
	{
		bool newValue = VIA_Data || value;
		if (DataSetToOut == newValue)
			return;
		DataSetToOut = newValue;
		RefreshIECOutsNow();
	}
	// value = true pulls SRQ low. Pushed to the pin straight away rather than
	// waiting for the once-per-loop RefreshOutsCMDHD().
	static inline void SetFastSerialSRQ(bool value)
	{
		if (SRQSetToOut == value)
			return;
		SRQSetToOut = value;
		RefreshSRQOutNow();
	}
	
	// The drive has turned the fast serial buffer back to input (U10 PB5).
	// Let go of SRQ and of DATA - only PB1 decides DATA from now on. Without
	// this both kept the last shifted out bit and clock level, and while
	// SRQSetToOut is set ReadEmulationModeCMDHD() does not even read the SRQ
	// pin, so CB1 never saw the host's next fast byte.
	static inline void EndFastSerialOut(void)
	{
		SRQSetToOut = false;
		DataSetToOut = VIA_Data;
		RefreshIECOutsNow();
		RefreshSRQOutNow();
	}

	static inline void RefreshSRQOutNow(void)
	{
		if (!splitIECLines)
			return;		// there is no SRQ output on non split wiring
		// Same mapping as RefreshOutsCMDHD(): with an inverting buffer
		// asserting drives the pin high, with a non inverting one low.
		if (SRQSetToOut == invertIECOutputs)
			write32(ARM_GPIO_GPSET0, 1 << PIGPIO_OUT_SRQ);
		else
			write32(ARM_GPIO_GPCLR0, 1 << PIGPIO_OUT_SRQ);
	}


	static inline bool GetPI_SRQ() { return PI_SRQ; }
	static inline bool GetPI_Atn() { return PI_Atn; }
	static inline bool IsAtnAsserted() { return PI_Atn; }
	static inline bool IsAtnReleased() { return !PI_Atn; }
	static inline bool GetPI_Data() { return PI_Data; }
	static inline bool IsDataAsserted() { return PI_Data; }
	static inline bool IsDataReleased() { return !PI_Data; }
	static inline bool GetPI_Clock() { return PI_Clock; }
	static inline bool IsClockAsserted() { return PI_Clock; }
	static inline bool IsClockReleased() { return !PI_Clock; }
	static inline bool GetPI_Reset() { return PI_Reset; }
	static inline bool IsDataSetToOut() { return DataSetToOut; }
	//static inline bool IsAtnaDataSetToOut() { return AtnaDataSetToOut; }
	static inline bool IsClockSetToOut() { return ClockSetToOut; }
	static inline bool IsAtnSetToOut() { return AtnSetToOut; }
	static inline bool IsReset() { return Resetting; }

	static inline void WaitWhileAtnAsserted()
	{
		while (IsAtnAsserted())
		{
			ReadBrowseMode();
		}
	}
	///////////////////////////////////////////////////////////////////////////////////////////////

	static inline void SetSplitIECLines(bool value)
	{
		splitIECLines = value;
		if (splitIECLines)
		{
			PIGPIO_MASK_IN_ATN = 1 << PIGPIO_IN_ATN;
			PIGPIO_MASK_IN_DATA = 1 << PIGPIO_IN_DATA;
			PIGPIO_MASK_IN_CLOCK = 1 << PIGPIO_IN_CLOCK;
			PIGPIO_MASK_IN_SRQ = 1 << PIGPIO_IN_SRQ;
			PIGPIO_MASK_IN_RESET = 1 << PIGPIO_IN_RESET;
		}
	}

	static inline void SetInvertIECInputs(bool value) 
	{
		invertIECInputs = value;
		if (value)
		{
			PI_Atn = !PI_Atn;
			PI_Data = !PI_Data;
			PI_Clock = !PI_Clock;
			PI_SRQ = !PI_SRQ;
			PI_Reset = !PI_Reset;
		}
	}

	static inline void SetInvertIECOutputs(bool value)
	{
		invertIECOutputs = value;
	}

	static inline void SetIgnoreReset(bool value)
	{
		ignoreReset = value;
	}

	// Which GPIO drives the IEC ATN line, so the emulated CMD HD can take
	// control of the bus while swapping device numbers. Board specific; 0
	// disables it (the drive then simply never drives ATN).
	static inline void SetAtnOutGPIO(u32 gpio)
	{
		// Range check it here, once, rather than trusting options.txt.
		// RefreshAtnOut turns this straight into a register address -
		// ARM_GPIO_GPFSEL0 + (gpio / 10) * 4 - so a typo like 240 in the
		// config file walks out of the GPIO bank entirely and starts
		// read-modify-writing whatever peripheral registers happen to follow.
		// The BCM283x has GPIO 0-53; anything else disables the function,
		// which is what 0 already means.
		atnOutGPIO = (gpio <= 53) ? gpio : 0;
	}

	// CA1 input ATN
	// If CA1 is ever set to output
	//	- CA1 will start to drive pb7
	static m6522* VIA;
	static IOPort* port;

	static void Reset(void);

	static bool GetInputButtonPressed(int buttonIndex) { return InputButton[buttonIndex] && !InputButtonPrev[buttonIndex]; }
	static bool GetInputButtonReleased(int buttonIndex) { return InputButton[buttonIndex] == false; }
	static bool GetInputButton(int buttonIndex) { return InputButton[buttonIndex]; }
	static bool GetInputButtonRepeating(int buttonIndex) { return inputRepeat[buttonIndex] != inputRepeatPrev[buttonIndex]; }
	static bool GetInputButtonHeld(int buttonIndex) { return inputRepeatThreshold[buttonIndex] >= INPUT_BUTTON_DEBOUNCE_THRESHOLD + (INPUT_BUTTON_REPEAT_THRESHOLD * 2); }

	static bool OutputLED;
	static bool OutputSound;

private:
	// Previous DATA/CLOCK state in bus terms (asserted = pulling low), not raw
	// pin levels - see RefreshIECOutsNow(). Only ever covers PIGPIO_OUT_DATA
	// and PIGPIO_OUT_CLOCK; nothing else writes them.
	static u32 oldReleaseBits;
	static u32 oldAssertBits;

	static bool splitIECLines;
	static bool invertIECInputs;
	static bool invertIECOutputs;
	static bool ignoreReset;

	static u32 PIGPIO_MASK_IN_ATN;
	static u32 PIGPIO_MASK_IN_DATA;
	static u32 PIGPIO_MASK_IN_CLOCK;
	static u32 PIGPIO_MASK_IN_SRQ;
	static u32 PIGPIO_MASK_IN_RESET;

	static u32 emulationModeCheckButtonIndex;

	static unsigned gplev0;

	static bool PI_Atn;
	static bool PI_Data;
	static bool PI_Clock;
	static bool PI_SRQ;
	static bool PI_Reset;

	static bool VIA_Atna;
	static bool VIA_Data;
	static bool VIA_Clock;

	static bool DataSetToOut;
	static bool AtnaDataSetToOut;
	static bool ClockSetToOut;
	static bool SRQSetToOut;
	static bool AtnSetToOut;
	static u32 atnOutGPIO;		// 0 = the drive cannot drive ATN
	static bool Resetting;

	static int buttonCount;

	static u32 myOutsGPFSEL0;
	static u32 myOutsGPFSEL1;
	static bool InputButton[5];
	static bool InputButtonPrev[5];
	// True while the button reads pressed, so UpdateButton can tell the first
	// call of a press streak (when pressStartTime is stamped) from the rest.
	static bool buttonPressed[5];
	static u32 inputRepeatThreshold[5];
	static u32 inputRepeat[5];
	static u32 inputRepeatPrev[5];
	static u32 pressStartTime[5];

};
#if defined (__CIRCLE__)
} /* namespace CMD */
#endif

#endif /* IEC_BUS_H */
