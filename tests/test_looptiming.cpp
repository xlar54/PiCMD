#include "harness.h"
#include "looptiming.h"

void RunLoopTimingTests()
{
    LoopTimingStats s = {};
    TEST_CASE("loop diagnostics separate housekeeping and GEOS address window");
    s.Observe(10, 11, false, 0x0372);
    s.Observe(11, 14, true, 0x039c);
    s.Observe(14, 21, false, 0x0400);
    CHECK_EQ(s.bucket[0].loops, 2);
    CHECK_EQ(s.bucket[0].overruns, 1);
    CHECK_EQ(s.bucket[0].geosLoops, 1);
    CHECK_EQ(s.bucket[0].geosOverruns, 0);
    CHECK_EQ(s.bucket[0].maxPC, 0x0400);
    CHECK_EQ(s.bucket[1].loops, 1);
    CHECK_EQ(s.bucket[1].geosOverruns, 1);
    CHECK_EQ(s.bucket[1].geosMaxUs, 3);
    CHECK_EQ(s.bucket[1].geosMaxPC, 0x039c);
    TEST_CASE("loop timer wraps without a false huge delay and excludes adjacent PCs");
    s.Observe(0xffffffffu, 1, false, 0x0371);
    s.Observe(1, 2, true, 0x03a0);
    CHECK_EQ(s.bucket[0].overruns, 2);
    CHECK_EQ(s.bucket[0].maxUs, 7);
    CHECK_EQ(s.bucket[0].geosLoops, 1);
    CHECK_EQ(s.bucket[1].geosLoops, 1);
    s.Reset();
    CHECK_EQ(s.bucket[0].loops, 0);
    CHECK_EQ(s.bucket[1].geosMaxUs, 0);
}
