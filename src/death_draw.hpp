#pragma once
namespace uie {
// A layer can visit more than once per frame. Never replay a collision or
// death callback. Only repair missing debug geometry at most once per update, three times per attempt.
struct DeathDraw {
    bool prepared=false, requested=false;
    unsigned attempts=0;
    void reset(){ prepared=requested=false; attempts=0; }
    void nextUpdate(){ if(attempts<3) requested=false; }
    void native(bool dead,bool visible){
        if(dead && visible) prepared=true;
    }
    bool claim(bool dead,bool enabled,bool ready,bool visible,bool staleTrail){
        if(!dead || !enabled || !ready || requested ||
           (prepared && visible && !staleTrail)) return false;
        requested=true; ++attempts;
        return true;
    }
};
}
