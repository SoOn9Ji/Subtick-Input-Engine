#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace uie {
// A retry can reuse the same layer address between the two update hooks.
struct RelayWindow {
    void const* owner=nullptr;
    std::uint64_t attempt=0;
    bool cancelled=false;
    bool stale(void const* layer,std::uint64_t current) const {
        return owner && owner==layer && (cancelled || attempt!=current);
    }
    struct Scope {
        RelayWindow& window;
        Scope(RelayWindow& w,void const* layer,std::uint64_t current):window(w){
            w={layer,current,false};
        }
        Scope(Scope const&)=delete;
        ~Scope(){window={};}
    };
};
// Windows capture and QPC timestamps belong to GD_RawInput / Geode.
// On the game thread, drain that same queue just before gameplay update.
// Never synthesize or replay a button. A reset during dispatch invalidates
// the caller, but must not reopen the recursive dispatch gate.
struct RelayGate {
    bool draining = false;
    template<class Pump, class Valid>
    bool run(Pump&& pump, Valid&& valid) {
        if (draining) return false;
        draining = true;
        struct Guard { bool& active; ~Guard() { active = false; } } guard{draining};
        pump();
        return valid();
    }
};
// Passive P1 latch. Frame markers are not wall-clock timestamps of physics calls.
struct StepProbe {
    struct Edge { double stamp, seen, first; bool down; };
    std::array<Edge, 64> pending{};
    unsigned count = 0, matched = 0, waited = 0, later = 0, discarded = 0, missing = 0;
    double visibleUs = 0, waitUs = 0, laterUs = 0, frame = 0;
    void clear() { discarded += count; count = 0; frame = 0; }
    void advance(double now, bool armed, unsigned steps) {
        if (!armed || !(now > frame)) clear();
        else if (steps) for (unsigned i = 0; i < count; ++i)
            if (!pending[i].first) pending[i].first = frame;
        frame = now;
    }
    void latch(double stamp, bool down) {
        if (count == pending.size() || !(stamp > 0 && stamp <= frame)) { ++discarded; return; }
        pending[count++] = {stamp, frame, 0, down};
    }
    void commit(double stamp, bool down) {
        for (unsigned i = 0; i < count; ++i) {
            auto e = pending[i];
            if (e.stamp != stamp || e.down != down) continue;
            pending[i] = pending[--count];
            double first = e.first ? e.first : frame;
            ++matched;
            waited += first > e.seen;
            later += frame > first;
            visibleUs += (e.seen - stamp) * 1e6;
            waitUs += (first - e.seen) * 1e6;
            laterUs += (frame - first) * 1e6;
            return;
        }
        ++missing;
    }
};
struct InputRelay {
    struct Edge { double stamp, delivered; bool down, extra, early; int source=0; };
    std::uint64_t earlyPolls=0, earlyConfirmed=0;
    double regularPoll=0, earlyStart=0, leadUs=0, earlyCostUs=0;
    std::uint64_t pumps = 0, earlyEdges = 0;
    double pumpTotalUs = 0, pumpMaxUs = 0;
    void recordPump(double seconds) {
        ++pumps;
        double us = seconds * 1e6;
        pumpTotalUs += us;
        if (us > pumpMaxUs) pumpMaxUs = us;
    }
    static constexpr std::size_t capacity = 256;
    std::array<Edge, capacity> slots{};
    double highStamp=0;
    bool uniqueTail=false;
    std::size_t head = 0, count = 0;
    std::uint64_t dropped = 0, unmatched = 0;
    std::vector<double> dispatchUs, toFrameUs;

    // Track only P1 commands already confirmed by Geode. Never dispatch from here.
    struct Pending { double stamp; bool down; std::uint64_t frame; bool noStep = false, hadStep = false, fromEarly = false; };
    std::uint64_t earlySame=0, earlyLater=0;
    std::array<Pending, capacity> pending{};
    std::size_t pendingCount = 0;
    std::uint64_t frameId = 0, sameFrame = 0, laterFrame = 0, traceOverflow = 0;
    std::uint64_t earlyPresses = 0, samePresses = 0, laterPresses = 0, laterNoStep = 0;
    std::uint64_t noStepPresses = 0, laterWithStep = 0, withStepPresses = 0;
    void nextFrame(bool previousScheduled = false, unsigned steps = 0) {
        if (previousScheduled) {
            for (std::size_t i = 0; i < pendingCount; ++i) {
                if (pending[i].frame != frameId) continue;
                pending[i].noStep = steps == 0;
                pending[i].hadStep = steps != 0;
            }
        }
        ++frameId;
    }
    void applied(double stamp, bool down) {
        for (std::size_t i = 0; i < pendingCount; ++i) {
            if (pending[i].stamp != stamp || pending[i].down != down) continue;
            if (pending[i].frame == frameId) {
                ++sameFrame;
                earlySame+=pending[i].fromEarly;
                samePresses += down;
            } else {
                ++laterFrame;
                earlyLater+=pending[i].fromEarly;
                laterPresses += down;
                laterNoStep += pending[i].noStep;
                noStepPresses += pending[i].noStep && down;
                laterWithStep += pending[i].hadStep;
                withStepPresses += pending[i].hadStep && down;
            }
            pending[i] = pending[--pendingCount];
            return;
        }
    }
    void clearPending() { head = count = pendingCount = 0; earlyStart=regularPoll=0; }
    void reset() {
        clearPending();
        earlyPolls=earlyConfirmed=earlySame=earlyLater=0;
        earlyStart=regularPoll=leadUs=earlyCostUs=0;
        dropped = unmatched = pumps = earlyEdges = 0;
        pumpTotalUs = pumpMaxUs = 0;
        frameId = sameFrame = laterFrame = traceOverflow = 0;
        earlyPresses = samePresses = laterPresses = laterNoStep = 0;
        noStepPresses = laterWithStep = withStepPresses = 0;
        dispatchUs.clear(); toFrameUs.clear();
        dispatchUs.reserve(16384); toFrameUs.reserve(16384);
    }
    void capture(double stamp, double delivered, bool down, bool extra = false, bool early=false, int source=0) {
        if (!(stamp > 0 && delivered >= stamp && std::isfinite(delivered))) return;
        if (count == capacity) {
            ++dropped;
            head = (head + 1) % capacity;
            --count;
        }
        uniqueTail=!count || stamp>highStamp;
        if(uniqueTail) highStamp=stamp;
        slots[(head + count++) % capacity] = {stamp, delivered, down, extra, early, source};
    }
    void trackExtra(Edge const& e,double frame){
        bool confirmed=e.early && earlyStart>0 && e.delivered>=earlyStart && regularPoll>=e.delivered && regularPoll<=frame;
        if(confirmed){
            ++earlyConfirmed;
            leadUs+=(regularPoll-e.delivered)*1e6;
        }
        ++earlyEdges;
        earlyPresses += e.down;
        if (pendingCount < capacity) pending[pendingCount++] = {e.stamp, e.down, frameId,false,false,confirmed};
        else ++traceOverflow;
    }
    double confirm(double stamp, bool down, double frame, int* source=nullptr) {
        if(source)*source=0;
        if(count==1){
            auto const& e=slots[head];
            if(e.stamp==stamp && e.down==down && frame>=e.delivered){
                if(source)*source=e.source;
                if(e.extra) trackExtra(e,frame);
                if(dispatchUs.size()<16384){
                    dispatchUs.push_back((e.delivered-e.stamp)*1e6);
                    toFrameUs.push_back((frame-e.delivered)*1e6);
                }else ++dropped;
                head=(head+1)%capacity;
                count=0;
                return e.delivered;
            }
        }
        double delivered=0;
        // Ignore unrelated keys. Require the exact Geode timestamp and edge.
        bool matched = false;
        // Only bypass older keys if no earlier event can share this stamp.
        // Equal stamps and reordered inputs retain the original FIFO search.
        auto first=(count>1 && uniqueTail && stamp==highStamp)?count-1:0;
        for (std::size_t i = first; i < count; ++i) {
            auto& e = slots[(head + i) % capacity];
            if (e.stamp != stamp || e.down != down || !(frame >= e.delivered)) continue;
            if(source)*source=e.source;
            if(e.extra) trackExtra(e,frame);
            if (dispatchUs.size() < 16384) {
                dispatchUs.push_back((e.delivered - stamp) * 1e6);
                toFrameUs.push_back((frame - e.delivered) * 1e6);
            } else ++dropped;
            delivered=e.delivered;
            matched = true;
            e.stamp = 0;
            break;
        }
        if (!matched) ++unmatched;
        while (count && (slots[head].stamp == 0 || frame - slots[head].stamp > 0.25)) {
            head = (head + 1) % capacity;
            --count;
        }
        return delivered;
    }
};
}
