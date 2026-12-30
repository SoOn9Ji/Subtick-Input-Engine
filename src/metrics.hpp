#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <span>

namespace uie {
// Interval from one observed physics boundary to the next. The tail also
// includes rendering, waits and the next update's pre-boundary work.
struct FrameSplit {
    double end=0,longest=0,inside=0;
    unsigned longFrames=0,insideLong=0,tailLong=0;
    void boundary(double previous,double now){
        if(previous>0 && end>=previous && now>=end){
            double elapsed=now-previous,work=end-previous;
            if(elapsed>longest){longest=elapsed;inside=work;}
            if(elapsed>=.007){
                ++longFrames;
                insideLong+=work>=.007;
                tailLong+=now-end>=.007;
            }
        }
        end=0;
    }
};
inline bool countTrial(bool comparing, std::size_t matched, std::size_t presses) {
    return !comparing || matched != 0 || presses != 0;
}
inline bool nativeTrial(bool comparing, unsigned trial) {
    return comparing && (trial % 4 == 1 || trial % 4 == 2);
}
struct Summary {
    std::size_t samples = 0;
    double p50 = 0, p95 = 0, p99 = 0;
};

// Only use for scratch buffers with no chronological consumers.
// Partition disjoint suffixes and keep exact nearest-rank percentiles.
inline Summary summarizeScratch(std::span<double> values) {
    auto n=values.size();
    if (!n) return {};
    auto first=values.begin();
    auto pick=[&](std::size_t p){
        auto pos=values.begin()+((n*p+99)/100-1);
        if (pos>=first) {
            std::nth_element(first,pos,values.end());
            first=pos+1;
        }
        return *pos;
    };
    return {n,pick(50),pick(95),pick(99)};
}
// Only frame measurements are buffered. Inputs and scheduler state never enter this pool.
struct RetryStats {
    static constexpr size_t limit=1024*1024;
    struct Range { size_t offset=0,count=0; };
    std::vector<double> storage;
    void start(bool active){
        storage.clear();
        if(active && storage.capacity()<limit){
            try { storage.reserve(limit); } catch(...) {} // Inline summary on allocation failure.
        }
    }
    Summary collect(std::vector<double>& source,Range& saved,bool defer){
        saved={};
        if(!defer || source.size()<128 || source.size()>storage.capacity()-storage.size() ||
           source.size()>limit-storage.size()) return summarizeScratch(source);
        saved={storage.size(),source.size()};
        storage.insert(storage.end(),source.begin(),source.end());
        return {};
    }
    void finish(Range& saved,Summary& target){
        if(saved.count){
            target=summarizeScratch(std::span<double>(storage).subspan(saved.offset,saved.count));
            saved={};
        }
    }
};
inline Summary commandSummary(std::vector<double> const& samples,std::vector<double>& scratch){
    scratch.assign(samples.begin(),samples.end());
    return summarizeScratch(scratch);
}

inline Summary summarize(std::vector<double> values) {
    if (values.empty()) return {};
    std::sort(values.begin(), values.end());
    auto percentile = [&](std::size_t p) {
        return values[(values.size() * p + 99) / 100 - 1];
    };
    return {values.size(), percentile(50), percentile(95), percentile(99)};
}

// Constant memory and no sort on retry. One microsecond per bin through
// 32 ms, then one millisecond through 1 s. The last bin includes longer stalls.
struct FrameHistogram {
    std::array<std::uint32_t, 32969> bins{};
    std::size_t firstBin=bins.size(),endBin=0;
    std::size_t count = 0;
    std::uint64_t clipped = 0, slow320 = 0, slow240 = 0;
    double worstMs = 0;
    void reset() {
        if(firstBin<endBin) std::fill(bins.begin()+firstBin,bins.begin()+endBin,0u);
        firstBin=bins.size(); endBin=0;
        count = clipped = slow320 = slow240 = 0;
        worstMs = 0;
    }
    void add(double seconds) {
        if (!(seconds > 0) || !std::isfinite(seconds)) return;
        if (seconds > 1.0) ++clipped;
        if (seconds >= 1.0 / 320) ++slow320;
        if (seconds >= 1.0 / 240) ++slow240;
        worstMs = std::max(worstMs, seconds * 1000);
        auto index = seconds <= 0.032 ? std::size_t(seconds * 1e6 + 0.5)
            : 31968u + std::size_t(std::min(seconds, 1.0) * 1000 + 0.5);
        firstBin=std::min(firstBin,index);
        endBin=std::max(endBin,index+1);
        ++bins[index];
        ++count;
    }
    Summary summary() const {
        if (!count) return {};
        std::size_t i = firstBin, cumulative = bins[i];
        auto percentile = [&](std::size_t p) {
            auto rank = (count * p + 99) / 100;
            while (cumulative < rank && i + 1 < endBin) cumulative += bins[++i];
            return i <= 32000 ? i / 1000.0 : double(i - 31968);
        };
        return {count, percentile(50), percentile(95), percentile(99)};
    }
};

struct ButtonState {
    int state = 0; // 0 unknown, 1 pressed, -1 released
    std::int64_t pressedAt = 0;
    std::uint64_t events = 0, repeats = 0, unpaired = 0;
};

struct EdgeCounts {
    static constexpr std::size_t maxHoldSamples = 16384;
    std::uint64_t events = 0, presses = 0, releases = 0;
    std::uint64_t repeats = 0, unknownButtons = 0, unpaired = 0;
    std::uint64_t interrupted = 0, invalidTimes = 0, holdOverflow = 0;
    std::array<std::array<ButtonState, 8>, 2> buttons{};
    std::vector<double> holdsMs;

    void reset() {
        events = presses = releases = repeats = unknownButtons = unpaired = 0;
        interrupted = invalidTimes = holdOverflow = 0;
        buttons = {};
        holdsMs.clear();
        holdsMs.reserve(maxHoldSamples);
    }

    void observe(bool down, int button, bool player1, std::int64_t nowNs) {
        ++events;
        if (down) ++presses;
        else ++releases;
        if (button < 0 || button >= 8) { ++unknownButtons; return; }
        auto& b = buttons[player1 ? 0 : 1][button];
        ++b.events;
        int next = down ? 1 : -1;
        if (b.state == next) {
            ++repeats;
            ++b.repeats;
            return; // Keep the first press timestamp.
        }
        if (down) {
            b.pressedAt = nowNs;
        } else if (b.state == 1) {
            if (nowNs < b.pressedAt) ++invalidTimes;
            else if (holdsMs.size() < maxHoldSamples)
                holdsMs.push_back(static_cast<double>(nowNs - b.pressedAt) / 1'000'000.0);
            else ++holdOverflow;
        } else {
            ++unpaired;
            ++b.unpaired;
        }
        b.state = next;
    }

    std::uint64_t held() const {
        std::uint64_t count = 0;
        for (auto const& player : buttons)
            for (auto const& button : player)
                if (button.state == 1) ++count;
        return count;
    }

    void clearStates() {
        interrupted += held();
        for (auto& player : buttons)
            for (auto& button : player) {
                button.state = 0;
                button.pressedAt = 0;
            }
    }
};

// Windows are intervals between two observed postUpdate callbacks.
struct WindowCounts {
    std::uint64_t pending = 0, unbinned = 0;
    std::uint64_t windows = 0, active = 0, multiple = 0, maximum = 0;

    void observe() { ++pending; }
    void close(bool complete) {
        if (complete) {
            ++windows;
            if (pending) ++active;
            if (pending > 1) ++multiple;
            maximum = std::max(maximum, pending);
        } else {
            unbinned += pending;
        }
        pending = 0;
    }
    std::uint64_t outsideWindows() const { return unbinned + pending; }
};

// Position of each input callback inside the surrounding postUpdate interval.
struct InputPhaseCounts {
    static constexpr std::size_t maxPending = 4096;
    static constexpr std::size_t maxSamples = 16384;
    std::vector<std::int64_t> pending;
    std::vector<double> percent;
    std::uint64_t outside = 0, overflow = 0;

    void reset() {
        pending.clear(); pending.reserve(maxPending);
        percent.clear(); percent.reserve(maxSamples);
        outside = overflow = 0;
    }
    void observe(std::int64_t timestamp) {
        if (pending.size() < maxPending) pending.push_back(timestamp);
        else ++overflow;
    }
    void close(std::int64_t begin, std::int64_t end, bool complete) {
        std::size_t kept = 0;
        for (auto stamp : pending) {
            if (stamp > end) { pending[kept++] = stamp; continue; }
            if (!complete || stamp < begin || end <= begin) ++outside;
            else if (percent.size() < maxSamples)
                percent.push_back(100.0 * static_cast<double>(stamp - begin) / static_cast<double>(end - begin));
            else ++overflow;
        }
        pending.resize(kept);
    }
    std::uint64_t pendingCount() const { return pending.size(); }
};

struct InputConsistency {
    std::vector<double> presses, releases, holdErrors;
    double downDelay = 0;
    bool held = false;
    void reset(std::size_t capacity) {
        presses.clear(); releases.clear(); holdErrors.clear();
        presses.reserve(capacity); releases.reserve(capacity); holdErrors.reserve(capacity / 2);
        held = false;
    }
    void observe(bool down, double delayUs) {
        (down ? presses : releases).push_back(delayUs);
        // Callback hold duration minus command hold duration equals the
        // difference between the two edge delays. This is not simulation time.
        if (down) {
            downDelay = delayUs;
        } else if (held) {
            holdErrors.push_back(std::abs(delayUs - downDelay));
        }
        held = down;
    }
};

struct RawInputLatency {
    struct Misses {
        std::uint64_t expired=0,paused=0,atReset=0,atExit=0,empty=0,future=0,opposite=0;
        std::uint64_t total() const { return expired+paused+atReset+atExit+empty+future+opposite; }
    } misses;
    struct Capture { std::int64_t timestampNs; bool down; std::int64_t seenNs=0,dispatchNs=0; };
    struct Peaks {
        struct FirstEdge {
            std::int64_t stamp=0,dispatch=0,seen=0,applied=0;
            bool down=false;
        };
        std::array<FirstEdge,3> first{};
        unsigned recorded=0;
        std::int64_t resetStart=0,reportEnd=0,firstFrame=0;
        std::int64_t firstPhysics=0;
        std::uint64_t firstGeneration=0;
        unsigned firstTickEdges=0;
        bool firstTickCommitted=false;
        unsigned slow=0,alreadySlow=0,beforeResume=0;
        std::int64_t attemptNs=0,peakFromStartNs=0;
        unsigned staleArrival=0,preAttempt=0,dispatchSlow=0,queueSlow=0;
        void arrival(Capture c){
            if(c.timestampNs<=0 || c.seenNs<c.timestampNs) return;
            preAttempt+=attemptNs>0 && c.timestampNs<attemptNs;
            staleArrival+=c.seenNs-c.timestampNs>maxAgeNs;
            if(c.dispatchNs>=c.timestampNs && c.dispatchNs<=c.seenNs){
                dispatchSlow+=c.dispatchNs-c.timestampNs>=10000000;
                queueSlow+=c.seenNs-c.dispatchNs>=10000000;
            }
        }
        std::int64_t dispatchNs=-1,resumeNs=0,maxNs=0,preNs=0,waitNs=0;
        void observe(Capture c,std::int64_t now){
            if(c.seenNs<=0 || c.seenNs<c.timestampNs || c.seenNs>now) return;
            if(recorded<first.size() && attemptNs>0 && c.timestampNs>0){
                auto dispatch=c.dispatchNs>=c.timestampNs && c.dispatchNs<=c.seenNs
                    ? c.dispatchNs-c.timestampNs : -1;
                first[recorded++]={c.timestampNs-attemptNs,dispatch,c.seenNs-c.timestampNs,now-c.seenNs,c.down};
            }
            auto elapsed=now-c.timestampNs;
            if(elapsed>=7000000){
                ++slow;
                alreadySlow+=c.seenNs-c.timestampNs>=7000000;
                beforeResume+=c.timestampNs<resumeNs && c.seenNs>=resumeNs;
            }
            if(elapsed>maxNs){
                peakFromStartNs=attemptNs>0 && c.timestampNs>0 ? c.timestampNs-attemptNs : 0;
                dispatchNs=c.dispatchNs>=c.timestampNs && c.dispatchNs<=c.seenNs ? c.dispatchNs-c.timestampNs : -1;
                maxNs=elapsed; preNs=c.seenNs-c.timestampNs; waitNs=now-c.seenNs;
            }
        }
    } peaks;
    static constexpr std::size_t maxPending = 4096;
    static constexpr std::size_t maxSamples = 16384;
    static constexpr std::int64_t maxAgeNs = 250'000'000;
    // Diagnostic FIFO only. Unordered timestamps require stable compaction.
    struct Queue {
        std::vector<Capture> slots;
        std::size_t head=0, count=0;
        std::int64_t lower=0;
        bool ordered=true;
        void clear() { head=count=0;ordered=true; }
        void reserve(std::size_t n) { slots.reserve(n); }
        bool empty() const { return !count; }
        std::size_t size() const { return count; }
        Capture& at(std::size_t i) { return slots[(head+i)%maxPending]; }
        Capture& front() { return at(0); }
        Capture& back() { return at(count-1); }
        void pop() { head=(head+1)%maxPending; --count; }
        void push_back(Capture c) {
            if (!count) {head=0;ordered=true;}
            else if(c.timestampNs<back().timestampNs) ordered=false;
            if (!count || c.timestampNs<lower) lower=c.timestampNs;
            if (head+count==slots.size() && slots.size()<maxPending) slots.push_back(c);
            else at(count)=c;
            ++count;
        }
    } pending;
    std::vector<double> latencyUs;
    std::uint64_t unmatchedRaw = 0, unmatchedCallbacks = 0, overflow = 0, invalid = 0;

    void reset() {
        pending.clear(); pending.reserve(maxPending);
        latencyUs.clear(); latencyUs.reserve(maxSamples);
        unmatchedRaw = unmatchedCallbacks = overflow = invalid = 0;
        misses={};
        peaks={};
    }
    void expire(std::int64_t nowNs) {
        if (pending.empty() || nowNs <= pending.lower ||
            std::uint64_t(nowNs)-std::uint64_t(pending.lower) <= maxAgeNs) return;
        prune(nowNs);
    }
private:
    void prune(std::int64_t nowNs) {
        if(pending.ordered){
            // Stale records form a prefix. Never copy or scan the live tail.
            auto before=pending.count;
            while(!pending.empty()){
                auto stamp=pending.front().timestampNs;
                if(nowNs<=stamp || std::uint64_t(nowNs)-std::uint64_t(stamp)<=maxAgeNs){
                    pending.lower=stamp;
                    break;
                }
                pending.pop();
            }
            unmatchedRaw+=before-pending.count;
            misses.expired+=before-pending.count;
            return;
        }
        std::size_t kept=0;
        pending.ordered=true;
        for (std::size_t i=0; i<pending.count; ++i) {
            auto c=pending.at(i);
            if (nowNs>c.timestampNs && std::uint64_t(nowNs)-std::uint64_t(c.timestampNs)>maxAgeNs) {
                ++unmatchedRaw; ++misses.expired;
                continue;
            }
            if (!kept || c.timestampNs<pending.lower) pending.lower=c.timestampNs;
            if(kept && pending.at(kept-1).timestampNs>c.timestampNs) pending.ordered=false;
            if (kept!=i) pending.at(kept)=c;
            ++kept;
        }
        pending.count=kept;
    }
public:
    void pausePending(){
        misses.paused+=pending.size();
        unmatchedRaw+=pending.size();
        pending.clear();
    }
    void finishPending(std::int64_t now,bool resetAttempt){
        expire(now);
        auto before=pending.size();
        expire(now+maxAgeNs+1);
        auto closed=before-pending.size();
        misses.expired-=closed;
        (resetAttempt?misses.atReset:misses.atExit)+=closed;
    }
    void capture(std::int64_t timestampNs, bool down, std::int64_t seenNs=0,std::int64_t dispatchNs=0) {
        expire(timestampNs);
        if (!pending.empty() && pending.back().timestampNs == timestampNs && pending.back().down == down)
            return;
        if (pending.size() < maxPending) {
            Capture c{timestampNs,down,seenNs,dispatchNs};
            if(seenNs>0) peaks.arrival(c);
            pending.push_back(c);
        }
        else ++overflow;
    }
    void callback(std::int64_t timestampNs, bool down, InputConsistency* details = nullptr) {
        expire(timestampNs);
        if (!pending.empty()) {
            auto capture = pending.front();
            if (capture.down == down && capture.timestampNs <= timestampNs) {
                pending.pop();
                if(capture.seenNs) peaks.observe(capture,timestampNs);
                auto elapsed = timestampNs - capture.timestampNs;
                if (latencyUs.size() < maxSamples) {
                    latencyUs.push_back(static_cast<double>(elapsed) / 1000.0);
                    if (details) details->observe(down, latencyUs.back());
                } else ++overflow;
                return;
            }
            if (capture.timestampNs > timestampNs){ ++invalid; ++misses.future; }
            else ++misses.opposite;
        } else ++misses.empty;
        if (details) details->held = false;
        ++unmatchedCallbacks;
    }
};
}
