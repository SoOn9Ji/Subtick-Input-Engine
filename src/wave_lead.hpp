#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace uie {
struct PortalStamp {
    std::uintptr_t last=0;
    float x=0,y=0;
    bool matches(PortalStamp now,bool teleported) const {
        return !teleported && last==now.last && std::isfinite(x) && std::isfinite(y) &&
            x==now.x && y==now.y;
    }
};
inline bool stableFlightPortal(PortalStamp prior,PortalStamp now,bool teleported,
                               bool gravityPortal,bool dualSpawn){
    return !gravityPortal && !dualSpawn && prior.matches(now,teleported);
}
struct ExitPose {
    double x,y;
    float lastX,lastY,left,bottom,width,height,radius;
    int id,type;
    bool active;
    bool operator==(ExitPose const&) const = default;
};
// Read-only proxy for an upcoming Mini Wave turn. Distances are in level
// units. The padding is a visual safety margin, not a collision shape.
struct MiniClearance {
    float up=1000,down=1000;
    float rearUp=1000,rearDown=1000;
    float trailingUp=1000,trailingDown=1000;
    float exitUp=1000,exitDown=1000;
    unsigned releaseUp=0,releaseDown=0;
    unsigned watched=0;
    // Return a negative value when the old exclusion must be retained.
    // Displacement is observed per sample, not a velocity prediction.
    static float movingReserve(double dx,double dy,double relativeY){
        if(!(std::abs(dx)<=.5 && std::abs(dy)>.001 && std::abs(dy)<=.5 &&
             std::isfinite(relativeY) && relativeY*dy>0)) return -1.f;
        return .25f+float(std::abs(dy))*2.f;
    }
    static float teleportReserve(bool stationaryPose,bool activated,bool transition){
        return stationaryPose && !activated && !transition ? .75f : -1.f;
    }
    static bool coversCircle(double x,double y,double radius,float left,float bottom,float w,float h){
        return radius>0 && x-radius>=left && x+radius<=double(left)+w &&
            y-radius>=bottom && y+radius<=double(bottom)+h;
    }
    static bool stationary(double x,double y,float lastX,float lastY,float startX,float startY){
        return std::isfinite(x) && std::isfinite(y) &&
            std::abs(x-lastX)<=.001 && std::abs(y-lastY)<=.001 &&
            std::abs(x-startX)<=.001 && std::abs(y-startY)<=.001;
    }
    unsigned scanned=0,ignored=0;
    bool seen=false,overflow=false;
    void include(float px,float py,float x,float y,float w,float h,bool portal,bool solid=false,
                 bool obstacle=false,bool fixedExit=false,float reserve=-1.f){
        if(!(std::isfinite(px)&&std::isfinite(py)&&std::isfinite(x)&&std::isfinite(y)
             && w>0 && w<10000 && h>0 && h<10000)){++ignored;return;}
        constexpr float pad=9.f, travelX=2.4f;
        if(x>px+pad+travelX || x+w<px-pad-travelX) return;
        float margin=pad+(portal?2.f:0.f);
        float lo=y-py-margin,hi=y+h-py+margin;
        // Keep separate minima: solid walls and hazards have different
        // release conditions. Never discard the forward edge of a box.
        if(hi>=0){
            float dist=py-(y+h);
            if(solid && !portal && dist>6.f) rearUp=std::min(rearUp,dist);
            else if(obstacle && !portal && dist>6.f) trailingUp=std::min(trailingUp,dist);
            else if((fixedExit || reserve>=0) && dist>margin-2.f){
                exitUp=std::min(exitUp,dist-margin-std::max(0.f,reserve));
                if(reserve>=0){ releaseUp|=portal?1u:2u; ++watched; }
            }
            else up=std::min(up,std::max(0.f,lo));
        }
        if(lo<=0){
            float dist=y-py;
            if(solid && !portal && dist>6.f) rearDown=std::min(rearDown,dist);
            else if(obstacle && !portal && dist>6.f) trailingDown=std::min(trailingDown,dist);
            else if((fixedExit || reserve>=0) && dist>margin-2.f){
                exitDown=std::min(exitDown,dist-margin-std::max(0.f,reserve));
                if(reserve>=0){ releaseDown|=portal?1u:2u; ++watched; }
            }
            else down=std::min(down,std::max(0.f,-hi));
        }
    }
    float limit(float dy,float displayed,float predicted) const {
        if(!seen || overflow || !dy) return dy;
        float sign=dy>0?1.f:-1.f;
        float rear=dy>0?rearUp:rearDown;
        float ahead=dy>0?up:down;
        float trailing=dy>0?trailingUp:trailingDown;
        float scale=1.f;
        if(rear<1000){
            if(ignored || displayed*sign<0 || predicted*sign<=0) ahead=0;
            else {
                float u=std::clamp((rear-6.f)/3.f,0.f,1.f);
                scale=u*u*(3.f-2.f*u);
            }
        }
        if(trailing<1000){
            // Do not use the proposed lead to clear the obstacle. The
            // displayed pose must already be outside the original margin.
            if(ignored || !(displayed*sign>0 && predicted*sign>0)) ahead=0;
            else {
                float t=std::clamp((trailing+displayed*sign-9.f)*2.f,0.f,1.f);
                scale=std::min(scale,t*t*(3.f-2.f*t));
            }
        }
        // Signed distance to the original padded boundary. The displayed
        // node must clear it on its own, plus one full Wave lead of reserve.
        float exitGap=dy>0?exitUp:exitDown;
        if(exitGap<1000){
            if(ignored || !(displayed*sign>0 && predicted*sign>0)) ahead=0;
            else {
                float t=std::clamp(exitGap+displayed*sign-.25f,0.f,1.f);
                float u=std::clamp((exitGap+2.f)*2.f,0.f,1.f);
                scale=std::min(scale,std::min(t*t*(3.f-2.f*t),u*u*(3.f-2.f*u)));
            }
        }
        float gap=ahead-displayed*sign;
        float remaining=(predicted-displayed)*sign;
        if(!(gap>0 && remaining>0)) return 0;
        if(gap>=remaining) return dy*scale;
        float t=gap/remaining;
        return sign*scale*std::min(gap*.5f,std::abs(dy)*t*t*(3.f-2.f*t));
    }
};
// Compare adjacent layer updates, never the gap between clicks.
struct LeadCadence {
    float conservative=1;
    std::uint64_t generation=0;
    float previous=0;
    float sample(std::uint64_t g,float dt){
        conservative=1;
        if(!(dt>0 && std::isfinite(dt))){ previous=0;return 0; }
        float prior=g==generation?previous:0;
        generation=g;previous=dt;
        if(!prior) return 1;
        float ratio=std::min(prior,dt)/std::max(prior,dt);
        // Keep the full bounded preview throughout 240-480 FPS. Blend back
        // to the old stall limiter outside this range without a hard edge.
        float slow=std::max(prior,dt)*240.f;
        float fast=std::min(prior,dt)*480.f;
        // A slow update need not mean a stale preview (checked at draw).
        // Spread the low-FPS penalty across 240..60 instead of 240..192.
        // Preserve the full stall penalty for gaps of 1/30 s or longer.
        float low=slow<=4.f ? (slow-1.f)/6.f : .5f+(slow-4.f)*.125f;
        float outside=std::clamp(std::max(low,4.f*(1.f-fast)),0.f,1.f);
        float limit=.5f+.5f*std::clamp((ratio-.5f)/.3f,0.f,1.f);
        conservative=limit+(1.f-limit)*(1.f-std::clamp(std::max(slow-1.f,1.f-fast)*4.f,0.f,1.f));
        return limit+(1.f-limit)*(1.f-outside);
    }
};
inline float waveRecovery(float gain,float conservative,float shown,float origin,float target,
                          float dt,float shift,float size){
    if(gain<=conservative || target==origin) return gain;
    float progress=(shown-origin)/(target-origin);
    // Avoid adding more extrapolation when Classic already covers most of the turn.
    float base=gain+(conservative-gain)*std::clamp((progress-.5f)*4.f,0.f,1.f);
    if(base>=gain || !(dt>0 && dt<.25f) || !(std::abs(shift)>0)) return base;
    // Reserve room for a transition to slow Wave at the current size. This bound
    // covers speed changes only; collisions still require confirmation.
    float room=4.186f*dt*(size==.6f?2.f:1.f)-std::abs(shown-origin)-.01f;
    return std::clamp(room/std::abs(shift),base,gain);
}
// Limit the change in level units rather than scaling every turn equally.
// Only use a stable incoming leg. Mini can double the error at a speed portal.
inline float waveBudget(float gain,float conservative,float shown,float origin,float target,
                        float dt,float shift,float size,double incoming,double velocity,
                        float observedY=0,bool priorFree=false){
    float base=waveRecovery(gain,conservative,shown,origin,target,dt,shift,size);
    if(!(base<gain && dt>0 && dt<.25f && std::abs(shift)>0 &&
         std::isfinite(incoming) && std::abs(incoming-velocity)<.001 &&
         velocity*shift<0 && (size==1.f || size==.6f))) return base;
    if(size==.6f){
        if(!(std::abs(velocity)<=9.601)) return base;
        if(!(std::abs(observedY-2.*velocity*(.25f-dt))<=.001)) return base;
        float amount=std::clamp((1.f/6.f-dt)*24.f,0.f,1.f);
        float floor=1.f-.0625f/std::abs(shift);
        if(priorFree && dt>.125f){
            // Count the displacement already displayed against the observed
            // incoming leg. Fade out before the displayed turn dwarfs it.
            float leg=std::abs(observedY);
            float need=std::abs(shown-origin)+std::abs(shift)*gain;
            float confidence=std::clamp((2.f*leg-need-.0625f)/std::max(.01f,.5f*leg),0.f,1.f);
            amount=std::max(amount,confidence);
        }
        return base+amount*(std::clamp(floor,base,gain)-base);
    }
    float remaining=std::abs(target-shown);
    float budget=std::min(remaining*.5f,std::abs(shift)*gain);
    float desired=std::min(budget,std::abs(shift)-.0625f);
    return std::clamp(desired/std::abs(shift),base,gain);
}
// When the full-speed forecast and a slower turn agree on the remaining
// direction, spend only their shared headroom. Keep the existing fallback.
inline float miniRecovery(float base,float gain,float shown,float origin,float target,
                          float dt,float shift,double velocity,float leg,bool priorFree){
    if(!priorFree || !(dt>.125f && dt<.25f && std::abs(velocity)<=9.601 &&
       std::abs(leg-2.*velocity*(.25f-dt))<=.001 && velocity*shift<0 &&
       std::abs(shift)>.10f && base<gain)) return base;
    float travel=std::abs(target-origin);
    float used=std::abs(shown-origin);
    // A very early click provides little evidence from the current step.
    float reserve=std::min(travel*.9f,2.f*std::abs(leg)) - used - .0625f;
    float desired=std::min(reserve,std::abs(shift)-.10f);
    return std::clamp(desired/std::abs(shift),base,gain);
}
inline bool freshLead(double visitAge,double drawAge){
    return visitAge>=0 && drawAge>=visitAge && drawAge<1./240;
}
// Ease only the visual displacement near expiry. No state survives a draw.
inline float drawLead(float dy,double visitAge,double drawAge){
    if(!freshLead(visitAge,drawAge) || !(std::abs(dy)<=.25f)) return 0;
    if(drawAge<=.75/240) return dy;
    double t=(1.-240.*drawAge)*4.;
    return float(dy*t*t*(3.-2.*t));
}
// Never move ahead of the estimated endpoint, or move against a displayed turn.
// The maximum is in level units, not screen pixels.
// Sample the visual chord of the original unsplit movement. Never run
// another physics step or extrapolate past its endpoint.
inline double frameEnvelope(double frame){
    if(!(frame>0 && frame<1./240)) return 0;
    double t=std::clamp(480.*frame-1.,0.,1.);
    return 1.-t*t*(3.-2.*t);
}
struct FrameRecovery {
    std::uint64_t generation=0;
    double ceiling=1;
    double sample(std::uint64_t id,double seconds){
        if(id!=generation){generation=id;ceiling=1;}
        // Never retain an old pose. Only limit how fast the gain can return.
        ceiling=std::min(frameEnvelope(seconds),ceiling+.25);
        return ceiling;
    }
};
inline float frameDraw480(float dy,double frame,double visitAge,double drawAge,bool queued,double ceiling=1){
    if(queued || !(frame>=.0018 && frame<1./240) || !(drawAge<frame)) return 0;
    // Scale only the sprite offset, never the input or physics clock.
    dy=float(dy*std::min(frameEnvelope(frame),ceiling));
    frame=std::min(frame,.0024);
    // Reuse the smooth expiry curve, scaled to one measured render frame.
    return drawLead(dy,visitAge/(240.*frame),drawAge/(240.*frame));
}
inline float frameTarget480(float origin,float end,float rest,double frame,
                            bool queued,bool transition){
    if(queued || transition || !(frame>=.0018 && frame<1./240) ||
       !(rest>0 && rest<.25f) || !std::isfinite(origin) || !std::isfinite(end)) return origin;
    double fraction=std::min(1.,60.*std::min(frame,.0024)/rest);
    return float(origin+(double(end)-origin)*fraction);
}
inline float waveLead(float shown, float origin, float target, bool up, double age) {
    if (!(age>=0 && age<1./240) || !std::isfinite(shown) ||
        !std::isfinite(origin) || !std::isfinite(target)) return 0;
    float sign=up ? 1.f : -1.f;
    float remaining=(target-shown)*sign;
    float travel=(target-origin)*sign;
    if (!(travel>.01f && travel<=5.f && remaining>.01f && remaining<=5.f)) return 0;
    return sign*std::min({.25f,remaining*.5f,travel*.5f});
}

// Ship keeps its momentum after a click. Only advance along established
// motion, leaving a margin for the empirical estimate and Classic's offset.
inline float shipLead(float shown,float origin,float target,double velocity,double age) {
    if(!(age>=0 && age<1./240 && std::abs(velocity)>=.25 && std::abs(velocity)<7.5))
        return 0;
    float sign=velocity>0 ? 1.f : -1.f;
    float travel=(target-origin)*sign,remaining=(target-shown)*sign;
    if(!(travel>.03f && travel<=1.8f && remaining>.03f && remaining<=travel+.001f)) return 0;
    // Do not stack another lead on an already advanced render pose.
    if(remaining+.001f<travel*.5f) return 0;
    // Count existing extrapolation against the total visual offset budget.
    float budget=.25f-(shown-origin)*sign;
    if(!(budget>.001f)) return 0;
    return sign*std::min({.125f,budget,(std::min(travel,remaining)-.03f)*.5f});
}

// Convert a parent-space vertical displacement to the player's child space.
// Reject singular, excessively scaled or non-finite transforms.
struct ArtOffset {float x=0,y=0;};
inline ArtOffset artOffset(float dy,double a,double b,double c,double d) {
    double det=a*d-b*c;
    if(!std::isfinite(det) || std::abs(det)<1.e-4 || !(std::abs(dy)<=.25f)) return {};
    double x=-c*dy/det,y=a*dy/det;
    if(!(x*x+y*y<=4.)) return {};
    return {float(x),float(y)};
}

// Caller retains the graphics node for the whole traversal. Never overwrite
// a subsequent position change made by another hook.
template<class Node,class Point>
struct ScopedArt {
    Node* node;
    Point original,shifted;
    ScopedArt(Node* n,Point p,ArtOffset delta):node(n),original(p),shifted(p){
        shifted.x+=delta.x;shifted.y+=delta.y;
        node->setPosition(shifted);
    }
    ScopedArt(ScopedArt const&)=delete;
    ~ScopedArt(){
        auto p=node->getPosition();
        if(p.x==shifted.x && p.y==shifted.y) node->setPosition(original);
    }
};

struct LeadSafety {
    bool enabled=false,blocked=false,pending=false,flipped=false;
    unsigned shown=0,confirmed=0,cancelled=0,rejected=0,noArt=0;
    std::uint64_t generation=0,tick=0;
    float origin=0,shift=0;
    bool ready() const { return enabled && !pending && !blocked; }
    void arm(std::uint64_t g,std::uint64_t t,float y,float dy){
        generation=g;tick=t;origin=y;shift=dy;pending=true;++shown;
    }
    void cancel(){ if(pending) ++cancelled; pending=false; }
    void validate(std::uint64_t g,bool sameFlight){
        if(pending && (generation!=g || !sameFlight)) cancel();
    }
    void check(std::uint64_t g,std::uint64_t t,bool matchingMode,float actual){
        if(!pending) return;
        if(g!=generation || !matchingMode || t>tick){ cancel();return; }
        if(t!=tick) return;
        pending=false;
        ++confirmed;
        // A reversal or overshoot disables the experiment for the level.
        float along=(actual-origin)*(shift>0?1.f:-1.f);
        if(!std::isfinite(along) || along+.001f<std::abs(shift)) blocked=true;
    }
};
}
