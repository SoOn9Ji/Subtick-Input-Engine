#pragma once
#include <string>
#include <string_view>
#include <cstdint>
namespace uie {
// Local comparison identity only. Never export the level payload or its name.
inline std::string localIdentity(std::string_view data) {
    if(data.empty()) return {};
    std::uint64_t h=14695981039346656037ull;
    for(unsigned char c:data) h=(h^c)*1099511628211ull;
    return std::to_string(data.size())+"-"+std::to_string(h);
}
// Snapshot the watermark once per scan so equal-time press/release survive.
struct QueueCursor { double time=0; unsigned directions=0; };
struct QueueScan {
    QueueCursor previous;
    double now;
    bool accept(double stamp,bool down,QueueCursor& cursor) const {
        if(!(stamp>0 && stamp>=previous.time && stamp<=now))return false;
        unsigned bit=down?1u:2u;
        if(stamp==previous.time && (previous.directions&bit))return false;
        if(stamp>cursor.time)cursor={stamp,bit};
        else if(stamp==cursor.time)cursor.directions|=bit;
        return true;
    }
};
inline std::string autoProfile(bool enabled,std::string_view conflict){
    if(conflict.empty())return enabled?"UIE96":"Vanilla96";
    if(!enabled && conflict=="syzzi.click_between_frames")return "CBF96";
    return "Invalid96";
}
// Record only successful raw matches. A command in another callback cannot
// validate this event even when its elapsed time happens to be identical.
template<class Samples>
inline void tagMatch(std::string& tags,bool down,Samples const& raw,Samples const& commands,
                     std::size_t oldRaw,std::size_t oldCommands){
    if(raw.size()!=oldRaw+1)return;
    const bool paired=commands.size()==oldCommands+1 && commands.back()==raw.back();
    tags.push_back(paired?(down?'D':'U'):'?');
}
// Windows vKey is layout-independent for the supported physical OEM keys.
inline int benchmarkKey(std::uint64_t native,int logical){
    int code=native && native<=255 ? int(native) : logical;
    switch(code){
        case 0x11b: return 38;
        case 0x11e: return 39;
        case 32: case 38: case 39: case 87: case 110:
        case 190: case 191: case 192: return code;
        default: return 0;
    }
}
struct BenchmarkInput {
    int key=0;
    unsigned ignored=0, initialRaw=0, initialCallback=0, mixed=0;
    bool started=false;
    bool capture(int source,bool down) {
        // Space used to retry after an arrow/OEM run is not a jump sample.
        // If it does trigger a jump the unmatched callback still invalidates the run.
        if(!source || (source==32 && key && key!=32)){++ignored;return false;}
        if(!key && !down){++initialRaw;return false;}
        if(!key)key=source;
        if(source!=key){++mixed;return false;}
        started=true;
        return true;
    }
    bool callback(bool down) {
        if(!started && !down){++initialCallback;return false;}
        started=true;
        return true;
    }
};
}
