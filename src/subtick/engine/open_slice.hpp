#pragma once
#include "timeline.hpp"
#include "step_plan.hpp"

namespace wayago::cbt::detail {
// Preview a single native single-player step on copies of the clock. Only the real
// PlayerObject update advances the clock, even when the prefix runs early.
struct OpenSlice {
    InputRecord edge{};
    double linear = 0;
    float elapsed = 0;
    bool preservePair = false;
    double exactPhase=0;
    explicit operator bool() const { return elapsed>0; }
    static bool ready(std::uint64_t frames, StartupPhase const& phase, double carry=0, double residual=0) {
        return frames>=32 || (phase.done && phase.count>=5 && carry<=1e-8 && std::abs(residual)<=1e-8);
    }
    // Deferred solo edge after catch-up. Admit only if the unclamped
    // phase survives every capture length allowed by the next step.
    static OpenSlice bounded(Timeline const& q,double start,double now,
            SubtickPhase phase,double carry,VariableCadence const* next=nullptr) {
        if(q.pendingCount()!=1 || q.unconsumedCount()) return {};
        return boundedEdge(q.pendingInputs().front(),start,now,phase,carry,next);
    }
    static OpenSlice boundedEdge(InputRecord e,double start,double now,SubtickPhase phase,
                                 double carry,VariableCadence const* next,bool continuation=false,bool carried=false,bool pairFloor=false) {
        constexpr double tick=1./240;
        if (!(carry>=0 && carry<=(continuation ? tick*0.61 : (next ? tick*0.24 : 0.))) ||
            !(now>start && now<start+tick*(continuation ? 1.5 : 1.))) return {};
        if (e.button!=1 || e.player2 || !(e.timestamp>start-(carried ? carry : 0.) && e.timestamp<now)) return {};
        double x=(e.timestamp-start)/tick;
        double back=carry/tick;
        // The entire carry fits even for the widest 1.25-tick span.
        // A shortened window includes carry; a rejected gap drops it.
        // At >=0.751 tick the gap is below 0.5 tick for all horizons.
        if (!continuation && carry>0 && now-start<tick*0.751) return {};
        double mapped=x+back+phase.residual/tick;
        // captureWindow may shorten a span to the next horizon, never
        // earlier than now. A non-shortened native span is 0.75..1.25.
        double minSpan=0.74999,maxSpan=1.25001;
        // finish() cannot move center again before a physics step.
        // Outside the quiet band window() always applies both clamps.
        if(next && std::abs(next->center)>=0.00015){
            auto bound=[&](double delta){
                return 1+std::clamp(next->center-next->correction+delta,-0.00065,0.00104)/tick;
            };
            minSpan=bound(-0.00045)-1e-5;
            maxSpan=bound(0.001)+1e-5;
        }
        if(continuation && next){
            // Until the next step, finish(drift,0) leaves center and correction
            // unchanged. The horizon can only advance. Bound both raw window
            // paths, then propagate the minimum through both monotone clamps.
            // A quiet return can bypass the clamps, so include raw as well.
            double d=next->center-next->correction;
            double raw=std::min(std::clamp(now-start-tick,-tick*.25,0.),std::clamp(d+.00050,-.00045,.00045));
            double limited=std::clamp(std::clamp(raw,d-.00045,d+.001),-.00065,.00104);
            if(std::abs(next->center)<.00015) limited=std::min(raw,limited);
            minSpan=std::max(minSpan,1+limited/tick-1e-5);
        }
        if(continuation && next && std::abs(next->center)<0.00015){
            // In the quiet band an unadjusted short span is the horizon
            // itself. It cannot precede this frame. Adjusted spans are
            // >= tick-450us and the final correction is >= -650us.
            minSpan=std::max(minSpan,std::min(0.84399,(now-start)/tick-1e-5));
        }
        // For continuation, bound the gap and available carry from the actual
        // range. Both shortened and full windows must retain the entire carry.
        if(continuation && carry>0 && (back+maxSpan>=1.5 ||
            (now-start)/tick<=maxSpan-0.49999 || now-start<=tick*0.50001)) return {};
        double floor=std::min(minSpan,(now-start)/tick-1e-6);
        if (!(mapped>0 && mapped<1 && x<minSpan)) return {};
        for(bool variable:{false,true}){
            double low=std::max(floor,variable?0.38999:0.49999);
            double a=(x+back)/(maxSpan+back),b=(x+back)/(low+back);
            double guard=variable?0.9:0.5,limit=variable?0.12:0.06;
            // Both clamp endpoints increase with fraction. Check the
            // largest lower bound and smallest upper bound.
            // captureWindow rejects normal spans below half a tick. With
            // zero carry the largest fraction is 2*x. For x below .06
            // the lower clamp is exactly x or smaller, including equality.
            bool halfSafe=pairFloor && !variable && carry==0 && phase.residual>=0 && x>0 && x<.05999;
            if (!((halfSafe || mapped>b-std::min(limit,guard*std::min(b,1-b))+1e-7) &&
                  mapped<a+std::min(limit,guard*std::min(a,1-a))-1e-7)) return {};
        }
        float dt=static_cast<float>(mapped*0.25);
        if (!(dt>0 && dt<0.25f)) return {};
        return {e,carried && carry>0 ? (x+back)/(1+back) : x,dt,next!=nullptr,mapped};
    }
    // Startup only, no forecast: require the same phase across the full
    // next-window range. No carry, no pair, no extra elapsed time.
    static OpenSlice startupSolo(Timeline const& q,double start,double now,SubtickPhase phase,
                             double carry,VariableCadence const& next) {
        if(q.pendingCount()!=1 || q.unconsumedCount() || carry!=0 || now>=start+1./240 ||
           !(next.previousDt>=.0018 && next.previousDt<=.0024)) return {};
        return boundedEdge(q.pendingInputs().front(),start,now,phase,carry,&next,true);
    }
    static OpenSlice extend(Timeline const& q,double start,double now,SubtickPhase phase,
                            double carry,VariableCadence const& cadence,float elapsed,
                            double previousHorizon,bool previousDown) {
        if(q.pendingCount()!=1 || q.unconsumedCount() || !(elapsed>0 && elapsed<0.25f) ||
           !(previousHorizon>0 && previousHorizon<now)) return {};
        auto e=q.pendingInputs().front();
        if(e.push==previousDown || !(e.timestamp>=previousHorizon)) return {};
        auto s=boundedEdge(e,start,now,phase,carry,&cadence,true);
        return s.elapsed>elapsed ? s : OpenSlice{};
    }
    static OpenSlice pair(Timeline const& q,double start,double now,SubtickPhase phase,
                          double carry,VariableCadence next,OpenSlice& tail,bool widen=true,bool pairFloor=false) {
        tail={};
        if(q.pendingCount()!=2 || q.unconsumedCount()) return {};
        auto edges=q.pendingInputs();
        if(edges[0].push==edges[1].push || !(edges[0].timestamp<edges[1].timestamp)) return {};
        // Both edges are already visible. Use the same horizon bounds as
        // continuation, including full carry only when every future window
        // retains it. No extrapolation or new segment boundary.
        bool const half=widen && pairFloor && next.previousDt>=.0018 && next.previousDt<=.0024;
        auto a=boundedEdge(edges[0],start,now,phase,carry,&next,widen,widen,half);
        if(!a) return {};
        auto b=boundedEdge(edges[1],start,now,phase,carry,&next,widen,widen,half);
        if(!b || !(a.elapsed<b.elapsed)) return {};
        tail=b;
        return a;
    }
    static OpenSlice afterStep(Timeline const& q,double start,double now,
            VariableCadence cadence,SubtickPhase phase,double carry,bool consensus=true,bool extended=true) {
        if (q.pendingCount()!=1 || carry!=0 || !(now>start && now-start<0.5/240.)) return {};
        // Only after one completed step, with no carry. Require all forecasts
        // to agree within one microsecond on frames above the old dt cap.
        bool slow=extended && cadence.previousDt>=0.0039 && cadence.previousDt<1.5/240;
        auto s=preview(q,start,now,cadence,phase,carry,false,false,slow);
        if (!s || s.edge.timestamp<start) return {};
        // Only accept a phase that survives shifts of the next capture horizon.
        constexpr double tick=1./240;
        double lo=4.*s.elapsed,hi=lo;
        for (double width : {0.72,1.0,1.28}) {
            auto c=cadence;
            if (slow) {
                c.finish(now-start,1);
                c.observe(start+width*tick-now);
            }
            auto p=phase;
            double back=carry;
            auto forecast=planStep(c,p,back,start,tick,start+width*tick,s.edge.timestamp,false,consensus);
            double f=(s.edge.timestamp-forecast.capture.start)/forecast.capture.duration;
            if (!(f>0 && f<1)) return {};
            double mapped=forecast.phase.map(f);
            lo=std::min(lo,mapped);
            hi=std::max(hi,mapped);
        }
        // Avoid short leading substeps near the capture boundary.
        if (slow && (lo<0.25 || (hi-lo)*tick>0.000001)) return {};
        if (std::max(hi-4.*s.elapsed,4.*s.elapsed-lo)*tick>0.00012) {
            // The midpoint minimizes the largest phase error. Reserve 15 us
            // of the 120 us budget for model uncertainty and rounding.
            if (!consensus || (hi-lo)*tick>0.000210) return {};
            s.exactPhase=(lo+hi)*.5;
            s.elapsed=static_cast<float>(s.exactPhase*.25);
        }
        return s;
    }
    static OpenSlice preview(Timeline const& q, double start, double now,
            VariableCadence cadence, SubtickPhase phase, double carry, bool legacy=false, bool current=true,bool postSlow=false) {
        constexpr double tick=1./240;
        if (q.pendingCount()!=1 || q.unconsumedCount() || !(cadence.previousDt>0 &&
            (cadence.previousDt<0.0039 || postSlow) && now>start-(current && cadence.offGrid ? carry : 0.) && now<start+tick)) return {};
        auto e=q.pendingInputs().front();
        if (e.button!=1 || e.player2 || !(e.timestamp>=start-(legacy?0.:carry) && e.timestamp<now)) return {};
        double dt=cadence.previousDt;
        // A carried edge can arrive before the nominal start. Only move its
        // delivery forward if the next frame would still be inside this tick.
        if (now<=start && (!(now+dt>start && now+dt<start+tick) || dt>=tick*.45)) return {};
        double expected=start+tick+cadence.center-cadence.correction;
        double boundary=now+dt*std::clamp(std::round((expected-now)/dt),1.,4.);
        auto alternate=cadence;
        auto phaseCopy=phase;
        double back=carry;
        auto plan=planStep(cadence,phase,carry,start,tick,boundary,e.timestamp,true);
        if(cadence.offGrid) plan.phase.edgeGuard=0.94;
        if(cadence.active() && std::abs(boundary-expected)>0.00055 && legacy) return {};
        if (now<=start || (!legacy && cadence.active() && std::abs(boundary-expected)>0.00055)) {
            auto alt=planStep(alternate,phaseCopy,back,start,tick,std::max(expected,now),e.timestamp,true);
            double a=(e.timestamp-alt.capture.start)/alt.capture.duration;
            double b=(e.timestamp-plan.capture.start)/plan.capture.duration;
            if (!(a>0 && a<1 && b>0 && b<1) || std::abs(alt.phase.map(a)-plan.phase.map(b))*tick>(now<=start ? 0.000001 : 0.00012)) return {};
        }
        double f=(e.timestamp-plan.capture.start)/plan.capture.duration;
        if (!(f>0 && f<1)) return {};
        // Mapping refinement must never disqualify an already eligible edge.
        // On uncertain boundaries keep the exact phase checked above.
        if (current && cadence.offGrid && now>start &&
            !(cadence.active() && std::abs(boundary-expected)>0.00055))
            plan.phase.edgeGuard=0.97;
        float elapsed=static_cast<float>(plan.phase.map(f)*0.25);
        if (!(elapsed>0 && elapsed<0.25f)) return {};
        return {e,f,elapsed,false,plan.phase.map(f)};
    }
};
}



