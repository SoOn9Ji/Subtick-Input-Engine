#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/utils/Keyboard.hpp>
#include "metrics.hpp"
#include "benchmark96.hpp"
#include "display.hpp"
#include "input_relay.hpp"
#include "export.hpp"
#include "flight.hpp"
#include "subtick/runtime.hpp"
#include "subtick/engine/subtick_engine.hpp"
#include <chrono>
#include <string_view>

using namespace geode::prelude;

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t kMaxIntervals = 65536;
constexpr std::size_t kMaxDurations = 16384;

// Geode game callbacks are observed on the game thread.
struct Session {
    PlayLayer* layer = nullptr;
    bool paused = false;
    bool hasPrevious = false;
    Clock::time_point previous{};
    std::int64_t previousNs = 0;
    std::vector<double> intervals;
    std::uint64_t overflow = 0;
    uie::EdgeCounts edges{};
    uie::WindowCounts windows{};
    uie::InputPhaseCounts inputPhase{};
    uie::InputPhaseCounts rawInputPhase{};
    unsigned untimedCallbacks=0;
    uie::RawInputLatency rawLatency{}, commandLatency{};
    uie::InputConsistency consistency;
    uie::InputRelay relay;
    uie::StepProbe probe;
    uie::FrameSplit split;
    double lastFrame = 0, frameSeconds = 0;
    uie::QueueCursor lastCommand{};
    std::uint64_t frameCount = 0;
    std::vector<double> durations;
    std::uint64_t durationOverflow = 0, generation = 0;
    std::vector<double> updateWork;
    std::uint64_t updateWorkOverflow = 0;
    std::vector<uie::ReportRow> rows;
    uie::RetryStats retryStats;
    std::string profile, extrapolation, inputConflict;
    int levelId=0,levelVersion=0;
    bool practice=false;
    std::string benchmarkConfig,localKey;
    uie::BenchmarkInput bench;
    std::string pairedEdges;
    bool measuring=false;
    std::string readBenchmarkConfig(){
        if(profile!="CBF96" && profile!="Vanilla96" && profile!="UIE96") return "off";
        auto gm=GameManager::get();
        if(!gm || gm->getGameVariable("0177") || gm->getGameVariable("0176"))return "native-options";
        if(profile=="CBF96"){
            auto cbf=Loader::get()->getLoadedMod("syzzi.click_between_frames");
            if(!cbf || inputConflict!="syzzi.click_between_frames")return "conflict";
            for(auto key:{"soft-toggle","click-on-steps","physics-bypass"})
                if(!cbf->getSetting(key) || cbf->getSettingValue<bool>(key))return "cbf-options";
            return "cbf-"+cbf->getVersion().toNonVString();
        }
        return inputConflict.empty()?"ok":"conflict";
    }
    std::size_t traceBegin=0,rawBudget=0;
    bool megaLoaded = false;
    std::filesystem::path displayFile;
    std::string lastDisplay;
    uie::FrameHistogram frameIntervals;
    std::int64_t resetStart=0,reportEnd=0;

    std::string megaFlags;
    uie::DisplayCache displayCache;
    std::string readDisplay() {
        megaFlags = "Unknown";
        if (!megaLoaded) return "Off";
        try {
            return displayCache.read(displayFile,megaFlags,[this](matjson::Value const& root){
                auto name = root["PROFILE"].asString().unwrapOr("");
                auto const& active = root["PROFILES"][name];
                if (!name.empty() && active.isArray()) {
                    megaFlags = "None";
                    for (auto const& value : active) {
                        auto key = value.asString().unwrapOr("");
                        auto flag = key == "LEVEL/NOCLIP/HACK_NOCLIP" ? "Noclip" :
                            key == "LEVEL/SHOW_HITBOXES/HACK_SHOW_HITBOXES" ? "Hitboxes" :
                            key == "LEVEL/SHOW_HITBOXES_ON_DEATH/HACK_SHOW_HITBOXES_ON_DEATH" ? "OnDeath" :
                            key == "LEVEL/SHOW_HITBOXES_TRAIL/HACK_SHOW_HITBOXES_TRAIL" ? "Trail" : "";
                        if (*flag) {
                            if (megaFlags == "None") megaFlags.clear();
                            else megaFlags += "|";
                            megaFlags += flag;
                        }
                    }
                }
                return uie::savedExtrapolation(root);
            });
        } catch (...) {}
        return "Unknown";
    }

    void checkDisplay() {
        lastDisplay = readDisplay();
        if (extrapolation != lastDisplay) extrapolation = "Mixed";
    }
    std::size_t attempt = 0, skippedRows = 0;
    bool recording=false, exportEnabled = true;
    bool compare = false, activeRelay = false, earlyRelay = false;
    bool diagnostics = true;
    std::size_t sampleBudget = 0;
    unsigned trial = 0;

    void selectTrial() {
        auto& runtime = wayago::cbt::detail::Runtime::get();
        bool native = uie::nativeTrial(compare, trial);
        runtime.setNativeTrial(native);
        if (compare) log::info("UIE trial {} native={}", trial + 1, native);
    }

    void startLevel(PlayLayer* current) {
        resetStart=reportEnd=0;
        rows.clear();
        attempt = skippedRows = 0;
        recording=Mod::get()->getSettingValue<bool>("record-session");
        profile = recording ? "Auto96" : "default";
        auto mega = Loader::get()->getLoadedMod("absolllute.megahack");
        megaLoaded = mega != nullptr;
        if (mega) displayFile = std::filesystem::path(mega->getSaveDir().native()) / "v9" / "hackpro.json";
        lastDisplay = readDisplay();
        inputConflict = wayago::cbt::detail::findInputConflictId();
        log::info("UIE display: Mega Hack loaded={} saved extrapolation={} input conflict={}",
                  megaLoaded, lastDisplay, inputConflict);
        exportEnabled = recording;
        auto& runtime = wayago::cbt::detail::Runtime::get();
        runtime.setNativeTrial(false);
        if(profile=="Auto96"){
            profile=uie::autoProfile(runtime.isEnabled(),inputConflict);
            log::info("UIE Auto96 selected {}",profile);
        }
        compare = false;
        diagnostics = recording;
        exportEnabled = exportEnabled && diagnostics;
        retryStats.start(exportEnabled && !compare);
        try { uie::flight.start(recording); }
        catch (...) { log::warn("UIE flight trace unavailable"); }
        benchmarkConfig=readBenchmarkConfig();
        measuring=benchmarkConfig=="ok" || benchmarkConfig.starts_with("cbf-");
        activeRelay = (recording || runtime.isActive()) && profile!="CBF96" && profile!="Vanilla96";
        if(benchmarkConfig!="off")log::info("UIE comparison profile={} config={}",profile,benchmarkConfig);
        earlyRelay = activeRelay;
        sampleBudget = rawBudget = 262144;
        levelId=current->m_level ? current->m_level->m_levelID.value() : 0;
        localKey=measuring && !levelId && current->m_level ? uie::localIdentity(current->m_level->m_levelString) : "";
        levelVersion=current->m_level ? current->m_level->m_levelVersion : 0;
        trial = 0;
        selectTrial();
        begin(current);
    }

    void flush() {
        auto& trace=uie::flight;
        if(trace.enabled){
            trace.enabled=false;
            if(recording && !trace.samples.empty()) try {
                auto dir=std::filesystem::path(Mod::get()->getSaveDir().native()) / "flight";
                std::filesystem::create_directories(dir);
                auto stamp=std::chrono::system_clock::now().time_since_epoch().count();
                auto file=dir / (std::to_string(stamp)+".csv");
                std::ofstream out(file,std::ios::binary);
                trace.write(out);
                out.close();
                if(out) for(auto& row:rows) row.flightId=stamp;
                if(out) log::info("UIE flight trace saved: {} rows={} skipped={}",file.string(),trace.samples.size(),trace.skipped);
                else log::warn("UIE flight trace write failed");
            } catch (...) { log::warn("UIE flight trace export failed"); }
        }
        if (!exportEnabled || rows.empty()) return;
        if(benchmarkConfig!="off" && benchmarkConfig!=readBenchmarkConfig())
            for(auto& row:rows) row.benchmarkConfig="mixed";
        for(auto& row:rows){
            retryStats.finish(row.pendingUpdates,row.updates);
            retryStats.finish(row.pendingWork,row.updateWork);
        }
        retryStats.storage.clear();
        try {
            auto dir = std::filesystem::path(Mod::get()->getSaveDir().native()) / "sessions";
            std::filesystem::path output;
            if (uie::saveCsv(dir, profile, rows, output))
                log::info("UIE CSV saved: {} ({} rows, {} skipped)", output.string(), rows.size(), skippedRows);
            else log::warn("UIE CSV could not be saved");
        } catch (std::exception const& e) {
            log::warn("UIE CSV export failed: {}", e.what());
        }
        rows.clear();
    }

    void begin(PlayLayer* current) {
        wayago::cbt::detail::SubtickEngine::get().resetMetrics();
        layer = current;
        practice=current->m_isPracticeMode;
        traceBegin=uie::flight.samples.size();
        paused = false;
        hasPrevious = false;
        ++generation;
        if (!diagnostics) return;
        extrapolation = lastDisplay;
        frameIntervals.reset();
        intervals.clear();
        intervals.reserve(kMaxIntervals);
        overflow = 0;
        edges.reset();
        windows = {};
        inputPhase.reset();
        rawInputPhase.reset();
        rawLatency.reset();
        bench={};
        pairedEdges.clear();
        if(measuring && exportEnabled)pairedEdges.reserve(uie::RawInputLatency::maxSamples);
        commandLatency.reset();
        commandLatency.peaks.attemptNs=static_cast<std::int64_t>(geode::utils::getInputTimestamp()*1e9);
        commandLatency.peaks.resetStart=resetStart;
        commandLatency.peaks.reportEnd=reportEnd;
        resetStart=reportEnd=0;
        untimedCallbacks=0;
        relay.reset();
        probe = {};
        split = {};
        consistency.reset(uie::RawInputLatency::maxSamples);
        lastFrame = frameSeconds = 0; lastCommand={};
        frameCount = 0;
        durations.clear();
        durations.reserve(kMaxDurations);
        durationOverflow = 0;
        updateWork.clear();
        updateWork.reserve(kMaxDurations);
        updateWorkOverflow = 0;
    }

    void update(Clock::time_point now) {
        if (!layer || paused) return;
        auto nowNs = static_cast<std::int64_t>(geode::utils::getInputTimestamp() * 1'000'000'000.0);
        windows.close(hasPrevious);
        inputPhase.close(previousNs, nowNs, hasPrevious);
        rawInputPhase.close(previousNs, nowNs, hasPrevious);
        if (hasPrevious) {
            double ms = std::chrono::duration<double, std::milli>(now - previous).count();
            if (intervals.size() < kMaxIntervals) intervals.push_back(ms);
            else ++overflow;
        }
        previous = now;
        previousNs = nowNs;
        hasPrevious = true;
    }

    void recordDuration(Clock::duration elapsed, std::uint64_t observedGeneration) {
        if (!layer || generation != observedGeneration) return;
        double us = std::chrono::duration<double, std::micro>(elapsed).count();
        if (durations.size() < kMaxDurations) durations.push_back(us);
        else ++durationOverflow;
    }

    void recordUpdateWork(Clock::duration elapsed, std::uint64_t observedGeneration) {
        if (!layer || paused || generation != observedGeneration) return;
        double us = std::chrono::duration<double, std::micro>(elapsed).count();
        if (updateWork.size() < kMaxDurations) updateWork.push_back(us);
        else ++updateWorkOverflow;
    }

    void report(char const* reason) {
        if (!layer || !diagnostics) return;
        if (!uie::countTrial(compare, commandLatency.latencyUs.size(), edges.presses)) {
            log::info("UIE comparison: ignored empty attempt ({})", reason);
            return;
        }
        bool const retry=std::string_view(reason)=="reset";
        if (!retry) checkDisplay();
        // Avoid formatting a full report on the game thread during ordinary retries.
        bool const verbose=!retry || !exportEnabled || rows.size()>=4096 || compare;
        auto frames = frameIntervals.summary();
        auto frameOverflow = frameIntervals.clipped;
        if(verbose) log::info("UIE frame cadence: saved mode={} n={} p50={:.3f}ms p99={:.3f}ms overflow={}",
                  extrapolation, frames.samples, frames.p50, frames.p99, frameOverflow);
        uie::RetryStats::Range pendingUpdates,pendingWork;
        auto s = retryStats.collect(intervals,pendingUpdates,!verbose);
        if(verbose) log::info("UIE {}: update intervals n={} p50={:.3f}ms p95={:.3f}ms p99={:.3f}ms overflow={} | button events={} repeated edges={} unknown buttons={}",
            reason, s.samples, s.p50, s.p95, s.p99, overflow,
            edges.events, edges.repeats, edges.unknownButtons);
        auto work = retryStats.collect(updateWork,pendingWork,!verbose);
        if(verbose) log::info("UIE update work: n={} p50={:.3f}us p95={:.3f}us p99={:.3f}us overflow={}",
            work.samples, work.p50, work.p95, work.p99, updateWorkOverflow);
        auto d = uie::summarizeScratch(durations);
        if(verbose) log::info("UIE input: presses={} releases={} handler n={} p50={:.3f}us p95={:.3f}us p99={:.3f}us overflow={}",
            edges.presses, edges.releases, d.samples, d.p50, d.p95, d.p99, durationOverflow);
        if(verbose) log::info("UIE windows: total={} active={} multiple={} max events={} outside={}",
            windows.windows, windows.active, windows.multiple, windows.maximum, windows.outsideWindows());
        auto phase = uie::summarizeScratch(inputPhase.percent);
        if(verbose) log::info("UIE input phase: n={} p50={:.1f}% p95={:.1f}% p99={:.1f}% outside={} overflow={} pending={}",
            phase.samples, phase.p50, phase.p95, phase.p99, inputPhase.outside, inputPhase.overflow,
            inputPhase.pendingCount());
        auto rawPhase = uie::summarizeScratch(rawInputPhase.percent);
        if(verbose) log::info("UIE raw input phase: n={} p50={:.1f}% p95={:.1f}% p99={:.1f}% outside={} overflow={} pending={}",
            rawPhase.samples, rawPhase.p50, rawPhase.p95, rawPhase.p99,
            rawInputPhase.outside, rawInputPhase.overflow, rawInputPhase.pendingCount());
        auto rawNow = static_cast<std::int64_t>(geode::utils::getInputTimestamp() * 1'000'000'000.0);
        rawLatency.finishPending(rawNow,std::string_view(reason)=="reset");
        // summarizeScratch partitions its argument. Preserve callback order for interval errors.
        std::vector<double> orderedRaw;
        if(exportEnabled && (benchmarkConfig=="ok" || benchmarkConfig.starts_with("cbf-")) &&
           rawLatency.latencyUs.size()<=rawBudget){
            orderedRaw=rawLatency.latencyUs;
            rawBudget-=orderedRaw.size();
        }
        auto latency = uie::summarizeScratch(rawLatency.latencyUs);
        commandLatency.finishPending(rawNow,std::string_view(reason)=="reset");
        // The frame summary is complete. Reuse its storage, preserving CSV edge order.
        auto commands = uie::commandSummary(commandLatency.latencyUs,intervals);
        if(verbose) log::info("UIE step probe matched={} waited={} later={} discarded={} missing={} totals(us) visible={:.1f} wait={:.1f} later={:.1f}",
            probe.matched, probe.waited, probe.later, probe.discarded + probe.count, probe.missing, probe.visibleUs, probe.waitUs, probe.laterUs);
        auto dispatch = uie::summarizeScratch(relay.dispatchUs);
        if(verbose && earlyRelay) log::info("UIE early relay polls={} confirmed={} mean-lead-us={:.2f} mean-cost-us={:.2f} early-same={} early-later={}",
            relay.earlyPolls,relay.earlyConfirmed,relay.earlyConfirmed?relay.leadUs/relay.earlyConfirmed:0.,
            relay.earlyPolls?relay.earlyCostUs/relay.earlyPolls:0.,relay.earlySame,relay.earlyLater);
        auto toFrame = uie::summarizeScratch(relay.toFrameUs);
        if(verbose) log::info("UIE InputRelay: matches={} unmatched={} dropped={} capture-to-dispatch p95={:.1f}us dispatch-to-frame p95={:.1f}us",
            dispatch.samples, relay.unmatched, relay.dropped, dispatch.p95, toFrame.p95);
        if(verbose) log::info("UIE active relay: polls={} confirmed={} same={} later={} trace-overflow={} mean={:.2f}us max={:.2f}us",
            relay.pumps, relay.earlyEdges, relay.sameFrame, relay.laterFrame, relay.traceOverflow, relay.pumps ? relay.pumpTotalUs / relay.pumps : 0., relay.pumpMaxUs);
        if(verbose) log::info("UIE relay presses: total={} same={} later={} all edges waiting after zero steps={}",
            relay.earlyPresses, relay.samePresses, relay.laterPresses, relay.laterNoStep);
        auto downStats = uie::summarizeScratch(consistency.presses);
        auto upStats = uie::summarizeScratch(consistency.releases);
        auto holdErrors = uie::summarizeScratch(consistency.holdErrors);
        if(verbose) log::info("UIE edge timing: press n={} p95={:.1f}us release n={} p95={:.1f}us callback hold error n={} p95={:.1f}us",
            downStats.samples, downStats.p95, upStats.samples, upStats.p95, holdErrors.samples, holdErrors.p95);
        double fps = frameSeconds > 0 ? frameCount / frameSeconds : 0;
        if(verbose) log::info("UIE frame rate={:.1f} command-to-game n={} p95={:.1f}us unmatched={} callbacks={}",
            fps, commands.samples, commands.p95, commandLatency.unmatchedRaw, commandLatency.unmatchedCallbacks);
        if(verbose) log::info("UIE raw-to-game: matched={} p50={:.1f}us p95={:.1f}us p99={:.1f}us unmatched raw={} callbacks={} overflow={}",
            latency.samples, latency.p50, latency.p95, latency.p99,
            rawLatency.unmatchedRaw, rawLatency.unmatchedCallbacks, rawLatency.overflow);
        auto h = uie::summarizeScratch(edges.holdsMs);
        auto scheduler = wayago::cbt::detail::Runtime::get().info();
        auto schedulerDetails = wayago::cbt::detail::SubtickEngine::get().metrics();
        if(schedulerDetails.restartStaged)
            log::info("UIE restart preview staged={} matched={} lead-us={:.2f} phase-zero={}",
                schedulerDetails.restartStaged,schedulerDetails.restartMatched,schedulerDetails.restartLeadUs,
                schedulerDetails.restartAtStart);
        if(verbose) log::info("UIE untimed callbacks excluded from latency matching={}",untimedCallbacks);
        auto const& peak=commandLatency.peaks;
        auto const& miss=commandLatency.misses;
        if(!verbose) log::info("UIE retry n={} p95={}us peak={}us misses={} stale-on-arrival={} pre-attempt={} fallback={}",
            commands.samples,commands.p95,peak.maxNs/1000,miss.total(),peak.staleArrival,peak.preAttempt,scheduler.fallbackFrames);
        if(miss.total()) log::info("UIE command misses: expired={} paused={} reset={} exit={} empty={} future={} opposite={}",
            miss.expired,miss.paused,miss.atReset,miss.atExit,miss.empty,miss.future,miss.opposite);
        auto const& st=schedulerDetails;
        if(st.adjacentStalls) log::info("UIE consecutive slow frame recoveries={}",st.adjacentStalls);
        if(st.coldStarts || st.lateInputs || st.invalidLong || st.invalidClock)
            log::info("UIE clock audit cold={} long={} invalid={} late={} before-origin={} before-frame={}",
                st.coldStarts,st.invalidLong,st.invalidClock,st.lateInputs,st.lateBeforeOrigin,st.lateBeforeFrame);
        if(verbose) log::info("UIE audit untimed-down={} untimed-up={} frame-long={} frame-clock={} frame-unarmed={} peak-dispatch-us={} peak-to-frame-us={}",st.untimedDown,st.untimedUp,st.invalidLong,st.invalidClock,st.invalidStart,peak.dispatchNs<0?-1.:peak.dispatchNs/1e3,peak.dispatchNs<0?-1.:(peak.preNs-peak.dispatchNs)/1e3);
        if(verbose || peak.slow) log::info("UIE command peak: total={:.3f}ms to-queue={:.3f}ms after-queue={:.3f}ms slow={} slow-on-arrival={} predates-resume={} idle-resumes={}",
            peak.maxNs/1e6,peak.preNs/1e6,peak.waitNs/1e6,peak.slow,peak.alreadySlow,peak.beforeResume,schedulerDetails.resumeClocks);
        auto const& intra=schedulerDetails.intra;
        if(verbose) log::info("UIE between steps (boundaries): total={} inside={} expired={} future={} busy-or-unsupported={} transferred={}",
            intra.boundaries,intra.inside,intra.expired,intra.future,intra.busy,intra.transferred);
        auto const& fc=schedulerDetails.frameClock;
        if(split.longFrames) log::info("UIE long frames: n={} update-over7={} outside-over7={} worst-ms={:.3f} update-ms={:.3f} outside-ms={:.3f}",
            split.longFrames,split.insideLong,split.tailLong,split.longest*1000,
            split.inside*1000,(split.longest-split.inside)*1000);
        if(verbose) log::info("UIE frame clock shared={} fallback={} max-observation-gap-us={:.3f}",fc.shared,fc.fallback,fc.maxGapUs);
        if(verbose) log::info("UIE OpenTick solo opened={} resumed={} interrupted={} continued={}",
            schedulerDetails.opened, schedulerDetails.resumed, schedulerDetails.interrupted, schedulerDetails.continued);
        if(verbose || scheduler.fallbackFrames || scheduler.lateInputs) log::info("UIE scheduler: mode={} active={} frames={} splits={} inputs={} fallbacks={} [stale={} timing={} (unprimed={} frame={} modified={} tick={} drift={}) death-aborts={} capture={} timeline={} commit={}] no-physics={} late={} timestamped={} queue-overflows={} resyncs={} avg-apply-delay={:.3f}ms max-apply-delay={:.3f}ms",
            static_cast<unsigned>(scheduler.mode), scheduler.active, scheduler.framesScheduled,
            scheduler.splitTicks, scheduler.inputsResolved, scheduler.fallbackFrames,
            scheduler.staleTickFallbacks, scheduler.invalidTimingFallbacks,
            schedulerDetails.unprimedTimelineFallbacks, schedulerDetails.invalidFrameTimingFallbacks,
            schedulerDetails.invalidModifiedDeltaFallbacks, schedulerDetails.invalidTickTimingFallbacks,
            schedulerDetails.clockDriftFallbacks, schedulerDetails.deathAborts, scheduler.captureFallbacks,
            scheduler.timelineFallbacks, scheduler.commitFallbacks, scheduler.framesWithoutPhysics,
            scheduler.lateInputs, scheduler.timestampedInputs, scheduler.queueOverflows,
            scheduler.clockResyncs, scheduler.averageInputApplyDelayMs,
            scheduler.maximumInputApplyDelayMs);
        if(verbose) log::info("UIE consistency: paired holds={} p50={:.3f}ms p95={:.3f}ms p99={:.3f}ms unpaired releases={} held={} interrupted={} invalid times={} hold overflow={}",
            h.samples, h.p50, h.p95, h.p99, edges.unpaired, edges.held(),
            edges.interrupted, edges.invalidTimes, edges.holdOverflow);
        if (exportEnabled) {
            if (rows.size() < 4096) {
                uie::ReportRow row;
                row.comparison = compare;
                row.benchmarkConfig=benchmarkConfig;
                row.localKey=localKey;
                row.bench=bench;
                row.rawReasons=rawLatency.misses;
                row.levelId=levelId;
                row.levelVersion=levelVersion;
                row.practice=practice;
                row.traceBegin=traceBegin;
                row.traceEnd=uie::flight.samples.size();
                if(!orderedRaw.empty())row.pairedEdges=pairedEdges;
                row.rawSamples=std::move(orderedRaw);
                row.extrapolation = extrapolation;
                row.frames = frames;
                row.frameOverflow = frameOverflow;
                row.slow320 = frameIntervals.slow320;
                row.slow240 = frameIntervals.slow240;
                row.worstMs = frameIntervals.worstMs;
                row.variableFrames = schedulerDetails.variableFrames;
                row.idleSyncs = schedulerDetails.idleSyncs;
                row.megaFlags = megaFlags;
                row.megaLoaded = megaLoaded;
                row.inputConflict = inputConflict;
                row.fps = fps;
                row.commands = commands;
                row.dispatch = dispatch;
                row.toFrame = toFrame;
                row.relayUnmatched = relay.unmatched;
                row.relayDropped = relay.dropped;
                row.relayPumps = relay.pumps;
                auto const& sd=schedulerDetails;
                row.opened=sd.opened; row.resumed=sd.resumed; row.interruptedOpen=sd.interrupted;
                row.afterStep=sd.afterStep;
                row.openN=sd.openCount; row.regularN=sd.regularCount;
                row.openAvgUs=sd.openCount ? sd.openFrameUs/sd.openCount : 0;
                row.regularAvgUs=sd.regularCount ? sd.regularFrameUs/sd.regularCount : 0;
                row.openMaxUs=sd.openMaxUs; row.regularMaxUs=sd.regularMaxUs;
                row.probeN = probe.matched;
                row.probeWait = probe.waited;
                row.probeLater = probe.later;
                row.probeDiscard = probe.discarded + probe.count;
                row.probeMiss = probe.missing;
                row.visibleUs = probe.visibleUs;
                row.waitUs = probe.waitUs;
                row.laterUs = probe.laterUs;
                row.earlyEdges = relay.earlyEdges;
                row.relaySame = relay.sameFrame;
                row.earlyPresses = relay.earlyPresses;
                row.samePresses = relay.samePresses;
                row.laterPresses = relay.laterPresses;
                row.laterNoStep = relay.laterNoStep;
                row.noStepPresses = relay.noStepPresses;
                row.laterWithStep = relay.laterWithStep;
                row.withStepPresses = relay.withStepPresses;
                row.relayLater = relay.laterFrame;
                row.relayTraceOverflow = relay.traceOverflow;
                row.pumpMeanUs = relay.pumps ? relay.pumpTotalUs / relay.pumps : 0.;
                row.pumpMaxUs = relay.pumpMaxUs;
                row.recheckUs = schedulerDetails.recheckUs;
                row.phaseAdjustments = schedulerDetails.phaseAdjustments;
                row.deferredFrames = schedulerDetails.deferredFrames;
                row.extendedEdges = schedulerDetails.extendedEdges;
                row.maxDeferredGapUs = schedulerDetails.maxDeferredGapUs;
                row.mappedHolds = schedulerDetails.mappedHolds;
                row.linearMaeUs = schedulerDetails.linearMaeUs;
                row.mappedMaeUs = schedulerDetails.mappedMaeUs;
                row.referenceMaeUs = schedulerDetails.referenceMaeUs;
                row.downStats = downStats;
                row.upStats = upStats;
                row.holdErrors = holdErrors;
                row.phaseCorrectionUs = schedulerDetails.phaseCorrectionUs;
                row.maxLateUs = schedulerDetails.maxLateUs;
                row.meanLateUs = schedulerDetails.meanLateUs;
                if (commands.samples <= sampleBudget) {
                    sampleBudget -= commands.samples;
                    row.commandSamples = commandLatency.latencyUs;
                }
                row.commandMisses = commandLatency.unmatchedRaw + commandLatency.unmatchedCallbacks;
                row.misses=miss;
                row.peak=peak;
                if(peak.firstGeneration && schedulerDetails.firstCommitGeneration==peak.firstGeneration &&
                   schedulerDetails.firstCommitTick==1){
                    row.peak.firstTickCommitted=true;
                    row.peak.firstTickEdges=schedulerDetails.firstCommitEdges;
                }
                row.commandOverflow = commandLatency.overflow;
                row.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                row.attempt = ++attempt;
                row.reason = reason;
                row.updates = s; row.updateWork = work; row.handler = d; row.holds = h;
                row.pendingUpdates=pendingUpdates; row.pendingWork=pendingWork;
                row.intervalOverflow = overflow; row.updateWorkOverflow = updateWorkOverflow;
                row.durationOverflow = durationOverflow;
                row.holdOverflow = edges.holdOverflow;
                row.presses = edges.presses; row.releases = edges.releases;
                row.repeats = edges.repeats; row.unpaired = edges.unpaired;
                row.held = edges.held(); row.interrupted = edges.interrupted;
                row.unknown = edges.unknownButtons;
                row.windows = windows.windows; row.activeWindows = windows.active;
                row.multipleWindows = windows.multiple;
                row.inputPhase = phase; row.phaseOutside = inputPhase.outside;
                row.phaseOverflow = inputPhase.overflow;
                row.rawInputPhase = rawPhase; row.rawPhaseOutside = rawInputPhase.outside;
                row.rawPhaseOverflow = rawInputPhase.overflow;
                row.rawLatency = latency;
                row.unmatchedRaw = rawLatency.unmatchedRaw;
                row.unmatchedCallbacks = rawLatency.unmatchedCallbacks;
                row.rawOverflow = rawLatency.overflow;
                row.schedulerFrames = scheduler.framesScheduled;
                row.schedulerSplits = scheduler.splitTicks;
                row.schedulerInputs = scheduler.inputsResolved;
                row.schedulerFallbacks = scheduler.fallbackFrames;
                row.schedulerNoPhysics = scheduler.framesWithoutPhysics;
                row.schedulerStaleFallbacks = scheduler.staleTickFallbacks;
                row.schedulerInvalidTimingFallbacks = scheduler.invalidTimingFallbacks;
                row.schedulerCaptureFallbacks = scheduler.captureFallbacks;
                row.schedulerTimelineFallbacks = scheduler.timelineFallbacks;
                row.schedulerCommitFallbacks = scheduler.commitFallbacks;
                row.schedulerUnprimedFallbacks = schedulerDetails.unprimedTimelineFallbacks;
                row.schedulerInvalidFrameTimingFallbacks = schedulerDetails.invalidFrameTimingFallbacks;
                row.schedulerInvalidModifiedDeltaFallbacks = schedulerDetails.invalidModifiedDeltaFallbacks;
                row.schedulerInvalidTickTimingFallbacks = schedulerDetails.invalidTickTimingFallbacks;
                row.schedulerClockDriftFallbacks = schedulerDetails.clockDriftFallbacks;
                row.schedulerDeathAborts = schedulerDetails.deathAborts;
                row.schedulerLateInputs = scheduler.lateInputs;
                row.coldStarts=schedulerDetails.coldStarts;
                row.beforeOrigin=schedulerDetails.lateBeforeOrigin;
                row.beforeFrame=schedulerDetails.lateBeforeFrame;
                row.overdueSolo=schedulerDetails.overdueSoloSteps;
                row.schedulerTimestampedInputs = scheduler.timestampedInputs;
                row.schedulerMode = static_cast<std::uint8_t>(scheduler.mode);
                row.schedulerActive = scheduler.active;
                row.schedulerConflict = scheduler.conflictingModLoaded;
                row.schedulerQueueOverflows = scheduler.queueOverflows;
                row.schedulerClockResyncs = scheduler.clockResyncs;
                row.schedulerLastStepCount = scheduler.lastPhysicsStepCount;
                row.schedulerQueueHighWatermark = scheduler.queueHighWatermark;
                row.schedulerLastFrameMs = scheduler.lastFrameDurationMs;
                row.schedulerMaxClockDriftMs = scheduler.maximumTickClockDriftMs;
                row.schedulerAvgApplyDelayMs = scheduler.averageInputApplyDelayMs;
                row.schedulerMaxApplyDelayMs = scheduler.maximumInputApplyDelayMs;
                rows.push_back(std::move(row));
            } else ++skippedRows;
        }
        for (std::size_t player = 0; player < edges.buttons.size(); ++player)
            for (std::size_t button = 0; button < edges.buttons[player].size(); ++button) {
                auto const& b = edges.buttons[player][button];
                if (b.repeats || b.unpaired)
                    log::info("UIE button: player={} button={} events={} repeats={} unpaired={}",
                        player + 1, button, b.events, b.repeats, b.unpaired);
            }
    }
};
Session session;
uie::RelayGate relayGate;
}

namespace uie {
// Called before the original GJBaseGameLayer::update, never mid-physics.
// Geode dispatch can run bindings that synchronously pause, retry or quit.
bool waveDisplayAllowed(PlayLayer* layer) {
    return session.layer==layer && !session.paused && !session.compare &&
        (session.lastDisplay=="Off" || session.lastDisplay=="Classic") &&
        session.megaFlags.find("Hitboxes")==std::string::npos;
}
static bool earlyDispatch=false;
RelayWindow earlyWindow;
std::uint64_t relayAttempt(){return session.generation;}
bool earlyEnabled(){ return session.earlyRelay && session.layer && !session.paused; }
bool savedDeathHitboxes(PlayLayer* layer){
    return session.layer==layer && session.megaLoaded &&
        session.megaFlags.find("OnDeath")!=std::string::npos;
}
bool drainBeforeUpdate(PlayLayer* layer,bool early) {
    if (relayGate.draining) return false;
    if (!session.activeRelay || session.layer != layer || session.paused || layer->m_isPaused) return true;
    auto* view = CCDirector::sharedDirector()->getOpenGLView();
    if (!view || !view->isOpenGLReady()) return true;
    auto generation = session.generation;
    bool measure = session.diagnostics;
    double start = measure ? geode::utils::getInputTimestamp() : 0;
    if(measure && session.earlyRelay){
        if(early) session.relay.earlyStart=start;
        session.relay.regularPoll=early?0:start;
    }
    struct Clear { ~Clear(){earlyDispatch=false;} } clear;
    earlyDispatch=early;
    bool valid = relayGate.run([&] { view->pumpRawInput(); }, [&] {
        return session.layer == layer && session.generation == generation &&
            PlayLayer::get() == layer && layer->getParent() && !session.paused &&
            !layer->m_isPaused && !layer->m_playerDied;
    });
    if (valid && measure) {
        double cost=geode::utils::getInputTimestamp()-start;
        if(early){ ++session.relay.earlyPolls; session.relay.earlyCostUs+=cost*1e6; }
        else session.relay.recordPump(cost);
    }
    return valid;
}
void relayApplied(double stamp, bool down) {
    if (!session.diagnostics || !session.layer || session.paused) return;
    if (stamp > 0) session.probe.commit(stamp, down);
    if (session.relay.pendingCount) session.relay.applied(stamp, down);
}
bool beforeRestart(PlayLayer* layer) {
    if (session.layer != layer) return false;
    bool advance = session.compare && countTrial(true, session.commandLatency.latencyUs.size(), session.edges.presses);
    if(session.diagnostics) session.resetStart=static_cast<std::int64_t>(geode::utils::getInputTimestamp()*1e9);
    session.report("reset");
    if(session.diagnostics) session.reportEnd=static_cast<std::int64_t>(geode::utils::getInputTimestamp()*1e9);
    session.paused = true;
    ++session.generation;
    if (advance) ++session.trial;
    session.selectTrial();
    return true;
}
bool afterRestart(PlayLayer* layer) {
    if (session.layer != layer) return false;
    session.begin(layer);
    return true;
}
void firstPhysics(PlayLayer* layer){
    if(session.diagnostics && session.layer==layer && !session.paused &&
       session.commandLatency.peaks.resetStart>0 && !session.commandLatency.peaks.firstPhysics){
        session.commandLatency.peaks.firstPhysics=static_cast<std::int64_t>(geode::utils::getInputTimestamp()*1e9);
        auto& engine=wayago::cbt::detail::SubtickEngine::get();
        if(engine.scheduledFrame() && uie::flight.enabled && !uie::flight.tick)
            session.commandLatency.peaks.firstGeneration=engine.generation();
    }
}
void finishObservedFrame(PlayLayer* layer){
    if(session.diagnostics && session.layer==layer && session.lastFrame>0 &&
       !session.paused && !session.split.end)
        session.split.end=geode::utils::getInputTimestamp();
}
static void observeQueue(PlayLayer* layer,double now) {
    // Native input may keep the same queue across several render frames.
    QueueScan scan{session.lastCommand,now};
    for (auto const& input : layer->m_queuedButtons) {
        if (input.m_isPlayer2 || static_cast<int>(input.m_button) != 1) continue;
        double stamp = input.m_timestamp;
        if (!scan.accept(stamp,input.m_isPush,session.lastCommand)) continue;
        if (wayago::cbt::detail::Runtime::get().isActive()) session.probe.latch(stamp, input.m_isPush);
        // Only GD's resolved P1 jump can promote a raw edge to a timing sample.
        int source=0;
        auto delivered=session.relay.confirm(stamp, input.m_isPush, now, &source);
        if(session.measuring && delivered>0 && session.bench.capture(source,input.m_isPush))
            session.rawLatency.capture(static_cast<std::int64_t>(stamp*1e9),input.m_isPush);
        session.commandLatency.capture(static_cast<std::int64_t>(stamp * 1e9), input.m_isPush,
            static_cast<std::int64_t>(now*1e9),static_cast<std::int64_t>(delivered*1e9));

    }
}
void beforeExternalDelta(GJBaseGameLayer* layer) {
    // CBF consumes queued buttons on return from its getModifiedDelta hook.
    // Read before chaining regardless of relative hook ordering. Never drain.
    if(!session.measuring || session.profile!="CBF96" || !session.diagnostics ||
       !session.layer || session.layer!=layer || session.paused || session.layer->m_playerDied)return;
    observeQueue(session.layer,geode::utils::getInputTimestamp());
}
double observeFrame(PlayLayer* layer) {
    // Preserve the same frame clock source even when CSV tracing is off.
    if (!session.diagnostics) return session.layer==layer && layer && !session.paused && !layer->m_playerDied
        ? geode::utils::getInputTimestamp() : 0.;
    if (session.layer != layer || session.paused || layer->m_playerDied) {
        if (session.layer == layer) session.lastFrame = 0;
        return 0;
    }
    const double now = geode::utils::getInputTimestamp();
    if (session.lastFrame > 0 && now > session.lastFrame) {
        session.frameIntervals.add(now - session.lastFrame);
        session.frameSeconds += now - session.lastFrame;
        ++session.frameCount;
    }
    if (!session.commandLatency.peaks.firstFrame)
        session.commandLatency.peaks.firstFrame=static_cast<std::int64_t>(now*1e9);
    session.split.boundary(session.lastFrame,now);
    session.lastFrame = now;
    // observeFrame runs before beginFrame clears the previous step count.
    auto const& scheduler = wayago::cbt::detail::SubtickEngine::get();
    session.probe.advance(now, scheduler.scheduledFrame(), scheduler.completedSteps());
    session.relay.nextFrame(scheduler.scheduledFrame(), scheduler.completedSteps());
    observeQueue(layer,now);
    session.relay.earlyStart=0;
    return now;
}
} // namespace uie

class $modify(UIEPlayLayer, PlayLayer) {
    struct Fields { bool quitting = false; bool warned = false; unsigned checks = 0; };
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        if (session.layer && session.layer != this) {
            session.report("replaced");
            session.flush();
        }
        session.startLevel(this);
        log::info("UIE level initialized");
        return true;
    }

    void postUpdate(float dt) {
        // Scene transitions can detach a PlayLayer and reuse it without init.
        if (!session.layer && PlayLayer::get() == this && getParent() && isRunning() &&
            !m_isPaused && !m_playerDied && !m_fields->quitting && !relayGate.draining) {
            session.startLevel(this);
            log::info("UIE session recovered on active PlayLayer");
        }
        if (session.layer == this && session.diagnostics && session.lastFrame && m_fields->checks) m_fields->checks = 0;
        if (session.layer == this && session.diagnostics && !session.paused && !session.lastFrame &&
            !m_playerDied && !m_fields->warned && ++m_fields->checks == 480) {
            m_fields->warned = true;
            log::warn("UIE postUpdate active without observed frame boundary; check getModifiedDelta hook");
        }
        if (!session.diagnostics) {
            PlayLayer::postUpdate(dt);
            return;
        }
        auto generation = session.generation;
        auto start = Clock::now();
        PlayLayer::postUpdate(dt);
        auto end = Clock::now();
        session.recordUpdateWork(end - start, generation);
        if (session.layer == this && generation == session.generation) session.update(end);
    }


    void pauseGame(bool unfocused) {
        if (session.layer == this) {
            if(uie::earlyWindow.owner==static_cast<GJBaseGameLayer*>(this)) uie::earlyWindow.cancelled=true;
            session.paused = true;
            session.consistency.held = false;
            session.relay.clearPending();
            session.probe.clear();
            session.commandLatency.pausePending();
            if(session.measuring) session.rawLatency.pausePending();
            session.lastFrame = 0;
            auto nowNs = static_cast<std::int64_t>(geode::utils::getInputTimestamp() * 1'000'000'000.0);
            session.inputPhase.close(session.previousNs, nowNs, false);
            session.rawInputPhase.close(session.previousNs, nowNs, false);
            session.hasPrevious = false;
            session.windows.close(false);
            session.edges.clearStates();
        }
        PlayLayer::pauseGame(unfocused);
    }

    void resume() {
        auto const generation=session.generation;
        bool const paused=session.layer==this && session.paused && m_isPaused;
        PlayLayer::resume();
        if (session.layer == this) {
            if (session.diagnostics) session.checkDisplay();
            if(paused && generation==session.generation && PlayLayer::get()==this && !m_isPaused){
                wayago::cbt::detail::SubtickEngine::get().resumeIdle(this);
                session.commandLatency.peaks.resumeNs=static_cast<std::int64_t>(geode::utils::getInputTimestamp()*1e9);
            }
            session.paused = false;
            session.hasPrevious = false;
        }
    }

    void onQuit() {
        m_fields->quitting = true;
        if (session.layer == this) {
            session.report("quit");
            session.flush();
            ++session.generation;
            session.layer = nullptr;
        }
        if (!session.layer) wayago::cbt::detail::Runtime::get().setNativeTrial(false);
        PlayLayer::onQuit();
    }

    void onExit() {
        if (session.layer == this) {
            session.report("exit");
            session.flush();
            ++session.generation;
            session.layer = nullptr;
        }
        if (!session.layer) wayago::cbt::detail::Runtime::get().setNativeTrial(false);
        PlayLayer::onExit();
    }
};

class $modify(UIEBaseGameLayer, GJBaseGameLayer) {
    void handleButton(bool down, int button, bool isPlayer1) {
        if (!session.diagnostics || !session.layer || static_cast<GJBaseGameLayer*>(session.layer) != this || session.paused) {
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            return;
        }
        auto generation = session.generation;
        auto inputNow = static_cast<std::int64_t>(geode::utils::getInputTimestamp() * 1'000'000'000.0);
        auto observedAt = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
        if(session.measuring && uie::flight.enabled && isPlayer1 && button==1) uie::flight.noteP1(down);
        session.edges.observe(down, button, isPlayer1, observedAt);
        session.inputPhase.observe(inputNow);
        if (isPlayer1 && button == 1) {
            if(wayago::cbt::detail::UntimedCallback::take(this,down)){
                ++session.untimedCallbacks;
                session.consistency.held=false;
            } else {
                auto rawBefore=session.rawLatency.latencyUs.size();
                auto cmdBefore=session.commandLatency.latencyUs.size();
                bool timed=!session.measuring || session.bench.callback(down);
                if(timed)
                    session.rawLatency.callback(inputNow, down);
                if(timed || !session.commandLatency.pending.empty())
                    session.commandLatency.callback(inputNow, down, &session.consistency);
                if(session.measuring && session.exportEnabled)
                    uie::tagMatch(session.pairedEdges,down,session.rawLatency.latencyUs,
                                  session.commandLatency.latencyUs,rawBefore,cmdBefore);
            }
        }
        session.windows.observe();
        auto start = Clock::now();
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
        session.recordDuration(Clock::now() - start, generation);
    }
};

// Keep hook registration reachable in optimized MSVC builds.
namespace {
geode::modifier::ModifyDerive<UIEPlayLayer, PlayLayer> playLayerRegistration;
geode::modifier::ModifyDerive<UIEBaseGameLayer, GJBaseGameLayer> inputRegistration;
}

$on_mod(Loaded) {
    static geode::comm::ListenerHandle keyboardListener = KeyboardInputEvent().listen([](KeyboardInputData& data) {
        if (session.diagnostics && session.layer && !session.paused) {
            auto timestampNs = static_cast<std::int64_t>(data.timestamp * 1'000'000'000.0);
            session.rawInputPhase.observe(timestampNs);
            if (data.action != KeyboardInputData::Action::Repeat) {
                bool down = data.action == KeyboardInputData::Action::Press;
                session.relay.capture(data.timestamp, geode::utils::getInputTimestamp(), down, relayGate.draining, uie::earlyDispatch, uie::benchmarkKey(data.native.code,int(data.key)));
                if(!session.measuring) session.rawLatency.capture(timestampNs, down);
            }
        }
        return false;
    });
    static geode::comm::ListenerHandle mouseListener = MouseInputEvent().listen([](MouseInputData& data) {
        if (session.diagnostics && session.layer && !session.paused) {
            auto timestampNs = static_cast<std::int64_t>(data.timestamp * 1'000'000'000.0);
            session.rawInputPhase.observe(timestampNs);
            bool down = data.action == MouseInputData::Action::Press;
            session.relay.capture(data.timestamp, geode::utils::getInputTimestamp(), down, relayGate.draining, uie::earlyDispatch, -1-int(data.button));
            if(!session.measuring)
                session.rawLatency.capture(timestampNs, down);
        }
        return false;
    });
    (void)keyboardListener;
    (void)mouseListener;
    log::info("UIE scheduler hooks: GJBaseGameLayer::getModifiedDelta, PlayerObject::update");
    wayago::cbt::detail::Runtime::get().reloadSettings();
    listenForSettingChanges<bool>("enabled", [](bool) {
        wayago::cbt::detail::Runtime::get().reloadSettings();
        wayago::cbt::detail::refreshCurrentLayer();
    });

    log::info("Subtick Input Engine 1.0.1 loaded; timestamp scheduler is available");
}

$on_game(ModsLoaded) {
    auto& runtime = wayago::cbt::detail::Runtime::get();
    runtime.reloadSettings();
    auto conflictId = wayago::cbt::detail::findInputConflictId();
    if (!conflictId.empty())
        log::warn("UIE scheduler inactive because conflicting input mod '{}' is loaded", conflictId);
}
