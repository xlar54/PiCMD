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
    TEST_CASE("Wheels sender and its delay are included, neighboring code is not");
    s.Observe(0, 2, false, 0x056f);
    s.Observe(2, 5, true, 0x0592);
    s.Observe(5, 7, false, 0x0647);
    s.Observe(7, 8, false, 0x0648);
    s.Observe(8, 10, false, 0x054e);
    s.Observe(10, 12, true, 0x05a0);
    CHECK_EQ(s.bucket[0].geosLoops, 4);
    CHECK_EQ(s.bucket[0].geosOverruns, 2);
    CHECK_EQ(s.bucket[1].geosLoops, 2);
    CHECK_EQ(s.bucket[1].geosOverruns, 2);
    CHECK_EQ(s.bucket[1].geosMaxPC, 0x039c);
    s.Reset();
    CHECK_EQ(s.bucket[0].loops, 0);
    CHECK_EQ(s.bucket[1].geosMaxUs, 0);

    FastSerialDataStats f = {};
    TEST_CASE("fast serial DATA overwrite counts only when PB1 disagrees");
    // Shift register drives DATA the same way PB1 already does: the overwrite
    // happens but discards nothing, so it must not be reported as a loss.
    f.Observe(true, true);
    f.Observe(false, false);
    CHECK_EQ(f.calls, 2);
    CHECK_EQ(f.overwrites, 0);
    // Now they disagree - this is the case that throws PB1 away.
    f.Observe(true, false);
    f.Observe(false, true);
    CHECK_EQ(f.calls, 4);
    CHECK_EQ(f.overwrites, 2);

    TEST_CASE("fast serial counters reset with the run");
    f.Reset();
    CHECK_EQ(f.calls, 0);
    CHECK_EQ(f.overwrites, 0);
}
