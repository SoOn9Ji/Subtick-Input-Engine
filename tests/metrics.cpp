#include "../src/metrics.hpp"
#include "../src/flight.hpp"
#include "../src/export.hpp"
#include <cassert>
#include <sstream>
#include <iostream>
#include "../src/input_relay.hpp"
#include "../src/death_draw.hpp"
#include "../src/subtick/engine/tick_clock.hpp"
#include "../src/subtick/engine/timeline.hpp"
#include "../src/subtick/engine/step_plan.hpp"
static void frameClockTests(){
    using namespace wayago::cbt::detail;
    struct Pending {double timestamp;};
    struct Native {double m_timestamp;};
    std::array<Pending,1> q{{{9.99}}};
    std::array<Native,1> n{{{9.99}}};
    FrameClock guard;
    auto check=[&](double start,double obs,double end){
        return guard.select(start,obs,end,.2,q,n);
    };
    assert(check(9.99,0,10.01)==10.01);
    assert(check(9.99,10,10.01)==10);
    n[0].m_timestamp=10;
    assert(check(9.99,10,10.01)==10.01);
    n[0].m_timestamp=9.99; q[0].timestamp=10.001;
    assert(check(9.99,10,10.01)==10.01);
    q[0].timestamp=9.99;
    assert(check(10,10,10.01)==10.01);
    assert(check(9.99,10,10.25)==10.25);
    assert(check(9.99,10,9.999)==9.999);
    assert(guard.shared==1 && guard.fallback==5);
    constexpr double tick=1./240;
    for(int fps:{60,120,240,480,720,960}){
        FrameClock clock;
        double prev=10,old=10,current=10;
        std::vector<double> errors;
        unsigned changed=0,steps=0;
        for(int i=1;i<=20000;++i){
            double obs=prev+1./fps+(i%101==0?.003:0);
            // Synthetic instrumentation budget, not measured Geode latency.
            double late=obs+(i%97==0?.000180:i%11==0?.000015:.000001);
            double next=clock.select(current,obs,late,.2,q,n);
            errors.push_back(std::abs((late-old)-(obs-prev))*1e6);
            assert(next-current==obs-prev);
            if(fps>=240 && i%(fps/240)==0){
                // Probe an isolated middle edge on an aligned native tick.
                auto probe=[&](double horizon){
                    VariableCadence cadence{};
                    SubtickPhase phase{};
                    double carry=0,stamp=obs-tick*.5;
                    auto p=planStep(cadence,phase,carry,obs-tick,tick,horizon,stamp);
                    auto f=(stamp-p.capture.start)/p.capture.duration;
                    return float(.25*p.phase.map(f));
                };
                ++steps;
                assert(probe(next)==probe(obs));
                changed+=probe(late)!=probe(obs);
            }
            old=late; current=next; prev=obs;
        }
        assert(clock.shared==20000 && !clock.fallback);
        std::sort(errors.begin(),errors.end());
        std::cout<<"clock fps="<<fps<<" old interval error us median/p95/p99/max="
                 <<errors[10000]<<"/"<<errors[19000]<<"/"<<errors[19800]<<"/"<<errors.back()
                 <<" new=0 phase differences="<<changed<<"/"<<steps<<" -> 0\n";
    }
}
static void resumeTests(){
    using wayago::cbt::detail::coldFrame;
    struct Edge {bool m_isPush; double m_timestamp;};
    unsigned recovered=0,blocked=0;
    for(int fps:{60,120,240,480,720,960}) for(int i=1;i<=2000;++i){
        const double end=10.21+i*.001,dt=float(1./fps);
        for(int mode=0;mode<10;++mode){
            double b=10,s=mode==7?10.001:10,h=10;
            std::vector<Edge> q;
            if(mode==1 || mode==5) q.push_back({false,0});
            if(mode==2 || mode==5) q.push_back({true,end-.001});
            if(mode==3) q.push_back({false,end-.001});
            if(mode==4) q.push_back({true,0});
            if(mode==8) q.push_back({false,NAN});
            bool ok=coldFrame(b,s,h,end,mode==9?.25:dt,.2,mode==6,q);
            assert(ok==(mode<2));
            if(ok){assert(b==end-dt && s==b && h==b && end-b<.2);++recovered;}
            else {assert(b==10 && h==10 && s==(mode==7?10.001:10));++blocked;}
        }
    }
    std::cout<<"Cold frames restored="<<recovered<<" protected="<<blocked<<"\n";
    using wayago::cbt::detail::resumeIdleClock;
    unsigned before=0,after=0,guarded=0;
    for(int fps:{60,120,240,480,720,960}) for(int i=1;i<=2000;++i){
        double b=10,s=b,h=b,resume=b+i*.001;
        double first=resume+1./fps;
        before+=first-b>.2;
        assert(resumeIdleClock(b,s,h,resume,false,false,false));
        assert(s==resume && b==resume && h==resume);
        after+=first-b>.2;
        // A genuine stall after resume must still trigger the old threshold.
        assert(first+.201-b>.2);
        for(int mask=1;mask<8;++mask){
            b=s=h=10;
            assert(!resumeIdleClock(b,s,h,resume,mask&1,mask&2,mask&4));
            assert(b==10 && s==10 && h==10); ++guarded;
        }
    }
    assert(before && !after);
    double b=10,s=11,h=10;
    assert(!resumeIdleClock(b,s,h,15,false,false,false));
    s=10;
    for(double bad:{0.,9.,10.,double(NAN),double(INFINITY)})
        assert(!resumeIdleClock(b,s,h,bad,false,false,false));
    uie::RawInputLatency r;
    r.reset();
    r.peaks.attemptNs=20000000;
    r.capture(10000000,true,260000001,21000000);
    r.capture(10000000,true,260000001,21000000);
    r.capture(20000000,false,270000000,21000000);
    assert(r.peaks.preAttempt==1 && r.peaks.staleArrival==1);
    assert(r.peaks.dispatchSlow==1 && r.peaks.queueSlow==2);
    r.callback(270000000,false);
    assert(r.misses.expired==1 && r.peaks.peakFromStartNs==0 && r.latencyUs.size()==1);
    r.reset();
    r.peaks.attemptNs=500;
    r.capture(100,true,600,200);
    r.callback(700,true);
    assert(r.peaks.peakFromStartNs==-400);
    for(int i=1;i<=5;++i){
        r.capture(i*1000,false,i*1000+20,i*1000+10);
        r.callback(i*1000+30,false);
    }
    assert(r.peaks.recorded==3 && r.peaks.first[0].stamp==-400 && r.peaks.first[0].down);
    assert(r.peaks.first[2].stamp==1500 && r.peaks.first[2].dispatch==10 && r.peaks.first[2].applied==10);
    r.reset(); assert(!r.peaks.recorded && !r.peaks.firstFrame);
    r.reset();r.peaks.resumeNs=210000000;
    r.capture(10000000,true,240000000);r.callback(250000000,true);
    r.capture(260000000,false,261000000);r.callback(270000000,false);
    r.capture(300000000,true,300000100);r.callback(300000200,true);
    assert(r.latencyUs.size()==3 && r.peaks.slow==2 && r.peaks.alreadySlow==1);
    assert(r.peaks.beforeResume==1 && r.peaks.maxNs==240000000);
    assert(r.peaks.preNs==230000000 && r.peaks.waitNs==10000000);
    r.reset();assert(!r.peaks.slow && !r.peaks.resumeNs && !r.peaks.maxNs);
    std::cout<<"Resume timing model: cases=12000 over200ms="<<before<<" -> "<<after
             <<" guarded="<<guarded<<std::endl;
}
int main() {
    {
        uie::RetryStats pool;
        pool.start(true);
        std::array<uie::RetryStats::Range,17> ranges{};
        std::array<uie::Summary,17> summaries{},baseline{};
        std::vector<double> samples(65536);
        for(unsigned i=0;i<17;i++){
            for(unsigned k=0;k<samples.size();k++)samples[k]=double((k*71+i)%919);
            baseline[i]=uie::summarize(samples);
            summaries[i]=pool.collect(samples,ranges[i],true);
            assert((ranges[i].count>0)==(i<16));
        }
        assert(pool.storage.size()==uie::RetryStats::limit);
        for(unsigned i=0;i<17;i++){
            pool.finish(ranges[i],summaries[i]);
            pool.finish(ranges[i],summaries[i]);
            auto a=baseline[i],b=summaries[i];
            assert(a.samples==b.samples && a.p50==b.p50 && a.p95==b.p95 && a.p99==b.p99);
        }
        pool.start(false);
        assert(pool.storage.empty());
        assert(pool.collect(samples,ranges[0],false).samples==samples.size() && !ranges[0].count);
        samples.resize(127);
        assert(pool.collect(samples,ranges[0],true).samples==127 && !ranges[0].count);
    }
    {
        using wayago::cbt::detail::RestartBatch;
        struct Edge { int m_button,m_step;bool m_isPush,m_isPlayer2;double m_timestamp; };
        RestartBatch b;
        std::vector<Edge> q;
        for(int i=0;i<100000;++i){
            q.clear();
            for(int j=0;j<i%5;++j) q.push_back({1,i+j,j%2==0,false,1.+(j/2)*.001});
            b.stage(q,2.);
            auto n=q.size()<=3?q.size():0;
            assert(b.count==n);
            if(n){
                for(unsigned j=0;j<n;++j){
                    auto r=b.records[j];
                    assert(!r.sequence && r.timestamp==q[j].m_timestamp && r.push==q[j].m_isPush &&
                        r.originalStep==q[j].m_step && r.button==1 && !r.player2);
                }
                switch((i/5)%10){
                    case 0:q.back().m_step++;break;
                    case 1:q.back().m_isPlayer2=true;break;
                    case 2:q.back().m_button=2;break;
                    case 3:q.back().m_timestamp+=.000001;break;
                    case 4:q.back().m_isPush=!q.back().m_isPush;break;
                    case 5:q.clear();break;
                    case 6:q.push_back(q.front());break;
                    case 7:b.count=0;break;
                    default:assert(b.take(q)==n);
                }
            }
            assert(!b.take(q) && !b.take(q));
        }
        for(double t:{0.,-1.,3.,double(NAN),double(INFINITY)}){
            q={{1,1,true,false,1.},{1,1,false,false,t}};
            b.stage(q,2.);
            assert(!b.count);
        }
    }
    {
        std::vector<double> scratch;
        scratch.reserve(65536);
        auto capacity=scratch.capacity();
        for(unsigned n: {0u,1u,2u,3u,20u,99u,101u,4096u,16384u,1u}){
            std::vector<double> values;
            for(unsigned i=0;i<n;++i) values.push_back((i*97)%271);
            auto copy=values;
            auto a=uie::summarize(values), b=uie::commandSummary(values,scratch);
            assert(a.samples==b.samples && a.p50==b.p50 && a.p95==b.p95 && a.p99==b.p99);
            assert(copy==values && scratch.capacity()==capacity);
        }
    }
    {
        using namespace wayago::cbt::detail;
        constexpr double dt=1./240;
        for(int i=0;i<64;i++)
            assert(canDeferClock(i&1,i&2,i&4,i&8,i&16,(i&32)?dt*2:dt)==(i==17));
        VariableCadence a{},b{};
        SubtickPhase p{},q{},local{},ref{},control{};
        double x=0,y=0,start=10;
        for(int i=1;i<=200000;++i){
            double frame=i%43==0?.012:1./480+(i%17-8)*.000021;
            a.observe(frame);b.observe(frame);
            double h=start+dt+(i%101-50)*.000035;
            auto old=planStep(a,p,x,start,dt,h,0.);
            control.prepare(old.capture.duration,dt);
            float elapsed=float(.25*((i%997)+1)/998.);
            float rest=.25f-elapsed;
            double span=completeEmptyClock(b,q,y,start,dt,h,local,ref);
            assert(span==old.span && x==y && a.correction==b.correction &&
                   p.residual==q.residual && control.residual==ref.residual &&
                   old.phase.map(elapsed*4.)==local.map(elapsed*4.) && rest==.25f-elapsed);
            start+=span;
            a.finish(h-start,1);b.finish(h-start,1);
        }
        std::cout<<"200000 deferred clock checks passed\n";
    }
    uie::DeathDraw retryDraw;
    for(int pass=0;pass<6;++pass){
        retryDraw.nextUpdate();
        assert(retryDraw.claim(true,true,true,false,false)==(pass<3));
        assert(!retryDraw.claim(true,true,true,false,false));
    }
    retryDraw.reset();assert(retryDraw.claim(true,true,true,false,false));
    retryDraw.nextUpdate();retryDraw.native(true,true);
    assert(!retryDraw.claim(true,true,true,true,false));
    uie::DeathDraw draw;
    for(int i=0;i<20000;++i){
        draw.reset();
        draw.native(false,true); // normal drawing before the OpenTick collision
        assert(!draw.claim(false,true,true,true,false));
        assert(!draw.claim(true,false,true,true,false));
        assert(!draw.claim(true,true,false,true,false));
        if(i%4==0) draw.native(true,true);
        bool stale=i%8==0;
        bool expected=i%4!=0 || stale;
        assert(draw.claim(true,true,true,true,stale)==expected);
        assert(!draw.claim(true,true,true,true,stale));
        draw.reset();
        draw.native(true,true);
        assert(draw.claim(true,true,true,false,false));
        assert(!draw.claim(true,true,true,false,true));
    }
    std::cout<<"20000 death draw retries passed\n";
    {
        uie::FrameSplit split;
        split.boundary(0,1);
        split.end=1.002;split.boundary(1,1.020);
        assert(split.longFrames==1 && split.tailLong==1 && !split.insideLong);
        assert(std::abs(split.inside-.002)<1.e-10);
        split.end=1.032;split.boundary(1.020,1.033);
        assert(split.longFrames==2 && split.insideLong==1 && split.tailLong==1);
        split.end=1.060;split.boundary(0,2);
        split.boundary(2,3);
        assert(!split.end && split.longFrames==2 && std::abs(split.longest-.020)<1.e-10);
        std::ostringstream stream;
        uie::FlightWriter writer(stream);
        for(int i=0;i<20000;++i) writer<<i<<','<<float(i*.1)<<','<<bool(i%2)<<'\n';
        writer.flush();
        std::ostringstream reference;
        reference.imbue(std::locale::classic());
        reference<<std::setprecision(17);
        for(int i=0;i<20000;++i) reference<<i<<','<<float(i*.1)<<','<<bool(i%2)<<'\n';
        assert(stream.str()==reference.str());
    }
    {
        uie::RawInputLatency m;
        m.reset();
        for(int i=1;i<=20000;++i){
            int64_t stamp=int64_t(i)*100000;
            m.capture(stamp,i%2);
            assert(m.pending.size()==std::min(i,2501));
            assert(m.pending.front().timestampNs==std::max(1,i-2500)*100000LL);
        }
        assert(m.misses.expired==17499 && !m.overflow);
        m.capture(1999999999,true);
        assert(!m.pending.ordered);
        m.expire(2249999999);
        assert(m.pending.size()==2 && m.pending.front().timestampNs==2000000000);
        m.expire(2250000000);
        assert(m.pending.size()==1 && m.pending.ordered);
        uie::InputRelay r;
        r.reset();
        r.capture(1,1.001,true);
        r.capture(1,1.002,true);
        r.capture(.99,1.003,false);
        r.capture(1.01,1.011,true,true);
        assert(r.confirm(1.01,true,1.02)==1.011 && r.earlyEdges==1);
        assert(r.confirm(1,true,1.02)==1.001);
        assert(r.confirm(1,true,1.02)==1.002);
        assert(r.confirm(.99,false,1.02)==1.003 && !r.count);
        assert(!r.unmatched && !r.dropped);
    }
    {
        uie::RawInputLatency m;
        for(int i=0;i<10000;++i){
            m.reset();
            assert(!m.misses.total());
            m.callback(1,false);
            m.capture(10,true);
            m.callback(9,true);
            m.callback(11,false);
            m.callback(12,true);
            assert(m.latencyUs.size()==1 && m.latencyUs[0]==.002);
            m.capture(20,false);
            m.pausePending();
            m.capture(30,true);
            m.capture(31,false);
            auto now=31+m.maxAgeNs;
            m.finishPending(now,i%2==0);
            m.finishPending(now,i%2==0);
            auto d=m.misses;
            assert(d.expired==1 && d.paused==1 && d.atReset==unsigned(i%2==0) && d.atExit==unsigned(i%2));
            assert(d.future==1 && d.opposite==1 && d.empty==1);
            assert(d.total()==6 && d.total()==m.unmatchedRaw+m.unmatchedCallbacks);
        }
        std::cout<<"10000 command miss attribution cycles passed\n";
    }
    {
        uie::InputRelay relay;
        relay.reset();
        relay.capture(1.,1.001,true);
        assert(relay.confirm(1.,false,1.116)==0.);
        assert(relay.confirm(1.,true,1.116)==1.001);
        assert(relay.confirm(1.,true,1.116)==0.);
        uie::RawInputLatency m;
        m.reset();
        m.capture(1000000000,true,1116000000,1001000000);
        m.callback(1120000000,true);
        assert(m.peaks.dispatchNs==1000000 && m.peaks.preNs-m.peaks.dispatchNs==115000000 && m.peaks.waitNs==4000000);
        m.capture(2000000000,false,2130000000);
        m.callback(2131000000,false);
        assert(m.peaks.dispatchNs==-1);
    }
    frameClockTests();
    {
        uie::RawInputLatency fifo;
        fifo.reset();
        for(int i=0;i<4096;++i) fifo.capture(100+i,i%2);
        for(int i=0;i<4000;++i) fifo.callback(5000,i%2);
        for(int i=0;i<4000;++i) fifo.capture(i%2 ? 6000+i : 1,i%2);
        fifo.capture(12000,true);
        assert(fifo.overflow==1);
        fifo.expire(fifo.maxAgeNs+2);
        assert(fifo.unmatchedRaw==2000 && fifo.pending.size()==2096);
        for(int i=4000;i<4096;++i) fifo.callback(12000,i%2);
        for(int i=1;i<4000;i+=2){
            assert(fifo.pending.front().timestampNs==6000+i);
            fifo.callback(12000,true);
        }
        assert(fifo.pending.empty() && !fifo.unmatchedCallbacks);
        uie::InputPhaseCounts phases;
        phases.reset();
        for(auto stamp:{20,5,21,6,1}) phases.observe(stamp);
        phases.close(2,10,true);
        assert(phases.outside==1 && phases.percent.size()==2);
        assert(phases.pending.size()==2 && phases.pending[0]==20 && phases.pending[1]==21);
    }
    resumeTests();
    for (unsigned n=0;n<1000;++n){
        std::vector<double> x;
        for(unsigned j=0;j<n;++j) x.push_back(double((j*971+n)%53));
        auto a=uie::summarize(x);
        auto b=uie::summarizeScratch(x);
        assert(a.samples==b.samples && a.p50==b.p50 && a.p95==b.p95 && a.p99==b.p99);
    }
    for (int fps : {60,120,240,480,720,960}) for (bool uneven : {false,true}) {
        uie::StepProbe p;
        double now = 1, total = 0;
        int tick = 0;
        unsigned steps = 0;
        for (int i = 0; i < 1200; ++i) {
            now += (uneven && i % 7 == 3 ? 1.53 : 1.) / fps;
            p.advance(now,true,steps);
            int next = int((now-1)*240 + 1e-8);
            steps = next - tick; tick = next;
            p.latch(now-0.0001,i%2);
            if (steps) while (p.count) {
                auto e = p.pending[0];
                total += (now-e.stamp)*1e6;
                p.commit(e.stamp,e.down);
            }
        }
        assert(!p.later && !p.missing && !p.discarded && p.matched+p.count==1200);
        assert(std::abs(total-p.visibleUs-p.waitUs-p.laterUs)<0.001);
        if (!uneven) assert(p.waited==unsigned(1200-std::min(1200,tick)));
    }
    {
        uie::StepProbe p;
        p.advance(1,true,1); p.latch(.999,true); p.latch(.999,false);
        p.advance(1.002,true,0); p.advance(1.004,true,1);
        p.commit(.999,true); p.commit(.999,true);
        assert(p.waited==1 && p.later==1 && p.missing==1 && p.count==1);
        assert(std::abs(p.waitUs-2000)<.001 && std::abs(p.laterUs-2000)<.001);
        p.clear(); assert(!p.count && p.discarded==1);
        p.advance(2,true,1);
        for (int i=0;i<65;++i) p.latch(1.999,false);
        assert(p.count==64 && p.discarded==2);
        p.advance(3,false,0); assert(!p.count && p.discarded==66);
    }
    for (unsigned retry = 0; retry < 1000; ++retry) {
        assert(!uie::nativeTrial(false, retry));
        assert(uie::nativeTrial(true, retry) == (retry % 4 == 1 || retry % 4 == 2));
    }
    unsigned trial = 0;
    for (int n : {0,0,0,0,0,0,0,288,290,0,290,280}) {
        if (uie::countTrial(true, n, 0)) ++trial;
    }
    assert(trial == 4 && uie::countTrial(true, 0, 1) && uie::countTrial(false, 0, 0));
    uie::FrameHistogram cadence;
    for(unsigned i=0;i<10000;++i){
        cadence.add(i%2 ? 1./480 : 1./240);
        assert(cadence.endBin-cadence.firstBin==1);
        assert(cadence.summary().p99==(i%2 ? 2.083 : 4.167));
        cadence.reset();
    }
    assert(cadence.summary().samples == 0);
    for (int fps : {480, 320, 280, 240, 100}) cadence.add(1.0 / fps);
    assert(cadence.slow320 == 4 && cadence.slow240 == 2 && cadence.worstMs == 10);
    cadence.reset();
    assert(!cadence.slow320 && !cadence.slow240 && cadence.worstMs == 0);
    for (int i = 0; i < 960 * 90; ++i) cadence.add(1.0 / 960);
    for (int i = 0; i < 960; ++i) cadence.add(0.040);
    auto longAttempt = cadence.summary();
    assert(longAttempt.samples == 87360 && longAttempt.p50 == 1.042 && longAttempt.p99 == 40);
    assert(cadence.clipped == 0);
    cadence.reset();
    cadence.add(0.032);
    cadence.add(1.25);
    assert(cadence.summary().p50 == 32 && cadence.summary().p99 == 1000 && cadence.clipped == 1);
    cadence.reset();
    assert(cadence.summary().samples == 0 && !cadence.clipped);
    uie::RelayGate gate;
    int calls = 0;
    bool valid = true;
    assert(!gate.run([&] {
        ++calls;
        assert(!gate.run([&]{ ++calls; }, []{return true;}));
        valid = false;
    }, [&]{return valid;}));
    assert(!gate.draining && calls == 1);
    assert(gate.run([&]{ ++calls; }, []{return true;}) && calls == 2);
    {
        uie::RelayWindow w;
        uie::InputRelay r;
        int layer=0,other=0;
        std::uint64_t attempt=0;
        double t=5;
        constexpr int rates[]={480,240,120,60,240,480};
        for(int i=0;i<60000;++i){
            assert(!w.owner && !gate.draining);
            uie::RelayWindow::Scope scope(w,&layer,attempt);
            t+=1./rates[i%6]+(i%31==0?.080:0.);
            bool restart=(i/6)%3==0, pause=(i/6)%3==1;
            r.earlyStart=t;
            assert(gate.run([&]{ r.capture(t,t,true,true,true); },[]{return true;}));
            if(restart){ ++attempt; r.reset(); }
            if(pause){ w.cancelled=true; r.clearPending(); }
            assert(!w.stale(&other,attempt));
            assert(w.stale(&layer,attempt)==(restart||pause));
            if(w.stale(&layer,attempt)){
                assert(!r.count && !r.pendingCount && !r.earlyStart && !r.regularPoll);
                continue;
            }
            r.regularPoll=t+.0001;
            assert(r.confirm(t,true,r.regularPoll)==t);
            r.applied(t,true);
            assert(!r.count && !r.pendingCount && !r.unmatched && !r.dropped);
        }
        assert(!w.owner);
    }
    // Two destructive reads of one simulated Geode FIFO. Only the time of
    // dispatch differs. Compare original stamps and order at the frame latch.
    for(int fps:{240,480}){
        uie::InputRelay r;
        r.reset();
        for(int i=0;i<10000;++i){
            double t=10.+double(i)/fps;
            r.earlyStart=t;
            bool early=i%2==0, down=(i%4)<2;
            double stamp=t+(early?-.00002:.00002);
            int calls=0;
            auto poll=[&](double when,bool first){
                assert(gate.run([&]{
                    if(!calls && stamp<=when){
                        ++calls;
                        r.capture(stamp,when,down,true,first);
                    }
                },[]{return true;}));
            };
            poll(t,true);
            r.regularPoll=t+.00005;
            poll(r.regularPoll,false);
            assert(calls==1 && r.confirm(stamp,down,t+.00006)==(early?t:r.regularPoll));
            r.applied(stamp,down);
            assert(!r.pendingCount && !r.count);
        }
        assert(r.earlyConfirmed==5000 && std::abs(r.leadUs-250000)<.01 &&
               r.sameFrame==10000 && !r.dropped && !r.unmatched);
        assert(r.earlySame==5000 && r.earlyLater==0);
        r.earlyStart=100.;r.regularPoll=100.001;
        r.capture(100.,100.,true,true,true);
        r.confirm(100.,true,100.002);
        r.nextFrame(true,0);
        r.applied(100.,true);
        assert(r.earlyLater==1 && r.earlySame==5000);
        r.capture(200.,200.,true,true,true);
        r.reset();
        assert(!r.earlyConfirmed && !r.earlySame && !r.earlyLater && !r.earlyStart && !r.regularPoll && !r.count);
        r.capture(201.,201.,true,true,true);
        r.earlyStart=201.001; r.regularPoll=201.002;
        r.confirm(201.,true,201.003);
        assert(!r.earlyConfirmed);
    }
    uie::InputRelay relay;
    relay.reset();
    relay.capture(1,1.001,true,true);
    relay.capture(1.002,1.003,false,false);
    relay.confirm(1,true,1.004);
    relay.confirm(1,true,1.004);
    relay.confirm(1.002,false,1.004);
    relay.recordPump(0.000002);
    assert(relay.earlyEdges==1 && relay.pumps==1 && relay.pumpMaxUs==2);
    relay.applied(1,false);
    assert(relay.pendingCount==1);
    relay.applied(1,true);
    relay.applied(1,true);
    assert(relay.sameFrame==1 && !relay.pendingCount);
    relay.capture(2,2.001,false,true);
    relay.confirm(2,false,2.002);
    relay.nextFrame(true,0);
    relay.applied(2,false);
    assert(relay.sameFrame==1 && relay.laterFrame==1 && !relay.pendingCount);
    assert(relay.laterNoStep==1 && relay.earlyPresses==1 && relay.samePresses==1 && !relay.laterPresses);
    uie::InputRelay later;
    later.reset();
    later.capture(5,5.001,true,true);
    later.confirm(5,true,5.002);
    later.nextFrame(true,1);
    later.nextFrame(true,0);
    later.applied(5,true);
    assert(later.laterPresses==1 && !later.laterNoStep);
    assert(later.withStepPresses==1 && later.laterWithStep==1);
    later.capture(6,6.001,true,true);
    later.confirm(6,true,6.002);
    later.nextFrame(true,0);
    later.nextFrame(true,1);
    later.applied(6,true);
    assert(later.noStepPresses==1 && later.laterNoStep==1 && later.laterWithStep==1);
    later.reset();
    assert(!later.laterPresses && !later.earlyPresses);
    for (int i=1;i<=257;++i) {
        relay.capture(i,i,true,true);
        relay.confirm(i,true,i);
    }
    assert(relay.traceOverflow==1);
    relay.clearPending();
    relay.applied(1,true);
    assert(relay.sameFrame==1 && relay.laterFrame==1);
    relay.reset();
    assert(!relay.earlyEdges && !relay.pumps && relay.pumpTotalUs==0);
    relay.reset();
    relay.capture(1.0, 1.001, true);
    relay.capture(1.002, 1.003, false);
    relay.confirm(1.0, false, 1.004);
    relay.confirm(1.0, true, 1.004);
    relay.confirm(1.0, true, 1.004);
    assert(relay.dispatchUs.size() == 1 && relay.unmatched == 2);
    assert(std::abs(relay.dispatchUs.front()-1000) < 1e-6);
    assert(std::abs(relay.toFrameUs.front()-3000) < 1e-6);
    relay.clearPending();
    relay.confirm(1.002, false, 1.005);
    assert(relay.unmatched == 3);
    relay.reset();
    for (int i = 1; i <= 257; ++i) relay.capture(i, i, true);
    assert(relay.dropped == 1 && relay.count == 256);
    relay.confirm(257, true, 257);
    assert(relay.count == 0 && relay.dispatchUs.size() == 1);
    relay.reset();
    relay.capture(0, 1, true);
    relay.capture(1, 0, true);
    assert(!relay.count && !relay.dropped && !relay.unmatched);
    assert(uie::summarize({}).samples == 0);
    auto s = uie::summarize({4, 1, 3, 2});
    assert(s.samples == 4 && s.p50 == 2 && s.p95 == 4 && s.p99 == 4);

    uie::EdgeCounts e;
    e.reset();
    e.observe(false, 1, true, 0);
    e.observe(true, 1, true, 1'000'000);
    e.observe(true, 1, true, 2'000'000);
    e.observe(false, 1, true, 6'000'000);
    e.observe(true, 1, false, 8'000'000);
    assert(e.held() == 1);
    e.clearStates();
    e.observe(false, 1, false, 9'000'000);
    e.observe(true, -1, true, 0);
    assert(e.events == 7 && e.presses == 4 && e.releases == 3);
    assert(e.repeats == 1 && e.unpaired == 2 && e.unknownButtons == 1);
    assert(e.interrupted == 1 && e.held() == 0);
    assert(e.holdsMs.size() == 1 && e.holdsMs[0] == 5);
    e.observe(true, 2, true, 10);
    e.observe(false, 2, true, 9);
    assert(e.invalidTimes == 1);
    e.reset();
    assert(e.events == 0 && e.holdsMs.empty() && e.interrupted == 0);
    for (std::size_t i = 0; i <= uie::EdgeCounts::maxHoldSamples; ++i) {
        e.observe(true, 1, true, 0);
        e.observe(false, 1, true, 1'000'000);
    }
    assert(e.holdsMs.size() == uie::EdgeCounts::maxHoldSamples && e.holdOverflow == 1);

    assert(uie::csvText("=profile") == "\"'=profile\"");
    assert(uie::csvText("A,\"B\"") == "\"A,\"\"B\"\"\"");
    assert(uie::localIdentity("").empty());
    assert(uie::localIdentity("level1") != uie::localIdentity("level2"));
    assert(uie::benchmarkKey(0,0x11b)==38);
    for(int fps:{60,120,240,480,720,960}){
        uie::QueueCursor cursor{};
        for(int i=1;i<=20000;++i){
            if(i%37==0)cursor={};
            double t=double(i)/fps;
            for(bool down:{true,false}){
                uie::QueueScan scan{cursor,t};
                assert(scan.accept(t,down,cursor));
                uie::QueueScan repeat{cursor,t};
                assert(!repeat.accept(t,down,cursor));
                assert(!repeat.accept(t-0.1,down,cursor));
            }
        }
    }
    // Both hook orders: external queue may disappear before the post-scan.
    for(bool cleared:{false,true}){
        uie::QueueCursor watermark{};
        uie::RawInputLatency observed;
        observed.reset();
        for(int frame=1;frame<=2000;++frame){
            for(int pass=0;pass<2;++pass){
                if(pass && cleared)continue;
                uie::QueueScan scan{watermark,double(frame)};
                assert(!scan.accept(frame+0.5,true,watermark));
                for(bool down:{true,false})
                    if(scan.accept(frame,down,watermark))observed.capture(frame*1000000LL,down);
            }
            for(bool down:{true,false})observed.callback(frame*1000000LL+120000,down);
        }
        assert(observed.latencyUs.size()==4000 && observed.pending.empty());
        assert(!observed.unmatchedCallbacks && !observed.unmatchedRaw);
        for(auto t:observed.latencyUs)assert(t==120);
    }
    assert(uie::autoProfile(true,"")=="UIE96");
    assert(uie::autoProfile(false,"")=="Vanilla96");
    assert(uie::autoProfile(false,"syzzi.click_between_frames")=="CBF96");
    assert(uie::autoProfile(true,"syzzi.click_between_frames")=="Invalid96");
    assert(uie::autoProfile(false,"multiple")=="Invalid96");
    std::string paired;
    std::vector<double> rawTimes{30},cmdTimes{30};
    uie::tagMatch(paired,true,rawTimes,cmdTimes,0,0);
    uie::tagMatch(paired,false,rawTimes,cmdTimes,0,1);
    uie::tagMatch(paired,true,rawTimes,cmdTimes,1,0);
    cmdTimes[0]=31;
    uie::tagMatch(paired,true,rawTimes,cmdTimes,0,0);
    cmdTimes[0]=30;
    uie::tagMatch(paired,false,rawTimes,cmdTimes,0,0);
    assert(paired=="D??U");
    for(int vk:{38,39,110,190,191,192}){
        uie::BenchmarkInput run{};
        for(int i=0;i<539;i++){
            assert(run.capture(uie::benchmarkKey(vk,0),true));
            assert(run.capture(uie::benchmarkKey(vk,0),false));
        }
        assert(run.capture(32,true)&&run.capture(32,false));
        assert(run.key==vk && run.mixed==2 && !run.ignored);
    }
    assert(uie::benchmarkKey(0,0x11e)==39 && uie::benchmarkKey(27,39)==27);
    for(int key=-5;key<=255;++key){
        if(!key)continue;
        uie::InputRelay relay;
        int source=0;
        relay.capture(1,1.01,true,false,false,77);
        relay.capture(1.02,1.03,true,false,false,key);
        relay.capture(1.04,1.05,false,false,false,key);
        assert(!relay.confirm(1.02,false,1.06,&source) && !source);
        assert(relay.confirm(1.02,true,1.06,&source) && source==key);
        assert(relay.confirm(1.04,false,1.06,&source) && source==key);
        relay.reset();
        relay.capture(2,2.01,true,false,false,key);
        assert(relay.confirm(2,true,2.02,&source) && source==key);
        assert(!relay.confirm(2,true,2.03,&source) && !source);
    }
    uie::BenchmarkInput bench{};
    assert(!bench.capture(0,true) && !bench.capture(0,false));
    assert(!bench.callback(false) && !bench.capture(38,false));
    assert(bench.capture(38,true) && bench.callback(true));
    assert(bench.capture(-1,true) && bench.mixed==1);
    assert(bench.capture(38,false) && bench.callback(false));
    assert(bench.ignored==2 && bench.initialRaw==1 && bench.initialCallback==1);
    bench={};
    assert(bench.capture(-1,true) && bench.callback(true) && bench.key==-1);
    assert(bench.callback(false)); // mid-run unmatched release must reach diagnostics
    std::ostringstream csv;
    uie::ReportRow row;
    row.timestampMs = 123;
    row.attempt = 1;
    row.reason = "exit";
    row.megaLoaded = true;
    row.extrapolation = "Pro";
    row.commandSamples = {123.5, 789.25};
    row.commands = uie::summarize(row.commandSamples);
    row.megaFlags = "Noclip|Hitboxes";
    row.slow320 = 4;
    row.slow240 = 2;
    row.misses={1,2,3,4,5,6,7};
    row.peak.observe({100,true,500,200},800);
    uie::writeCsv(csv, "default", {row});
    auto data = csv.str();
    assert(data.ends_with(",1,2,3,4,5,6,7,700,400,100,300,0,0,0,0,0,-1,-1,-1,,-1,0,-1,0,0,0,0,0,0,0,0,0,0,,0,0,0,0,0,0,0,0,0,0,0,,off,\n"));
    row.peak={}; row.peak.resetStart=100;row.peak.reportEnd=120;
    row.peak.attemptNs=500;row.peak.firstFrame=900;
    row.peak.firstPhysics=1200;
    row.peak.firstGeneration=17;row.peak.firstTickCommitted=true;row.peak.firstTickEdges=2;
    row.coldStarts=1;row.beforeOrigin=2;row.beforeFrame=3;row.overdueSolo=4; row.levelId=123;row.levelVersion=7;row.flightId=17985202635133878ULL;row.traceBegin=14;row.traceEnd=45;row.rawSamples={15,22};row.pairedEdges="DU";
    row.peak.observe({200,true,800,400},950);
    std::ostringstream startup;
    uie::writeCsv(startup,"default",{row});
    assert(startup.str().ends_with(",20,380,400,D:-300:200:600:150,700,17,2,1,2,3,4,123,7,0,17985202635133878,14,45,,0,0,0,0,0,0,0,0,0,0,0,DU,off,15|22\n"));
    auto newline = data.find('\n');
    assert(newline != std::string::npos && data.find("Noclip|Hitboxes") != std::string::npos);
    assert(std::count(data.begin(), data.begin()+newline, ',') == std::count(data.begin()+newline, data.end(), ','));
    assert(csv.str().find("123,1,") != std::string::npos);
    assert(csv.str().find(",123.5|789.25,") != std::string::npos);
    assert(csv.str().find(",1,\"Pro\",\"\",\"default\",") != std::string::npos);
    assert(csv.str().find("scheduler_frames") != std::string::npos);
    assert(csv.str().find("scheduler_max_apply_delay_ms") != std::string::npos);
    assert(csv.str().find("scheduler_mode,scheduler_active,scheduler_conflict") != std::string::npos);
    assert(csv.str().find("scheduler_stale_fallbacks,scheduler_invalid_timing_fallbacks") != std::string::npos);
    assert(csv.str().find("scheduler_unprimed_fallbacks,scheduler_invalid_frame_timing_fallbacks") != std::string::npos);
    assert(csv.str().find("scheduler_death_aborts,scheduler_capture_fallbacks") != std::string::npos);

    uie::WindowCounts w;
    w.observe();
    w.close(false);
    w.observe();
    w.observe();
    w.close(true);
    w.close(true);
    w.observe();
    assert(w.windows == 2 && w.active == 1 && w.multiple == 1);
    assert(w.maximum == 2 && w.outsideWindows() == 2);

    uie::InputPhaseCounts p;
    p.reset();
    p.observe(25); p.observe(75); p.observe(120);
    p.close(0, 100, true);
    p.close(100, 150, true);
    assert(p.percent.size() == 3);
    assert(p.percent[0] == 25 && p.percent[1] == 75 && p.percent[2] == 40);
    p.observe(200);
    p.close(150, 210, false);
    assert(p.outside == 1 && p.pendingCount() == 0);

    uie::RawInputLatency r;
    r.reset();
    r.capture(1'000'000, true);
    r.callback(1'250'000, true);
    r.capture(2'000'000, false);
    r.callback(2'500'000, false);
    assert(r.latencyUs.size() == 2 && r.latencyUs[0] == 250 && r.latencyUs[1] == 500);
    r.capture(3'000'000, true);
    r.capture(3'500'000, false);
    r.callback(300'000'001, false);
    assert(r.unmatchedRaw == 2 && r.unmatchedCallbacks == 1 && r.pending.empty());
    r.reset();
    r.capture(1000, true);
    r.capture(1000, true);
    r.capture(2000, false);
    r.callback(3000, true);
    r.callback(4000, false);
    assert(r.latencyUs.size() == 2 && r.latencyUs[0] == 2 && r.latencyUs[1] == 2);
    assert(r.pending.empty() && !r.unmatchedRaw && !r.unmatchedCallbacks);
    r.reset();
    for (int i=0;i<4096;i++) r.capture(i+1,i%2==0);
    r.expire(250000000+4001);
    assert(r.pending.size()==96 && r.pending.front().timestampNs==4001 && r.unmatchedRaw==4000);
    uie::InputConsistency timing;
    timing.reset(16);
    r.reset();
    r.capture(1000, true);
    r.callback(3000, true, &timing);
    r.capture(5000, false);
    r.callback(6000, false, &timing);
    assert(timing.presses.front() == 2 && timing.releases.front() == 1);
    assert(timing.holdErrors.size() == 1 && timing.holdErrors.front() == 1);
    timing.observe(true, 12);
    r.callback(7000, false, &timing);
    timing.observe(false, 20);
    assert(timing.holdErrors.size() == 1);
    timing.reset(16);
    assert(!timing.held && timing.holdErrors.empty() && timing.presses.empty());
}
