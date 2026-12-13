#include "harness.h"
#include "rtc72421.h"

void RunRtcTests()
{
	RTC72421 rtc;
	u8 s, m, h, d, mo, y, wd;

	TEST_CASE("a saved calendar survives a round trip");
	CHECK(rtc.SetDateTime(45, 30, 13, 29, 2, 24, 4));	// 2024-02-29, a leap day
	rtc.GetDateTime(s, m, h, d, mo, y, wd);
	CHECK_EQ(s, 45); CHECK_EQ(m, 30); CHECK_EQ(h, 13);
	CHECK_EQ(d, 29); CHECK_EQ(mo, 2); CHECK_EQ(y, 24); CHECK_EQ(wd, 4);

	TEST_CASE("the day is checked against the month, at both ends");
	CHECK(!rtc.SetDateTime(0, 0, 0, 29, 2, 25, 0));		// 2025 is not a leap year
	CHECK(rtc.SetDateTime(0, 0, 0, 28, 2, 25, 0));
	CHECK(!rtc.SetDateTime(0, 0, 0, 31, 4, 26, 0));		// April has 30
	CHECK(rtc.SetDateTime(0, 0, 0, 30, 4, 26, 0));
	CHECK(!rtc.SetDateTime(0, 0, 0, 0, 1, 26, 0));		// day 0 does not exist
	CHECK(rtc.SetDateTime(0, 0, 0, 31, 1, 26, 0));

	TEST_CASE("out of range fields are rejected, not clamped");
	// A file that does not parse cleanly is more likely damaged than nearly
	// right, so the clock must keep what it had rather than take half of it.
	CHECK(rtc.SetDateTime(0, 0, 0, 15, 6, 26, 1));
	CHECK(!rtc.SetDateTime(60, 0, 0, 1, 1, 26, 0));		// seconds
	CHECK(!rtc.SetDateTime(0, 60, 0, 1, 1, 26, 0));		// minutes
	CHECK(!rtc.SetDateTime(0, 0, 24, 1, 1, 26, 0));		// hours
	CHECK(!rtc.SetDateTime(0, 0, 0, 1, 0, 26, 0));		// month 0
	CHECK(!rtc.SetDateTime(0, 0, 0, 1, 13, 26, 0));		// month 13
	CHECK(!rtc.SetDateTime(0, 0, 0, 1, 1, 100, 0));		// year is two digits
	CHECK(!rtc.SetDateTime(0, 0, 0, 1, 1, 26, 7));		// weekday 0-6
	rtc.GetDateTime(s, m, h, d, mo, y, wd);
	CHECK_EQ(d, 15); CHECK_EQ(mo, 6); CHECK_EQ(y, 26); CHECK_EQ(wd, 1);

	TEST_CASE("a guest write to the calendar is reported once");
	rtc.Reset();
	CHECK(!rtc.TakeTimeWasSet());
	rtc.Write(0x2, 5);					// minutes - the user setting the clock
	CHECK(rtc.TakeTimeWasSet());
	CHECK(!rtc.TakeTimeWasSet());		// reading it clears it

	TEST_CASE("writing a control register is not setting the clock");
	// D, E and F are control. Persisting on those would write the card every
	// time HDOS touched the chip, which it does constantly.
	rtc.Reset();
	rtc.Write(0xd, 0);
	rtc.Write(0xe, 0);
	rtc.Write(0xf, 4);
	CHECK(!rtc.TakeTimeWasSet());
	rtc.Write(0xc, 3);					// weekday is still the calendar
	CHECK(rtc.TakeTimeWasSet());
}
