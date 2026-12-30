#pragma once
#include <vector>
#include <array>
#include <cstdint>
#include <ostream>
#include <iomanip>
#include <locale>
#include <charconv>
#include <string_view>
#include <type_traits>
#include <cstring>
namespace uie {
// Fixed-size writes on scene exit. Keep the same 17-digit general format
// without invoking a stream sentry and locale facet for every field.
class FlightWriter {
    std::ostream& stream;
    char data[16384];
    std::size_t used=0;
public:
    explicit FlightWriter(std::ostream& s):stream(s){}
    void flush(){
        if(used) stream.write(data,static_cast<std::streamsize>(used));
        used=0;
    }
    FlightWriter& operator<<(char c){
        if(used==sizeof data) flush();
        data[used++]=c;
        return *this;
    }
    FlightWriter& operator<<(char const* value){
        std::string_view s(value);
        if(s.size()>sizeof data-used) flush();
        if(s.size()>sizeof data) stream.write(s.data(),static_cast<std::streamsize>(s.size()));
        else { std::memcpy(data+used,s.data(),s.size());used+=s.size(); }
        return *this;
    }
    template<class T> requires std::is_arithmetic_v<T>
    FlightWriter& operator<<(T value){
        if(sizeof data-used<64) flush();
        std::to_chars_result r;
        if constexpr(std::is_floating_point_v<T>)
            r=std::to_chars(data+used,data+sizeof data,double(value),std::chars_format::general,17);
        else r=std::to_chars(data+used,data+sizeof data,+value);
        if(r.ec!=std::errc{}) stream.setstate(std::ios::failbit);
        else used=std::size_t(r.ptr-data);
        return *this;
    }
};
// One sample after each completed solo movement, before external frame effects.
// Do not compare across generation changes or gaps in tick indices.
struct FlightTrace {
    struct Sequence {
        std::array<float,16> fractions{};
        unsigned presses=0;
    } seq;
    struct Thrust {
        double gravity=0;
        float multiplier=0,size=0;
        int button=-1;
        bool free=false;
        bool acceleratingBefore=false,acceleratingAfter=false;
        // Ship: m_fallSpeed. Wave: m_speedMultiplier. Never used for motion.
        double speedParameter=0;
    };
    struct CallbackMark { std::uint64_t serial=0; bool down=false; };
    bool lastDown=false;
    void noteP1(bool down){ ++p1Serial; lastDown=down; }
    CallbackMark mark() const { return {p1Serial,lastDown}; }
    struct Motion {
        double v0,v1;
        float dt,x0,y0,x1,y1;
        unsigned edges;
        bool wave,flipped;
        std::uint8_t startContact=0;
        unsigned collision=0;
        unsigned buttons=0;
        double beforeButton=0,afterButton=0;
        double postV=0;
        float postX=0,postY=0;
        Thrust thrust{};
        float toMotionUs=-1, afterCommandUs=-1;
        std::uint64_t entrySerial=0,exitSerial=0;
        bool entryDown=false;
    };
    enum class Source { Scheduler, Native, External };
    struct Sample {
        std::uint64_t generation,tick;
        double vy;
        float x,y,speed,dt,first,last;
        unsigned edges;
        bool wave,flipped,ground,open;
        Sequence commands;
        unsigned begin,end;
        bool clipped;
        double size,gravity,multiplier;
        double frameUs,ageUs,untilBoundaryUs,afterBoundaryUs,exactPhase;
        double objectDx=0,objectDy=0,objectDv=0;
        unsigned passes=0,changes=0;
        double fullDx=0,fullDy=0,fullDv=0;
        unsigned fullPasses=0,outerTransitions=0;
        double entryV=0,otherDv=0;
        float entryX=0,entryY=0;
        bool entered=false;
        Source source=Source::Scheduler;
        unsigned otherCount=0;
        std::uint64_t p1Serial=0;
    };
    static constexpr unsigned capacity=65536;
    std::vector<Sample> samples;
    std::vector<Motion> motion;
    unsigned committed=0;
    bool clipped=false;
    bool enabled=false,open=false;
    unsigned skipped=0,edges=0;
    float first=0,last=0;
    std::uint64_t tick=0,p1Serial=0;
    double stamp=0, applied=0;
    double frameUs=-1,ageUs=-1,exactPhase=-1;
    double untilBoundaryUs=-1,afterBoundaryUs=-1;
    void motionBoundary(double boundary,double begin){
        if(open && edges==1 && stamp>0 && applied>=stamp &&
           boundary>=applied && begin>=boundary){
            untilBoundaryUs=(boundary-applied)*1e6;
            afterBoundaryUs=(begin-boundary)*1e6;
        }
    }
    double otherDv=0;
    unsigned otherCount=0;
    void clearTick(){
        otherDv=0; otherCount=0;
        untilBoundaryUs=afterBoundaryUs=exactPhase=-1;
        frameUs=ageUs=-1;
        stamp=applied=0;
        if(motion.size()>committed) motion.resize(committed);
        clipped=false; seq.presses=0;edges=0; first=last=0; open=false;}
    void reset(){tick=0; clearTick();}
    void start(bool active){
        enabled=false; lastDown=false; p1Serial=0; committed=0; reset(); samples.clear(); skipped=0;
        if(!active) return;
        // First writes to reserved pages can fault during movement. Touch
        // once on level setup and reuse both allocations across retries.
        if(samples.capacity()<capacity){
            samples.resize(capacity);
            samples.clear();
        }
        if(motion.capacity()<2*capacity){
            motion.resize(2*capacity);
            motion.clear();
        }
        enabled=true;
    }
    void edge(double fraction,bool early,bool push,double frame=0,double age=-1){
        if(!edges && early && frame>0 && age>=0 && age<=frame){
            frameUs=frame*1e6;
            ageUs=age*1e6;
        }else frameUs=ageUs=-1;
        stamp=applied=0; // only the last edge before movement owns the segment
        if(edges<seq.fractions.size()){
            seq.fractions[edges]=float(fraction);
            if(push) seq.presses|=1u<<edges;
        }
        if(!edges++) first=float(fraction);
        last=float(fraction); open|=early;
    }
    void segment(double v0,double v1,float dt,float x0,float y0,float x1,float y1,bool wave,bool flipped,double begin=0,std::uint8_t contact=0,CallbackMark entry={0,false}){
        if(!enabled || !(dt>0) || samples.size()>=capacity) return;
        if(motion.size()>=2*capacity){clipped=true;return;}
        motion.push_back({v0,v1,dt,x0,y0,x1,y1,edges,wave,flipped,contact});
        motion.back().entrySerial=entry.serial; motion.back().exitSerial=p1Serial; motion.back().entryDown=entry.down;
        if(stamp>0 && applied>=stamp && begin>=applied){
            motion.back().toMotionUs=float((begin-stamp)*1e6);
            motion.back().afterCommandUs=float((begin-applied)*1e6);
        }
        stamp=applied=0;
    }
    // Aggregate the callback group at a measured boundary only.
    void button(double before,double after){
        if(!enabled || clipped || motion.size()<=committed) return;
        auto& m=motion.back();
        if(!m.collision || m.wave || m.edges+m.buttons!=edges) return;
        if(!m.buttons++) m.beforeButton=before;
        m.afterButton=after;
    }
    void thrust(Thrust const& data){
        if(!clipped && motion.size()>committed) motion.back().thrust=data;
    }
    // Mark only the segment just measured in this tick. 1 = pass completed,
    // 2 = position changed, 4 = velocity changed, 8 = contact/form changed.
    void collision(unsigned mask,double v,float x,float y){
        if(clipped || motion.size()<=committed || motion.back().collision) return;
        auto& m=motion.back();
        m.collision=1u|mask;
        m.postV=v; m.postX=x; m.postY=y;
    }
    void append(std::uint64_t generation,double vy,float x,float y,float speed,float dt,
                bool wave,bool flipped,bool ground,double size=0,double gravity=0,double multiplier=0,
                Source source=Source::Scheduler){
        if(samples.size()>=capacity){++skipped;return;}
        samples.push_back({generation,tick,vy,x,y,speed,dt,first,last,edges,wave,flipped,ground,open,seq,committed,unsigned(motion.size()),clipped,size,gravity,multiplier,frameUs,ageUs,untilBoundaryUs,afterBoundaryUs,exactPhase});
        samples.back().otherDv=otherDv;
        samples.back().source=source;
        samples.back().otherCount=otherCount;
        samples.back().p1Serial=p1Serial;
        committed=unsigned(motion.size());
    }
    // Only completed outer object callbacks belonging to the committed step.
    bool ownsBoundary(std::uint64_t gen) const {
        return enabled && tick && !samples.empty() && samples.back().tick==tick &&
            samples.back().generation==gen && motion.size()==committed && !edges;
    }
    void nextEntry(std::uint64_t gen,float x,float y,double v){
        if(!ownsBoundary(gen) || samples.back().entered) return;
        auto& r=samples.back();
        r.entered=true; r.entryX=x; r.entryY=y; r.entryV=v;
    }
    void objectPass(std::uint64_t gen,std::uint64_t step,double dx,double dy,double dv){
        if(step!=tick || !ownsBoundary(gen)) return;
        auto& r=samples.back();
        ++r.passes;
        if(dx || dy || dv) ++r.changes;
        r.objectDx+=dx; r.objectDy+=dy; r.objectDv+=dv;
    }
    void fullPass(std::uint64_t gen,std::uint64_t step,double dx,double dy,double dv,unsigned transitions=0){
        if(step!=tick || !ownsBoundary(gen)) return;
        auto& r=samples.back();
        ++r.fullPasses;
        r.outerTransitions|=transitions;
        r.fullDx+=dx; r.fullDy+=dy; r.fullDv+=dv;
    }
    void write(std::ostream& stream) const {
        FlightWriter out(stream);
        out<<"generation,tick,mode,x,y,vy,speed,step_s,flipped,ground,edges,first_fraction,last_fraction,open,commands,segments,collision_flags,unseparated,ship_state,post_contact,ship_button_v,size_end,gravity_end,gravity_mod_end,motion_start_us,open_frame_age_us,open_motion_split_us,solo_phase64,outer_object_passes_changes_dx_dy_dvy,start_contact_mask,full_passes_dx_dy_dvy,next_entry_x_y_vy,other_count_dvy,motion_source,ship_accelerating_before_after,ship_fall_speed_start,wave_state,outer_transition_mask,start_control_mask,p1_callback_serial,p1_segment_entry_exit_down\n";
        for(auto const& r:samples){
            out<<r.generation<<','<<r.tick<<','<<(r.wave?"wave":"ship")<<','<<r.x<<','<<r.y
               <<','<<r.vy<<','<<r.speed<<','<<r.dt<<','<<r.flipped<<','<<r.ground<<','
               <<r.edges<<','<<r.first<<','<<r.last<<','<<r.open<<',';
            for(unsigned i=0;i<r.edges && i<r.commands.fractions.size();++i)
                out<<((r.commands.presses&(1u<<i))?"D":"U")<<r.commands.fractions[i];
            if(r.edges>r.commands.fractions.size()) out<<"TRUNCATED";
            out<<',';
            for(unsigned k=r.begin;k<r.end;++k){
                auto const& m=motion[k];
                if(k!=r.begin) out<<';';
                out<<m.edges<<':'<<m.dt<<':'<<m.x0<<':'<<m.y0<<':'<<m.v0<<':'
                   <<m.x1<<':'<<m.y1<<':'<<m.v1<<':'<<m.wave<<':'<<m.flipped;
            }
            if(r.clipped) out<<"TRUNCATED";
            out<<',';
            unsigned unseparated=0;
            for(unsigned k=r.begin;k<r.end;++k){
                if(k!=r.begin){
                    out<<';';
                    if(motion[k-1].edges==motion[k].edges) ++unseparated;
                }
                out<<motion[k].collision;
            }
            out<<',';
            if(!r.clipped) out<<unseparated;
            out<<',';
            if(!r.wave && !r.clipped) for(unsigned k=r.begin;k<r.end;++k){
                if(k!=r.begin) out<<';';
                auto const& t=motion[k].thrust;
                out<<t.button<<':'<<t.gravity<<':'<<t.multiplier<<':'<<t.size<<':'<<t.free;
            }
            out<<',';
            if(!r.clipped) for(unsigned k=r.begin;k<r.end;++k){
                auto const& m=motion[k];
                if(k!=r.begin) out<<';';
                if(m.collision) out<<m.postX<<':'<<m.postY<<':'<<m.postV;
                else out<<'-';
            }
            out<<',';
            if(!r.wave && !r.clipped) for(unsigned k=r.begin;k<r.end;++k){
                if(k!=r.begin) out<<';';
                auto const& m=motion[k];
                if(m.buttons) out<<m.buttons<<':'<<m.beforeButton<<':'<<m.afterButton;
                else out<<'-';
            }
            out<<','<<r.size<<','<<r.gravity<<','<<r.multiplier<<',';
            if(!r.clipped) for(unsigned k=r.begin;k<r.end;++k){
                if(k!=r.begin) out<<';';
                auto const& m=motion[k];
                if(m.toMotionUs>=0) out<<m.toMotionUs<<':'<<m.afterCommandUs;
                else out<<'-';
            }
            out<<',';
            if(!r.clipped && r.edges==1 && r.ageUs>=0) out<<r.frameUs<<':'<<r.ageUs;
            else out<<'-';
            out<<',';
            if(!r.clipped && r.edges==1 && r.untilBoundaryUs>=0) out<<r.untilBoundaryUs<<':'<<r.afterBoundaryUs;
            else out<<'-';
            out<<',';
            if(!r.clipped && r.edges==1 && r.exactPhase>=0 && r.exactPhase<=1) out<<r.exactPhase;
            else out<<'-';
            out<<',';
            if(r.passes) out<<r.passes<<':'<<r.changes<<':'<<r.objectDx<<':'<<r.objectDy<<':'<<r.objectDv;
            else out<<'-';
            out<<',';
            if(!r.clipped && r.begin<r.end) out<<(unsigned(motion[r.begin].startContact)&15u);
            else out<<'-';
            out<<',';
            if(r.fullPasses) out<<r.fullPasses<<':'<<r.fullDx<<':'<<r.fullDy<<':'<<r.fullDv;
            else out<<'-';
            out<<',';
            if(r.entered) out<<r.entryX<<':'<<r.entryY<<':'<<r.entryV;
            else out<<'-';
            out<<','<<r.otherCount<<':'<<r.otherDv<<','
               <<(r.source==Source::Scheduler?"uie":r.source==Source::Native?"native":"external")<<',';
            if(!r.wave && !r.clipped && r.begin<r.end){
                for(unsigned k=r.begin;k<r.end;++k){
                    if(k!=r.begin) out<<';';
                    auto const& t=motion[k].thrust;
                    out<<t.acceleratingBefore<<':'<<t.acceleratingAfter;
                }
            }else out<<'-';
            out<<',';
            if(!r.wave && !r.clipped && r.begin<r.end){
                for(unsigned k=r.begin;k<r.end;++k){
                    if(k!=r.begin) out<<';';
                    out<<motion[k].thrust.speedParameter;
                }
            }else out<<'-';
            out<<',';
            if(r.wave && !r.clipped && r.begin<r.end){
                for(unsigned k=r.begin;k<r.end;++k){
                    if(k!=r.begin) out<<';';
                    auto const& m=motion[k];
                    auto const& t=m.thrust;
                    if(m.wave) out<<t.button<<':'<<t.gravity<<':'<<t.multiplier<<':'<<t.size<<':'<<t.free<<':'<<t.speedParameter;
                    else out<<'-';
                }
            }else out<<'-';
            out<<',';
            if(r.fullPasses) out<<r.outerTransitions;
            else out<<'-';
            out<<',';
            if(!r.clipped && r.begin<r.end) out<<(unsigned(motion[r.begin].startContact)>>4);
            else out<<'-';
            out<<','<<r.p1Serial<<',';
            if(!r.clipped) for(unsigned k=r.begin;k<r.end;++k){
                if(k!=r.begin)out<<';';
                auto const& m=motion[k];
                out<<m.entrySerial<<':'<<m.exitSerial<<':'<<m.entryDown;
            }
            out<<'\n';
        }
        out.flush();
    }
};
inline FlightTrace flight;
}
