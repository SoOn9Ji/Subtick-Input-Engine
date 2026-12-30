#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace wayago::cbt::detail {
    // Sample at queue observation, before diagnostic work. Keep the original
    // horizon when a strict timestamp < horizon check could change eligibility.
    struct FrameClock {
        std::uint64_t shared=0, fallback=0;
        double maxGapUs=0;
        template<class Pending,class Native>
        double select(double previous,double observed,double current,double maxFrame,
                      Pending const& pending,Native const& native) {
            if (observed==0) return current;
            ++fallback;
            if (!(previous>0 && observed>previous && observed<=current &&
                  current-previous<=maxFrame && std::isfinite(current))) return current;
            maxGapUs=std::max(maxGapUs,(current-observed)*1e6);
            for(auto const& edge:pending)
                if (!(edge.timestamp<observed)) return current;
            for(auto const& edge:native)
                if (!(edge.m_timestamp<observed)) return current;
            --fallback;
            ++shared;
            return observed;
        }
    };

    // Pause resets the engine. Only that untouched, empty clock is eligible.
    inline bool resumeIdleClock(double& boundary,double& start,double& horizon,
                                double now,bool armed,bool prepared,bool queued) {
        if(armed || prepared || queued || !(boundary>0 && boundary==start &&
            boundary==horizon && now>boundary && std::isfinite(now))) return false;
        start=horizon=boundary=now;
        return true;
    }

    inline constexpr double GAMEPLAY_DELTA_UNITS_PER_SECOND = 60.0;

    // Map wall-clock input to the native step, never change the physics delta.
    // Only the step ending near this frame's capture boundary may follow it.
    // Earlier catch-up steps and atypical step sizes keep the original mapping.
    inline double inputWindowDuration(double start, double tick, double horizon) {
        constexpr double nominal = 1.0 / 240.0;
        if (std::abs(tick - nominal) > 1e-7) return tick;
        double span = horizon - start;
         // Follow moderate jitter in both directions so the next short frame
        // can undo a long one. Keep the window well below a second tick.
        return std::abs(span - tick) <= nominal * 0.25 ? span : tick;
    }

    // Untimed releases have no clock phase. Leave them queued for delivery.
    inline bool requiresClock(bool push, double timestamp) {
        return push || !std::isfinite(timestamp) || timestamp != 0.0;
    }
    // Exclude loading time only from an untouched clock. Retain the first frame.
    template<class Queue>
    inline bool coldFrame(double& boundary,double& start,double& horizon,
                          double end,double delta,double limit,bool busy,Queue const& queue){
        if(busy || !(end-boundary>limit && std::isfinite(end) &&
                     delta>0 && delta<=1./60.+1e-8 && end-delta<end)) return false;
        for(auto const& edge:queue)
            if(requiresClock(edge.m_isPush,edge.m_timestamp)) return false;
        return resumeIdleClock(boundary,start,horizon,end-delta,false,false,false);
    }
    inline bool canRebaseStartup(bool pending, bool queued, bool timed, bool held) {
        return !pending && !queued && !timed && !held;
    }
    // Recover only time lost in a completed slow frame, never a clock running
    // ahead or an outstanding command. Bound the loss by that frame's duration.
    inline bool recoverIdleStall(double drift,double previousDt,double limit,
                                 bool idle,bool unfinished,bool held,bool normalSolo){
        return idle && !unfinished && !held && normalSolo && drift>limit &&
               drift<=previousDt && previousDt<=.2 && std::isfinite(drift);
    }

    // Keep evidence for one adjacent slow frame only. Never accumulate a
    // recovery budget across a new input, a fast frame or a reset.
    struct StallHistory {
        double prior=0;
        bool observe(double drift,double dt,double limit,bool safe){
            double const saved=prior;
            prior=0;
            if(!safe || !(dt>limit*.5 && dt<=.2 && drift>limit*.5 &&
                          drift<=.2 && std::isfinite(drift))) return false;
            if(drift<=limit){
                if(drift<=dt) prior=drift;
                return false;
            }
            // At least one normal tick has completed in this frame.
            return saved>0 && drift>dt && drift-saved<=dt-limit*.5+1e-9;
        }
    };

    // Track the actual render cadence, independent of the selected FPS cap.
    // Avoid chasing a different render phase every tick at non-integral ratios.
    struct VariableCadence {
        unsigned recovery = 0, uneven = 0, slow = 0;
        double previousDt = 0;
        bool offGrid = false;
        bool adjust() const { return uneven >= 4; }
        double correction = 0, center = 0;
        void finish(double drift, unsigned steps, bool damp = true) {
            if (!steps || !std::isfinite(drift)) return;
            double sample = std::clamp(drift + correction, -0.0042, 0.0042);
            // Under persistent jitter, avoid following individual long frames.
            // Filter only the clock estimate, never the events or their timestamps.
            center += (sample - center) * (damp && adjust() && slow ? 0.03125 : 0.125);
        }
        bool active() const { return recovery != 0; }
        void observe(double dt) {
            constexpr double tick = 1.0 / 240;
            double error = std::min({std::abs(dt - tick / 4), std::abs(dt - tick / 3),
                std::abs(dt - tick / 2), std::abs(dt - tick),
                std::abs(dt - 2 * tick), std::abs(dt - 4 * tick)});
            if (dt >= tick * 0.5 && dt <= tick && error > 0.00035 && std::abs(dt - previousDt) > 0.00015)
                uneven = std::min(uneven + 2, 12u);
            else if (uneven) --uneven;
            offGrid = error > 1e-7;
            previousDt = dt;
            if (dt > 0.00325 && dt < 0.00416) slow = 32;
            else if (slow) --slow;
            if (error > 0.00035) recovery = 12;
            else if (recovery) --recovery;
        }
        // Only borrow a bounded slice of the next capture window for a
        // confirmed isolated edge. No changes to simulation time or step count.
        double includeEdge(double start, double span, double tick, double horizon, double stamp) const {
            if (!adjust() || std::abs(tick - 1.0 / 240) > 1e-7) return span;
            double end = start + span;
            if (!(stamp >= end && stamp < horizon && horizon - end < tick * 0.5)) return span;
            double extension = std::min(horizon - end, stamp - end + 0.000001);
            if (extension > 0.00015 || correction + extension > center + 0.001 ||
                span + extension > tick + 0.00104) return span;
            // The extension is local. Future tick boundaries stay input-independent.
            return span + extension;
        }
        double window(double start, double tick, double horizon, bool smooth = true, bool refine = true, bool fast = true) {
            double span = inputWindowDuration(start, tick, horizon);
            if (std::abs(tick - 1.0 / 240) > 1e-7) { correction = center = 0; return tick; }
            // Under sustained jitter, follow recent physics phase rather than
            // snapping to a different render boundary on each step. Eligibility
            // remains bounded by the actual capture horizon in Timeline.
            if (smooth && adjust()) {
                double target = center + 0.00050;
                // Only near the final capture boundary. Never extend eligibility
                // beyond the horizon, never change the physics step itself.
                double gap = horizon - start - tick;
                if (refine && gap > 0 && gap < tick * 0.5)
                    target += std::min(gap, fast ? 0.00008 : 0.00005);
                span = tick + std::clamp(target - correction, -0.00045, 0.00045);
            }
            double next = correction + (span - tick);
            if (!active() && std::abs(center) < 0.00015 && std::abs(next) < 0.00105) { correction = next; return span; }
            // Limit cumulative phase error relative to recent physics frames.
            // More room on the positive side keeps just-captured edges eligible.
            next = std::clamp(next, center - 0.00045, center + 0.001);
            span = tick + std::clamp(next - correction, -0.00065, 0.00104);
            next = correction + span - tick;
            correction = next;
            return span;
        }
    };

    // The nominal scheduler sometimes advances beyond the capture horizon.
    // Carry only the uncovered interval into the next mapping. The end used
    // for eligibility stays unchanged. Never expand a window across two ticks.
    struct CaptureWindow {
        double start, duration, carry;
    };
    inline CaptureWindow captureWindow(double start, double span, double horizon, double tick, double carry, bool uneven = false, bool fast = true) {
        if (std::abs(tick - 1.0 / 240) > 1e-7) return {start, span, 0};
        double gap = std::max(0.0, start + span - horizon);
        const double maxGap = uneven ? (fast ? 0.61 : 0.53) : 0.5;
        if (gap > tick * maxGap || span - gap < tick * (1.0 - maxGap)) return {start, span, 0};
        double back = std::min(carry, tick * 1.5 - (span - gap));
        return {start - back, span - gap + back, gap};
    }

    // Track wall time minus a slowly moving uniform 240 Hz grid. Never move
    // an edge into another tick. Both endpoint guards have positive slope.
    struct SubtickPhase {
        double residual = 0, offset = 0, scale = 1;
        double limit = 0.00025 * 240;
        double edgeGuard = 0.5;
        void prepare(double window, double tick, bool variable = false, bool refine = true, bool fast = true, bool adaptive = true) {
            if (std::abs(tick - 1.0 / 240) > 1e-7) { *this = {}; return; }
            edgeGuard = variable && refine ? (adaptive && fast ? 0.9 : 0.8) : 0.5;
            offset = residual / tick;
            scale = window / tick;
            limit = (variable ? 0.0005 : 0.00025) * 240;
            double bound = variable ? 0.00085 : 0.0005;
            // Retain phase across jitter bursts without changing the half-ms limit.
            double retain = variable && refine && fast ? 0.975 : 0.875;
            residual = std::clamp((residual + window - tick) * retain, -bound, bound);
        }
        double map(double fraction) const {

            double margin = std::min(limit, edgeGuard * std::min(fraction, 1.0 - fraction));
            return std::clamp(offset + fraction * scale,
                fraction - margin,
                fraction + margin);
        }
    };

    // At integer multiples/divisors of 240 Hz, frames that ran physics
    // should end at a consistent tick boundary. Ignore intervening render frames.
    struct StartupPhase {
        unsigned observed = 0, count = 0;
        double low = 0, high = 0, sum = 0;
        bool done = false;

        double observe(double drift, bool ranPhysics, bool idle) {
            if (done || !ranPhysics) return 0;
            if (++observed > 32) { done = true; return 0; }
            if (!std::isfinite(drift) || std::abs(drift) > 0.5 / 240.0) {
                count = 0;
                return 0;
            }
            if (!count || std::max(high, drift) - std::min(low, drift) > 0.00025) {
                low = high = sum = drift;
                count = 1;
                return 0;
            }
            low = std::min(low, drift);
            high = std::max(high, drift);
            sum += drift;
            if (++count < 5 || !idle) return 0;
            done = true;
            double offset = sum / count;
            return std::abs(offset) >= 0.0001 ? offset : 0;
        }
    };

    struct PhaseRecheck {
        std::array<double, 16> samples{};
        unsigned count = 0, cooldown = 0;
        double observe(double drift, unsigned steps, bool idle) {
            if (!steps) return 0;
            if (cooldown) {
                cooldown -= std::min(cooldown, steps);
                return 0;
            }
            if (!std::isfinite(drift) || std::abs(drift) > 0.5 / 240.0 || steps > 4) {
                count = 0;
                return 0;
            }
            samples[count++] = drift;
            if (count < samples.size()) return 0;
            count = 0;
            if (!idle) return 0;
            std::sort(samples.begin(), samples.end());
            // Reject alternating phases and stalls. Ignore two outliers per side.
            if (samples[13] - samples[2] > 0.00030) return 0;
            double offset = (samples[7] + samples[8]) * 0.5;
            if (std::abs(offset) < 0.00035) return 0;
            cooldown = 120;
            return offset;
        }
    };

    inline std::optional<double> tickDurationFromStep(float stepDelta, float timeWarp) {
        if (!std::isfinite(stepDelta) || stepDelta <= 0.0f || !std::isfinite(timeWarp)) {
            return std::nullopt;
        }

        auto const normalizedTimeWarp = std::min(1.0f, timeWarp);
        if (normalizedTimeWarp <= 0.0f) {
            return std::nullopt;
        }

        auto const tickDuration =
            static_cast<double>(stepDelta) /
            (GAMEPLAY_DELTA_UNITS_PER_SECOND * static_cast<double>(normalizedTimeWarp));
        if (!std::isfinite(tickDuration) || tickDuration <= 0.0) {
            return std::nullopt;
        }

        return tickDuration;
    }
} // namespace wayago::cbt::detail
