#include "harness.h"
#include "iec_bus.h"
#include "shims/fakegpio.h"

void RunIecTests()
{
	static m6522 via;
	via.Reset();
	IEC_Bus::SetSplitIECLines(true);
	IEC_Bus::SetInvertIECInputs(false);
	IEC_Bus::SetIgnoreReset(false);
	IEC_Bus::SetAtnOutGPIO(0);
	IEC_Bus::VIA = &via;
	IEC_Bus::port = via.GetPortB();
	via.GetPortB()->SetPortOut(0, IEC_Bus::PortB_OnPortOut);
	via.GetPortB()->SetDirection(0x1a);
	via.GetPortB()->SetOutput(0);
	FakeGPIO::levels = ~0u;
	IEC_Bus::ReadEmulationModeCMDHD();

	TEST_CASE("trimmed sample updates port inputs without resampling fast-serial DATA/SRQ");
	FakeGPIO::levels &= ~((1u << PIGPIO_IN_DATA) | (1u << PIGPIO_IN_CLOCK) | (1u << PIGPIO_IN_SRQ));
	IEC_Bus::ReadBusInputsCMDHD();
	CHECK_EQ(via.GetPortB()->GetInput() & 5, 5);
	CHECK(!IEC_Bus::GetPI_Data());
	CHECK(!IEC_Bus::GetPI_SRQ());

	TEST_CASE("released DATA remains guarded until the next full sample");
	via.GetPortB()->SetOutput(2);
	IEC_Bus::ReadEmulationModeCMDHD();
	via.GetPortB()->SetOutput(0);
	FakeGPIO::levels = ~0u;
	IEC_Bus::ReadBusInputsCMDHD();
	CHECK(via.GetPortB()->GetInput() & 1);
	IEC_Bus::ReadEmulationModeCMDHD();
	CHECK_EQ(via.GetPortB()->GetInput() & 1, 0);

	TEST_CASE("reset sampling stays live without an attached VIA");
	IEC_Bus::VIA = 0; IEC_Bus::port = 0;
	FakeGPIO::levels &= ~(1u << PIGPIO_IN_RESET);
	IEC_Bus::ReadEmulationModeCMDHD(); CHECK(IEC_Bus::IsReset());
	FakeGPIO::levels = ~0u;
	IEC_Bus::ReadEmulationModeCMDHD(); CHECK(!IEC_Bus::IsReset());
	IEC_Bus::VIA = &via; IEC_Bus::port = via.GetPortB();

	TEST_CASE("fast serial SRQ reaches the pin with the right polarity");
	for (int invert = 0; invert < 2; ++invert)
	{
		IEC_Bus::SetInvertIECOutputs(invert != 0);
		IEC_Bus::SetFastSerialSRQ(false);
		FakeGPIO::writes.clear();
		// Asserting SRQ drives the pin high through an inverting buffer and
		// low through a non inverting one - the same mapping the periodic
		// RefreshOutsCMDHD() uses.
		IEC_Bus::SetFastSerialSRQ(true);
		CHECK_EQ(FakeGPIO::writes.size(), 1);
		CHECK_EQ(FakeGPIO::writes.back().address, invert ? ARM_GPIO_GPSET0 : ARM_GPIO_GPCLR0);
		CHECK_EQ(FakeGPIO::writes.back().value, 1u << PIGPIO_OUT_SRQ);
		FakeGPIO::writes.clear();
		IEC_Bus::SetFastSerialSRQ(true);	// unchanged: must not touch the pin
		CHECK(FakeGPIO::writes.empty());
		IEC_Bus::SetFastSerialSRQ(false);
		CHECK_EQ(FakeGPIO::writes.back().address, invert ? ARM_GPIO_GPCLR0 : ARM_GPIO_GPSET0);
	}

	TEST_CASE("fast serial DATA ORs with PB1 instead of overwriting it");
	IEC_Bus::SetInvertIECOutputs(true);
	// PB1 asserted (VIA_Data true). The fast serial driver releasing its bit
	// must NOT release DATA - on the real drive both pull it open collector.
	via.GetPortB()->SetOutput(2);
	CHECK(IEC_Bus::IsDataSetToOut());
	IEC_Bus::SetFastSerialData(false);
	CHECK(IEC_Bus::IsDataSetToOut());
	// With PB1 released, the fast serial bit alone decides DATA.
	via.GetPortB()->SetOutput(0);
	IEC_Bus::SetFastSerialData(true);
	CHECK(IEC_Bus::IsDataSetToOut());
	IEC_Bus::SetFastSerialData(false);
	CHECK(!IEC_Bus::IsDataSetToOut());

	TEST_CASE("EndFastSerialOut hands DATA back to PB1 and releases SRQ");
	via.GetPortB()->SetOutput(2);		// PB1 asserted
	IEC_Bus::SetFastSerialSRQ(true);
	IEC_Bus::EndFastSerialOut();
	CHECK(IEC_Bus::IsDataSetToOut());	// still PB1's
	FakeGPIO::writes.clear();
	IEC_Bus::SetFastSerialSRQ(true);	// SRQ was genuinely released, so this moves it
	CHECK(!FakeGPIO::writes.empty());
	via.GetPortB()->SetOutput(0);
	IEC_Bus::EndFastSerialOut();
	CHECK(!IEC_Bus::IsDataSetToOut());

	IEC_Bus::VIA = 0; IEC_Bus::port = 0;
}
