#include "harness.h"

void RunScsiCacheTests();
void RunScsiPhysicalReadTests();

void RunViaTests();
void RunIecTests();
void RunOptionsTests();
void RunStartupImageTests();
void RunLoopTimingTests();

int main()
{
	RunViaTests();
	RunLoopTimingTests();
	RunIecTests();
	RunOptionsTests();
	RunStartupImageTests();
	RunScsiCacheTests();
	RunScsiPhysicalReadTests();
	return Harness::Summary();
}
