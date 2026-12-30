#pragma once
#include "tick_clock.hpp"
namespace wayago::cbt::detail {
struct StepPlan {
    CaptureWindow capture;
    double span;
    SubtickPhase phase;
    bool expanded;
};
// With zero carry the capture always starts at start. An already due edge
// cannot extend that window and maps to zero for every valid span.
template<class Pending>
inline bool restartAtBoundary(Pending const& pending,unsigned matched,double start,
                              double horizon,double tick,double carry){
    if(!matched || pending.size()!=matched || matched>3 || carry!=0 ||
       !(horizon>start && start>0 && tick==1./240)) return false;
    for(auto const& edge:pending)
        if(edge.player2 || edge.button!=1 || !(edge.timestamp>0 && edge.timestamp<=start)) return false;
    return true;
}
// Only an isolated, strictly overdue P1 edge. With zero carry the capture
// starts at start and includeEdge cannot extend it. Keep the real timestamp.
template<class Pending>
inline bool overdueSolo(Pending const& pending,double start,double horizon,double tick,double carry){
    return pending.size()==1 && pending.front().timestamp<start &&
        restartAtBoundary(pending,1,start,horizon,tick,carry);
}
inline bool canDeferClock(bool continuing,bool transfer,bool pending,unsigned completed,
                          bool nativeEmpty,double tick){
    return continuing && !transfer && !pending && !completed && nativeEmpty &&
           std::abs(tick-1./240)<=1e-10;
}
// Advance the clock before looking at input. Each plan is local to one step.
// The capture window may cover a confirmed edge at the boundary, but neither
// that edge nor its direction can influence the next step's phase or carry.
inline StepPlan planStep(VariableCadence& cadence, SubtickPhase& clock, double& carry,
                        double start, double tick, double horizon, double isolatedStamp, bool previous=false, bool refined=true) {
    double span = cadence.window(start,tick,horizon);
    bool variable = cadence.adjust();
    auto base = captureWindow(start,span,horizon,tick,carry,variable);
    auto local = clock;
    clock.prepare(base.duration,tick,variable);
    double oldCarry=carry;
    carry = base.carry;
    bool highRate = cadence.previousDt > 0 && cadence.previousDt < 1./180 &&
                    std::abs(tick-1./240) <= 1e-7;
    if (highRate && (variable || cadence.offGrid))
        clock.edgeGuard = previous ? (variable ? 0.94 : 0.78) : (refined ? (variable ? 0.985 : 0.97) : (variable ? 0.97 : 0.86));
    if (!(isolatedStamp > 0 && isolatedStamp < horizon))
        return {base,span,clock,false};
    double prior = cadence.includeEdge(start,span,tick,horizon,isolatedStamp);
    if (prior > span) {
        auto w=captureWindow(start,prior,horizon,tick,oldCarry,variable);
        local.prepare(w.duration,tick,variable);
        local.edgeGuard=clock.edgeGuard;
        return {w,span,local,true};
    }
    auto edge = isolatedStamp;
    double end = start+span;
    double slack = horizon-end;
    if (highRate && edge >= end && edge < horizon &&
        slack < tick*0.5 && edge-end <= (variable ? 0.000179 : 0.000299) &&
        base.duration + slack <= tick*1.5) {
        double extra = std::min(slack, edge-end+0.000001);
        base.duration += extra;
        local.prepare(base.duration,tick,variable);
        local.edgeGuard=clock.edgeGuard;
        return {base,span,local,true};
    }
    return {base,span,clock,false};
}
inline double completeEmptyClock(VariableCadence& cadence,SubtickPhase& phase,double& carry,
        double start,double tick,double horizon,SubtickPhase& local,SubtickPhase& reference){
    auto plan=planStep(cadence,phase,carry,start,tick,horizon,0.);
    local=plan.phase;
    reference.prepare(plan.capture.duration,tick);
    return plan.span;
}
}

