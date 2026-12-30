#pragma once
#include "timeline.hpp"
#include <algorithm>
#include <cmath>
namespace wayago::cbt::detail {
// Decide only which players need substeps. Never retime or discard an edge.
// Shared controls can affect both players even when player2 is false.
struct MovementPlan {
    bool first, second;
};
inline MovementPlan movementPlan(std::span<ScheduledInput const> inputs,
    bool independent, bool continuing, bool firstEligible, bool secondEligible) {
    bool interior=continuing || (!inputs.empty() && inputs.back().fraction>0);
    MovementPlan plan{interior && firstEligible,interior && secondEligible};
    if (!independent || continuing || !interior) return plan;
    bool p1=false,p2=false;
    for (auto const& edge:inputs) {
        if (edge.input.button!=1) return plan;
        if (!(edge.fraction>0)) continue;
        if (edge.input.player2) p2=true;
        else p1=true;
        if (p1 && p2) break;
    }
    return {p1 && firstEligible,p2 && secondEligible};
}
// Independent jump controls only. Keep the command stream in timestamp
// order; a player moves up to its own edge and finishes the rest at tick end.
inline bool separateDual(std::span<ScheduledInput const> inputs,bool independent,
                         bool continuing,MovementPlan plan) {
    return independent && !continuing && plan.first && plan.second &&
        std::all_of(inputs.begin(),inputs.end(),[](auto const& e){return e.input.button==1;});
}
// Portals can change motion without changing form or position.
inline bool buttonImpulse(double before,double after) { return before!=after; }
inline bool collisionChangedMotion(unsigned flags) { return (flags & 126u)!=0; }
struct MotionContext {
    double speed, size, gravity, multiplier;
    bool ground, slope, locked;
    bool operator==(MotionContext const&) const = default;
    unsigned transitionMask(MotionContext const& next) const {
        return (speed!=next.speed ? 16u : 0u) | (size!=next.size ? 32u : 0u) |
            ((gravity!=next.gravity || multiplier!=next.multiplier) ? 64u : 0u);
    }
    // Ground itself is the flag under review. All other motion parameters
    // must still describe the surface state sampled before the first move.
    bool sameFlightSurface(MotionContext now) const {
        now.ground=ground;
        return !locked && *this==now;
    }
};
// Commands retain their absolute float boundary. Only movement uses the
// difference of the original double phases. Never add a zero-length update.
struct RelativeMotion {
    double previous=0;
    float advance(double phase,float original) {
        if(!(original>0) || !(phase>previous && phase<=1)) return original;
        float dt=float(.25*(phase-previous));
        previous=phase;
        return dt>0 && std::abs(double(dt)-original)<=3.e-8 ? dt : original;
    }
};
// Prepare only a duration. The engine still owns the position, velocity,
// collision checks and the point at which the remainder may run.
struct MotionRemainder {
    // Conservative time coverage only. Does not certify collision ordering
    // or exclude delayed input. Never use as authorization to advance physics.
    static bool coversWindow(double start,double horizon){
        return start>0 && std::isfinite(horizon) && horizon>=start+1.25/240.+1e-6;
    }
    float elapsed=0, duration=0;
    double previous=0;
    bool relative=false;
    static MotionRemainder prepare(float elapsed,RelativeMotion clock,bool relative){
        if(!(elapsed>0 && elapsed<.25f)) return {};
        float rest=.25f-elapsed;
        double phase=clock.previous;
        return {elapsed,relative?clock.advance(1.,rest):rest,phase,relative};
    }
    float resolve(float cursor,RelativeMotion clock,bool useRelative,bool empty,bool sameAttempt) const{
        return empty && sameAttempt && elapsed==cursor && previous==clock.previous &&
               relative==useRelative ? duration : 0.f;
    }
};
struct MovementClock {
    float first,second;
    MovementPlan owners(std::span<ScheduledInput const> remaining) const {
        MovementPlan result{};
        for(auto const& edge:remaining){
            if(edge.fraction!=remaining.front().fraction) break;
            if(edge.input.player2) result.second=true;
            else result.first=true;
            if(result.first && result.second) break;
        }
        return result;
    }
    // No epsilon: even adjacent representable times can straddle a contact.
    static bool needsMotion(float cursor,float target){ return target>cursor; }
    static float advance(float& cursor,float target) {
        float dt=std::max(0.f,target-cursor);
        cursor=std::max(cursor,target);
        return dt;
    }
};
// Keep positive contact from the actual integration. Only carry an existing
// grounded flag across the first falling segment of a non-transitioning player.
inline bool retainGround(bool before,bool after,bool falling,bool sameState) {
    return before && !after && falling && sameState;
}
}

// Distinguish an enclosing layer update from an independent player probe.
// Enable only once this layer has actually supplied a frame inside update.
namespace wayago::cbt::detail {
struct LayerWindow {
    void const* current=nullptr;
    void const* observed=nullptr;
    struct Scope {
        LayerWindow& owner;
        void const* previous;
        Scope(LayerWindow& w,void const* layer):owner(w),previous(w.current){w.current=layer;}
        ~Scope(){owner.current=previous;}
        Scope(Scope const&)=delete;
    };
    void frame(void const* layer){if(current==layer) observed=layer;}
    bool outside(void const* layer) const {return layer && observed==layer && current!=layer;}
};
}
