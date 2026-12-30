#pragma once
#include <algorithm>
#include <cmath>
namespace wayago::cbt::detail {
// Keep independent rounding residuals for held and released movement.
// The first segment is unchanged. Later candidates must round back to
// the same absolute boundary. No segment can be created or removed.
struct SplitBalance {
    double debt[2]{};
    double elapsed=0, ideal=0;
    void begin(){elapsed=ideal=0;}
    float part(double end,float target,float original,bool down,bool symmetric=false){
        double& d=debt[down];
        double exact=end-ideal;
        ideal=end;
        float dt=original;
        if(elapsed>0 && original>1e-6f && (target==.25f || float(elapsed+original)==target)){
            float test=float(exact+d);
            if(test>0 && float(elapsed+test)==target) dt=test;
            else {
                double center=double(target)-elapsed;
                double edge=0.5*(double(std::nextafter(target,test>center?1.f:0.f))-target);
                test=float(center+edge);
                if(float(elapsed+test)!=target) test=std::nextafter(test,float(center));
                if(test>0 && float(elapsed+test)==target) dt=test;
                else dt=float(center);
            }
        }
        if(!(dt>0) || std::abs(double(dt)-original)>2.98e-8 ||
           float(elapsed+dt)!=target) dt=original;
        // At the power-of-two boundary the upper rounding cell is twice as wide.
        // Never change a tiny segment or increase its local duration error.
        if(symmetric && original>1e-6f && end==.25 && target==.25f && elapsed+dt>.25+0x1p-27){
            float alt=std::nextafter(dt,0.f);
            if(std::abs(alt-exact)<=std::abs(dt-exact) && alt>0 && float(elapsed+alt)==target && std::abs(double(alt)-original)<=2.98e-8) dt=alt;
        }
        elapsed+=dt;
        d=std::clamp(d+(exact-dt),-1e-6,1e-6);
        return dt;
    }
};
}
