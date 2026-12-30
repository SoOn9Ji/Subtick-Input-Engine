#pragma once
#include <cmath>
#include <algorithm>
namespace uie {
// Read-only estimate of the next movement endpoint before external collisions.
// Never pass this value back to PlayerObject or change an input phase.
struct WaveEstimate {
    float y=0, dt=0;
    bool valid=false;
    // Only use the live speed sampled before the remaining movement.
    static double speedMagnitude(float speed,double prior){
        if(speed==.7f) return 4.186;
        if(speed==.9f) return 5.193;
        if(speed==1.1f) return 6.457;
        if(speed==1.3f) return 7.8;
        if(speed==1.6f) return 9.6;
        return std::abs(prior);
    }
    static WaveEstimate make(float y,double v,float dt,bool down,bool flipped,float size=1.f){
        if(!(dt>0 && dt<.25f && std::isfinite(v) && v!=0 && std::isfinite(y))) return {};
        if(size!=1.f && size!=.6f) return {};
        float result=float(y+(down!=flipped?1:-1)*std::abs(v)*dt*(size==.6f?2:1));
        return {result,dt,std::isfinite(result)};
    }
};
// Empirical one-segment Ship hypothesis for normal gravity strength only.
inline WaveEstimate shipEstimate(float y,double v,float dt,bool down,bool flipped,float size){
    if(!(dt>0 && dt<.25f && std::isfinite(v) && std::abs(v)<8 &&
         std::isfinite(y) && (size==1.f || size==.6f))) return {};
    bool mini=size==.6f;
    double acceleration=down ? (mini?.507:.432) : (mini?.3861:.33);
    if(!down && std::abs(v)<.25) acceleration=mini?.325:.276;
    double next=std::round((v+(down!=flipped?1:-1)*acceleration*dt)*1000.)*.001;
    if(std::abs(next)>=8) return {};
    // Release acceleration has two observed bands. Abstain if their
    // endpoints straddle zero even after velocity quantization.
    if(!down){
        double dir=flipped?1.:-1.;
        double lo=v+dir*(mini?.32:.27)*dt,hi=v+dir*(mini?.50:.42)*dt;
        if(std::min(lo,hi)<=.0005 && std::max(lo,hi)>=-.0005) return {};
    }
    return {float(y+.9*next*dt),dt,true};
}
// Offline and live shadow only. Compare the next pre-collision Y against
// the layer-entry pose, including any existing external displacement.
struct PreviewAudit {
    unsigned n=0,better=0,worse=0,overshoot=0;
    double baseline=0,error=0,peakOffset=0;
    void add(float shown,float target,float actual,double cap){
        if(!std::isfinite(shown)||!std::isfinite(target)||!std::isfinite(actual)||!(cap>0)) return;
        double delta=double(actual)-shown;
        double shift=std::clamp(double(target)-shown,-cap,cap);
        double after=std::abs(delta-shift);
        ++n;better+=after<std::abs(delta);worse+=after>std::abs(delta);
        overshoot+=std::abs(shift)>std::abs(delta);
        baseline+=std::abs(delta);error+=after;
        peakOffset=std::max(peakOffset,std::abs(shift));
    }
};
inline bool continuousPose(float x,float y,float px,float py){
    return std::abs(x-px)<=.001f && std::abs(y-py)<=.001f;
}
// One-shot confirmation at the next recorded movement, after external contacts.
struct PendingView {
    unsigned long long generation=0,tick=0;
    float shown=0,target=0;
    bool wave=false,armed=false;
    void confirm(unsigned long long g,unsigned long long t,bool mode,float y,PreviewAudit& audit){
        if(!armed) return;
        armed=false;
        if(g==generation && tick==t && wave==mode) audit.add(shown,target,y,.25);
    }
};
struct WaveAudit {
    PreviewAudit filtered,afterContact;
    unsigned discontinuous=0;
    PreviewAudit full,limited;
    unsigned displaced=0,invalidVisit=0;
    unsigned issued=0,checked=0,exact=0,wrongDirection=0,visits=0,verifiedVisits=0;
    double leadUs=0;
    double worst=0;
    void observe(WaveEstimate e,float origin,float actual,float dt){
        if(!e.valid || e.dt!=dt || !std::isfinite(actual)) return;
        ++checked;
        exact+=actual==e.y;
        wrongDirection+=(actual>origin && e.y<origin)||(actual<origin && e.y>origin);
        worst=std::max(worst,std::abs(double(e.y)-actual));
    }
};
}
