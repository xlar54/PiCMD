#include "harness.h"

void RunScsiCacheTests();
void RunScsiPhysicalReadTests();

void RunViaTests();
void RunIecTests();
void RunOptionsTests();
void RunRtcTests();
void RunStartupImageTests();
void RunLoopTimingTests();

int main()
{
	RunViaTests();
	RunLoopTimingTests();
	RunIecTests();
	RunOptionsTests();
	RunRtcTests();
	RunStartupImageTests();
	RunScsiCacheTests();
	RunScsiPhysicalReadTests();
	return Harness::Summary();
}
