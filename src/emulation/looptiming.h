#ifndef PICMD_LOOP_TIMING_H
#define PICMD_LOOP_TIMING_H

#include <stdint.h>
#include "picmd_switches.h"

// Timer ticks are microseconds. Unsigned subtraction also handles timer wrap.
// The address windows are heuristics for known CMD GEOS/Wheels senders, not proof
// that the loaded RAM contains that code. No timing behavior is changed here.
struct LoopTimingBucket {
    uint64_t loops, overruns, geosLoops, geosOverruns;
    uint32_t maxUs, geosMaxUs;
    uint16_t maxPC, geosMaxPC;
};
struct LoopTimingStats {
    LoopTimingBucket bucket[2]; // ordinary, housekeeping
    void Reset() { *this = LoopTimingStats(); }
    void Observe(uint32_t before, uint32_t after, bool housekeeping, uint16_t pc) {
        LoopTimingBucket& b = bucket[housekeeping ? 1 : 0];
        uint32_t elapsed = after - before;
        ++b.loops;
        if (elapsed > 1) ++b.overruns;
        if (elapsed > b.maxUs) { b.maxUs = elapsed; b.maxPC = pc; }
        // Classic CMD support code plus Wheels64's uploaded sender, found
        // in SYSTEM1. $0647 is the latter's RTS delay subroutine. Include
        // the next PC ($0648) because GetPC may already have fetched RTS.
        if ((pc >= 0x0372 && pc <= 0x039f) ||
            (pc >= 0x054f && pc <= 0x059f) || pc == 0x0647 || pc == 0x0648) {
            ++b.geosLoops;
            if (elapsed > 1) ++b.geosOverruns;
            if (elapsed > b.geosMaxUs) { b.geosMaxUs = elapsed; b.geosMaxPC = pc; }
        }
    }
};
// The FastSerialDataStats counter that lived here measured whether the fast
// serial driver was overwriting PB1's DATA level. It answered its question -
// calls=0, the buffer never points out during a GEOS/Wheels transfer - and the
// result is recorded in tools/geos-partition-test/INVESTIGATION.md. Now that
// SetFastSerialData() ORs with VIA_Data there is no overwrite left to count,
// so it is gone rather than left reporting a number that no longer means what
// its name says.
#if PICMD_LOOP_DIAGNOSTICS
extern LoopTimingStats cmdLoopTiming;
#endif
#endif
