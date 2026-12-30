#pragma once
#include "timeline.hpp"
#include "tick_clock.hpp"

namespace wayago::cbt::detail {
// A timestamp in a
// completed step must never be clamped into the next one to claim a win.
enum class WindowMatch { unsupported, expired, future, inside };
inline WindowMatch matchWindow(InputRecord const& e, CaptureWindow w, double horizon) {
    if (e.button!=1 || e.player2 || !(e.timestamp>0) || !std::isfinite(e.timestamp) ||
        !(w.duration>0) || !std::isfinite(w.start) || !std::isfinite(horizon))
        return WindowMatch::unsupported;
    if (e.timestamp>=horizon) return WindowMatch::future;
    if (e.timestamp<w.start) return WindowMatch::expired;
    return e.timestamp<w.start+w.duration ? WindowMatch::inside : WindowMatch::future;
}
// step_plan.hpp may extend a completed span by up to 299 us.
inline bool clearPreviousWindow(double stamp,double start) {
    return stamp>start+0.000300;
}
inline bool clearSingleWindow(double stamp,double start,double horizon) {
    // Both extension paths in planStep require less than half a tick
    // of slack at the previous end. Leave 1 us for clock/float tolerances.
    return clearPreviousWindow(stamp,start) ||
        (horizon-start>0.5/240.+1e-6 && stamp>start+1e-6);
}
// Own no callbacks, pointers or edges beyond this invocation. Only move a
// single native edge into a completely idle timeline. On success the normal
// beginFrame/commit path owns it, including requeue on scheduler fallback.
template<class Queue>
bool transferInside(Queue& native,Timeline& timeline,InputRecord edge,CaptureWindow w,
                    double start,double horizon,double previousHorizon) {
    if(native.size()!=1 || timeline.pendingCount() || timeline.unconsumedCount() ||
       !(previousHorizon>0 && edge.timestamp>=previousHorizon) ||
       !clearSingleWindow(edge.timestamp,start,horizon) ||
       matchWindow(edge,w,horizon)!=WindowMatch::inside) return false;
    if(!timeline.enqueue(edge)) return false;
    native.clear();
    return true;
}
// Both edges must fit the unextended window. Never claim just the head.
template<class Queue>
bool transferPairInside(Queue& native,Timeline& timeline,InputRecord a,InputRecord b,
                        CaptureWindow w,double start,double horizon,double previousHorizon) {
    static_assert(MAX_BUFFERED_INPUTS>=2);
    if(native.size()!=2 || timeline.pendingCount() || timeline.unconsumedCount() ||
       !(previousHorizon>0 && a.timestamp>=previousHorizon && a.timestamp<b.timestamp) ||
       a.push==b.push || !clearSingleWindow(a.timestamp,start,horizon) ||
       matchWindow(a,w,horizon)!=WindowMatch::inside ||
       matchWindow(b,w,horizon)!=WindowMatch::inside) return false;
    // Both timestamps finite and two free slots, no callbacks during enqueue.
    if(!timeline.enqueue(a)) return false;
    if(!timeline.enqueue(b)) {
        timeline.consumeIsolated(timeline.pendingInputs().front());
        return false;
    }
    native.clear();
    return true;
}
struct IntraFrameProbe {
    // Counts step boundaries, not unique events.
    std::uint64_t boundaries=0, busy=0, expired=0, future=0, inside=0, transferred=0;
    void observe(InputRecord const& e, CaptureWindow w, double horizon, double start) {
        switch(matchWindow(e,w,horizon)) {
            case WindowMatch::inside:
                if(clearSingleWindow(e.timestamp,start,horizon)) ++inside;
                else ++busy;
                break;
            case WindowMatch::expired: ++expired; break;
            case WindowMatch::future: ++future; break;
            default: ++busy; break;
        }
    }
};
}
