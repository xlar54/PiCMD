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
// PortB_OnPortOut ends with DataSetToOut = VIA_Data, so PB1 decides DATA. But
// while the fast serial buffer points out (PB5), PiCMDHD::Update() calls
// IEC_Bus::SetFastSerialData() every cycle and that overwrites DataSetToOut
// outright. On the real drive the shift register's CB2 output and PB1 are both
// open collector onto DATA, so they OR on the wire; an overwrite instead throws
// PB1 away whenever the two disagree.
//
// This only counts - nothing here changes what is driven. Read it as:
//   calls == 0       the drive never pointed the fast serial buffer out during
//                    the run, so this mechanism is not involved at all.
//   overwrites == 0  it did, but PB1 and the shift register never disagreed,
//                    so the overwrite was harmless in this run.
//   overwrites > 0   PB1's level really was discarded while sending. That is
//                    the condition PR #22's "OR with VIA_Data" fix addresses.
// A nonzero count does not by itself prove it caused any particular bad byte.
struct FastSerialDataStats {
    uint64_t calls, overwrites;
    void Reset() { *this = FastSerialDataStats(); }
    void Observe(bool value, bool viaData) {
        ++calls;
        if (value != viaData) ++overwrites;
    }
};
#if PICMD_LOOP_DIAGNOSTICS
extern LoopTimingStats cmdLoopTiming;
extern FastSerialDataStats cmdFastSerialData;
#endif
#endif
