#include "benchmark96.hpp"
#pragma once
#include "metrics.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <ostream>
#include <string>
#include <system_error>

namespace uie {
struct ReportRow {
    RetryStats::Range pendingUpdates{},pendingWork{};
    RawInputLatency::Misses misses{};
    RawInputLatency::Peaks peak{};
    unsigned opened=0,resumed=0,interruptedOpen=0,afterStep=0,regularN=0,openN=0;
    double openAvgUs=0,openMaxUs=0,regularAvgUs=0,regularMaxUs=0;
    unsigned probeN = 0, probeWait = 0, probeLater = 0, probeDiscard = 0, probeMiss = 0;
    double visibleUs = 0, waitUs = 0, laterUs = 0;
    std::int64_t timestampMs = 0;
    std::size_t attempt = 0;
    bool comparison = false;
    bool megaLoaded = false;
    Summary frames{}, dispatch{}, toFrame{};
    std::uint64_t relayUnmatched = 0, relayDropped = 0, relayPumps = 0, earlyEdges = 0;
    double pumpMeanUs = 0, pumpMaxUs = 0;
    std::uint64_t relaySame = 0, relayLater = 0, relayTraceOverflow = 0;
    std::uint64_t earlyPresses = 0, samePresses = 0, laterPresses = 0, laterNoStep = 0;
    std::uint64_t noStepPresses = 0, laterWithStep = 0, withStepPresses = 0;
    double recheckUs = 0;
    std::uint64_t phaseAdjustments = 0, deferredFrames = 0, extendedEdges = 0;
        double maxDeferredGapUs = 0;
        std::uint64_t mappedHolds = 0;
        double linearMaeUs = 0, mappedMaeUs = 0, referenceMaeUs = 0;
    std::uint64_t frameOverflow = 0, slow320 = 0, slow240 = 0, variableFrames = 0, idleSyncs = 0;
    double worstMs = 0;
    std::string megaFlags;
    std::string extrapolation, inputConflict;
    double fps = 0;
    Summary commands{}, downStats{}, upStats{}, holdErrors{};
    double maxLateUs = 0, meanLateUs = 0, phaseCorrectionUs = 0;
    unsigned coldStarts=0,beforeOrigin=0,beforeFrame=0,overdueSolo=0;
    std::vector<double> commandSamples,rawSamples;
    BenchmarkInput bench{};
    RawInputLatency::Misses rawReasons{};
    std::string localKey,pairedEdges;
    std::string benchmarkConfig="off";
    int levelId=0,levelVersion=0;
    bool practice=false;
    std::uint64_t flightId=0,traceBegin=0,traceEnd=0;
    std::uint64_t commandMisses = 0, commandOverflow = 0;
    std::string reason;
    Summary updates{}, updateWork{}, handler{}, holds{};
    Summary inputPhase{};
    Summary rawInputPhase{};
    Summary rawLatency{};
    std::uint64_t intervalOverflow = 0, updateWorkOverflow = 0, durationOverflow = 0, holdOverflow = 0;
    std::uint64_t presses = 0, releases = 0, repeats = 0, unpaired = 0;
    std::uint64_t held = 0, interrupted = 0, unknown = 0;
    std::uint64_t windows = 0, activeWindows = 0, multipleWindows = 0;
    std::uint64_t phaseOutside = 0, phaseOverflow = 0;
    std::uint64_t rawPhaseOutside = 0, rawPhaseOverflow = 0;
    std::uint64_t unmatchedRaw = 0, unmatchedCallbacks = 0, rawOverflow = 0;
    std::uint64_t schedulerFrames = 0, schedulerSplits = 0, schedulerInputs = 0;
    std::uint64_t schedulerFallbacks = 0, schedulerLateInputs = 0, schedulerTimestampedInputs = 0;
    std::uint64_t schedulerNoPhysics = 0, schedulerStaleFallbacks = 0;
    std::uint64_t schedulerInvalidTimingFallbacks = 0, schedulerCaptureFallbacks = 0;
    std::uint64_t schedulerTimelineFallbacks = 0, schedulerCommitFallbacks = 0;
    std::uint64_t schedulerUnprimedFallbacks = 0, schedulerInvalidFrameTimingFallbacks = 0;
    std::uint64_t schedulerInvalidModifiedDeltaFallbacks = 0, schedulerInvalidTickTimingFallbacks = 0;
    std::uint64_t schedulerClockDriftFallbacks = 0;
    std::uint64_t schedulerDeathAborts = 0;
    std::uint64_t schedulerQueueOverflows = 0, schedulerClockResyncs = 0;
    std::uint8_t schedulerMode = 0;
    bool schedulerActive = false, schedulerConflict = false;
    std::uint32_t schedulerLastStepCount = 0, schedulerQueueHighWatermark = 0;
    double schedulerLastFrameMs = 0.0, schedulerMaxClockDriftMs = 0.0;
    double schedulerAvgApplyDelayMs = 0.0, schedulerMaxApplyDelayMs = 0.0;
};

inline std::string csvText(std::string const& value) {
    std::string out = "\"";
    // Prevent labels from being interpreted as spreadsheet formulas.
    if (!value.empty() && (value[0] == '=' || value[0] == '+' || value[0] == '-' ||
        value[0] == '@' || value[0] == '\t' || value[0] == '\r')) out += "'";
    for (char c : value) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + "\"";
}

inline void writeCsv(std::ostream& out, std::string const& label, std::vector<ReportRow> const& rows) {
    out.imbue(std::locale::classic());
    out << "uie_version,comparison,observed_fps,command_n,command_p95_us,command_p50_us,command_p99_us,command_samples_us,command_misses,command_overflow,"
        "press_n,press_p50_us,press_p95_us,release_n,release_p50_us,release_p95_us,callback_hold_error_n,callback_hold_error_p95_us,late_mean_us,late_max_us,"
        "open_n,open_resumed,open_interrupted,open_after_step,open_frame_n,open_frame_avg_us,open_frame_max_us,regular_frame_n,regular_frame_avg_us,regular_frame_max_us,probe_n,probe_wait,probe_later,probe_discard,probe_miss,visible_total_us,wait_total_us,later_total_us,relay_polls,relay_early_edges,relay_poll_mean_us,relay_poll_max_us,relay_same_frame,relay_later_frame,relay_trace_overflow,relay_early_presses,relay_same_presses,relay_later_presses,relay_later_no_step,relay_no_step_presses,relay_later_with_step,relay_with_step_presses,relay_n,relay_unmatched,relay_dropped,relay_dispatch_p95_us,relay_to_frame_p95_us,phase_recheck_us,phase_adjustments,deferred_frames,extended_edges,max_deferred_gap_us,mapped_holds,linear_hold_mae_us,mapped_hold_mae_us,reference_032_hold_mae_us,"
        "frame_n,frame_p50_ms,frame_p99_ms,frame_overflow,frames_ge_3125us,frames_ge_4167us,max_frame_ms,variable_frames,idle_syncs,saved_mega_flags,phase_correction_us,megahack_loaded,extrapolation_label,input_conflict_id,profile,timestamp_ms,attempt,reason,update_n,update_p50_ms,update_p95_ms,update_p99_ms,"
        "update_overflow,update_work_n,update_work_p50_us,update_work_p95_us,update_work_p99_us,update_work_overflow,"
        "handler_n,handler_p50_us,handler_p95_us,handler_p99_us,handler_overflow,"
        "hold_n,hold_p50_ms,hold_p95_ms,hold_p99_ms,hold_overflow,presses,releases,repeats,"
        "unpaired,held,interrupted,unknown,windows,active_windows,multiple_windows,phase_n,phase_p50_pct,phase_p95_pct,phase_p99_pct,phase_outside,phase_overflow,raw_phase_n,raw_phase_p50_pct,raw_phase_p95_pct,raw_phase_p99_pct,raw_phase_outside,raw_phase_overflow,raw_latency_n,raw_latency_p50_us,raw_latency_p95_us,raw_latency_p99_us,raw_unmatched,callback_unmatched,raw_overflow,"
        "scheduler_frames,scheduler_splits,scheduler_inputs,scheduler_fallbacks,scheduler_no_physics,scheduler_stale_fallbacks,scheduler_invalid_timing_fallbacks,scheduler_unprimed_fallbacks,scheduler_invalid_frame_timing_fallbacks,scheduler_invalid_modified_delta_fallbacks,scheduler_invalid_tick_timing_fallbacks,scheduler_clock_drift_fallbacks,scheduler_death_aborts,scheduler_capture_fallbacks,scheduler_timeline_fallbacks,scheduler_commit_fallbacks,scheduler_late_inputs,scheduler_timestamped_inputs,scheduler_mode,scheduler_active,scheduler_conflict,scheduler_queue_overflows,scheduler_clock_resyncs,scheduler_last_steps,scheduler_queue_high_watermark,scheduler_last_frame_ms,scheduler_max_clock_drift_ms,scheduler_avg_apply_delay_ms,scheduler_max_apply_delay_ms,cmd_expired,cmd_paused,cmd_reset,cmd_exit,cb_empty,cb_future,cb_opposite,peak_total_ns,peak_pre_queue_ns,peak_to_dispatch_ns,peak_after_queue_ns,cmd_stale_arrival,cmd_pre_attempt,dispatch_over10,queue_over10,peak_stamp_from_attempt_ns,retry_report_ns,retry_setup_ns,first_frame_ns,first_edges_ns,first_physics_ns,first_generation,first_tick_edges,cold_starts,late_before_origin,late_before_frame,overdue_solo_steps,level_id,level_version,practice,flight_id,trace_begin,trace_end,local_key,bench_key,bench_ignored,initial_raw_release,initial_callback_release,mixed_keys,raw_expired,raw_reset,raw_exit,raw_empty,raw_future,raw_opposite,paired_edges,benchmark_config,raw_samples_us\n";
    out << std::setprecision(9);
    for (auto const& r : rows) {
        out << "1.0.0," << int(r.comparison) << ',' << r.fps << ',' << r.commands.samples << ',' << r.commands.p95
            << ',' << r.commands.p50 << ',' << r.commands.p99 << ',';
        for (std::size_t i = 0; i < r.commandSamples.size(); ++i) {
            if (i) out << '|';
            out << r.commandSamples[i];
        }
        out
            << ',' << r.commandMisses << ',' << r.commandOverflow
            << ',' << r.downStats.samples << ',' << r.downStats.p50 << ',' << r.downStats.p95
            << ',' << r.upStats.samples << ',' << r.upStats.p50 << ',' << r.upStats.p95
            << ',' << r.holdErrors.samples << ',' << r.holdErrors.p95 << ',' << r.meanLateUs << ',' << r.maxLateUs
            << ',' << r.opened << ',' << r.resumed << ',' << r.interruptedOpen << ',' << r.afterStep
            << ',' << r.openN << ',' << r.openAvgUs << ',' << r.openMaxUs
            << ',' << r.regularN << ',' << r.regularAvgUs << ',' << r.regularMaxUs
            << ',' << r.probeN << ',' << r.probeWait << ',' << r.probeLater << ',' << r.probeDiscard << ',' << r.probeMiss
            << ',' << r.visibleUs << ',' << r.waitUs << ',' << r.laterUs
            << ',' << r.relayPumps << ',' << r.earlyEdges << ',' << r.pumpMeanUs << ',' << r.pumpMaxUs << ',' << r.relaySame << ',' << r.relayLater << ',' << r.relayTraceOverflow
            << ',' << r.earlyPresses << ',' << r.samePresses << ',' << r.laterPresses << ',' << r.laterNoStep << ',' << r.noStepPresses << ',' << r.laterWithStep << ',' << r.withStepPresses
            << ',' << r.dispatch.samples << ',' << r.relayUnmatched << ',' << r.relayDropped
            << ',' << r.dispatch.p95 << ',' << r.toFrame.p95 << ',' << r.recheckUs
            << ',' << r.phaseAdjustments << ',' << r.deferredFrames << ',' << r.extendedEdges << ',' << r.maxDeferredGapUs << ',' << r.mappedHolds << ',' << r.linearMaeUs << ',' << r.mappedMaeUs << ',' << r.referenceMaeUs
            << ',' << r.frames.samples << ',' << r.frames.p50 << ',' << r.frames.p99 << ',' << r.frameOverflow
            << ',' << r.slow320 << ',' << r.slow240 << ',' << r.worstMs << ',' << r.variableFrames
            << ',' << r.idleSyncs << ',' << csvText(r.megaFlags)
            << ',' << r.phaseCorrectionUs << ',' << int(r.megaLoaded) << ',' << csvText(r.extrapolation) << ',' << csvText(r.inputConflict)
            << ',' << csvText(label) << ',' << r.timestampMs << ',' << r.attempt << ',' << csvText(r.reason)
            << ',' << r.updates.samples << ',' << r.updates.p50 << ',' << r.updates.p95 << ',' << r.updates.p99
            << ',' << r.intervalOverflow << ',' << r.updateWork.samples << ',' << r.updateWork.p50
            << ',' << r.updateWork.p95 << ',' << r.updateWork.p99 << ',' << r.updateWorkOverflow
            << ',' << r.handler.samples << ',' << r.handler.p50
            << ',' << r.handler.p95 << ',' << r.handler.p99 << ',' << r.durationOverflow
            << ',' << r.holds.samples << ',' << r.holds.p50 << ',' << r.holds.p95 << ',' << r.holds.p99
            << ',' << r.holdOverflow << ',' << r.presses << ',' << r.releases << ',' << r.repeats
            << ',' << r.unpaired << ',' << r.held << ',' << r.interrupted << ',' << r.unknown
            << ',' << r.windows << ',' << r.activeWindows << ',' << r.multipleWindows
            << ',' << r.inputPhase.samples << ',' << r.inputPhase.p50 << ',' << r.inputPhase.p95 << ',' << r.inputPhase.p99
            << ',' << r.phaseOutside << ',' << r.phaseOverflow
            << ',' << r.rawInputPhase.samples << ',' << r.rawInputPhase.p50 << ',' << r.rawInputPhase.p95 << ',' << r.rawInputPhase.p99
            << ',' << r.rawPhaseOutside << ',' << r.rawPhaseOverflow
            << ',' << r.rawLatency.samples << ',' << r.rawLatency.p50 << ',' << r.rawLatency.p95 << ',' << r.rawLatency.p99
            << ',' << r.unmatchedRaw << ',' << r.unmatchedCallbacks << ',' << r.rawOverflow
            << ',' << r.schedulerFrames << ',' << r.schedulerSplits << ',' << r.schedulerInputs
            << ',' << r.schedulerFallbacks << ',' << r.schedulerNoPhysics << ',' << r.schedulerStaleFallbacks
            << ',' << r.schedulerInvalidTimingFallbacks << ',' << r.schedulerUnprimedFallbacks
            << ',' << r.schedulerInvalidFrameTimingFallbacks << ',' << r.schedulerInvalidModifiedDeltaFallbacks
            << ',' << r.schedulerInvalidTickTimingFallbacks << ',' << r.schedulerClockDriftFallbacks
            << ',' << r.schedulerDeathAborts
            << ',' << r.schedulerCaptureFallbacks
            << ',' << r.schedulerTimelineFallbacks << ',' << r.schedulerCommitFallbacks
            << ',' << r.schedulerLateInputs << ',' << r.schedulerTimestampedInputs
            << ',' << static_cast<unsigned>(r.schedulerMode) << ',' << (r.schedulerActive ? 1 : 0)
            << ',' << (r.schedulerConflict ? 1 : 0) << ',' << r.schedulerQueueOverflows << ',' << r.schedulerClockResyncs
            << ',' << r.schedulerLastStepCount << ',' << r.schedulerQueueHighWatermark
            << ',' << r.schedulerLastFrameMs << ',' << r.schedulerMaxClockDriftMs
            << ',' << r.schedulerAvgApplyDelayMs << ',' << r.schedulerMaxApplyDelayMs
            << ',' << r.misses.expired << ',' << r.misses.paused << ',' << r.misses.atReset
            << ',' << r.misses.atExit << ',' << r.misses.empty << ',' << r.misses.future << ',' << r.misses.opposite
            << ',' << r.peak.maxNs << ',' << r.peak.preNs << ',' << r.peak.dispatchNs << ',' << r.peak.waitNs << ',' << r.peak.staleArrival << ',' << r.peak.preAttempt << ',' << r.peak.dispatchSlow << ',' << r.peak.queueSlow << ',' << r.peak.peakFromStartNs;
        auto const& p=r.peak;
        bool valid=p.resetStart>0 && p.reportEnd>=p.resetStart && p.attemptNs>=p.reportEnd;
        out<<','<<(valid?p.reportEnd-p.resetStart:-1)<<','<<(valid?p.attemptNs-p.reportEnd:-1)
           <<','<<(p.attemptNs>0 && p.firstFrame>=p.attemptNs?p.firstFrame-p.attemptNs:-1)<<',';
        for(unsigned i=0;i<p.recorded;++i){
            auto const& e=p.first[i];
            if(i) out<<';';
            out<<(e.down?'D':'U')<<':'<<e.stamp<<':'<<e.dispatch<<':'<<e.seen<<':'<<e.applied;
        }
        out<<','<<(p.attemptNs>0 && p.firstPhysics>=p.attemptNs?p.firstPhysics-p.attemptNs:-1)
           <<','<<p.firstGeneration<<','<<(p.firstTickCommitted?static_cast<long long>(p.firstTickEdges):-1LL)
           <<','<<r.coldStarts<<','<<r.beforeOrigin<<','<<r.beforeFrame<<','<<r.overdueSolo
           <<','<<r.levelId<<','<<r.levelVersion<<','<<int(r.practice)<<','<<r.flightId
           <<','<<r.traceBegin<<','<<r.traceEnd<<','<<r.localKey<<','<<r.bench.key<<','<<r.bench.ignored
           <<','<<r.bench.initialRaw<<','<<r.bench.initialCallback<<','<<r.bench.mixed
           <<','<<r.rawReasons.expired<<','<<r.rawReasons.atReset<<','<<r.rawReasons.atExit
           <<','<<r.rawReasons.empty<<','<<r.rawReasons.future<<','<<r.rawReasons.opposite<<','<<r.pairedEdges<<','<<r.benchmarkConfig<<',';
        for(std::size_t i=0;i<r.rawSamples.size();++i){
            if(i)out<<'|';
            out<<r.rawSamples[i];
        }
        out<<'\n';
    }
}

// Create a new file without overwriting an earlier session.
inline bool saveCsv(std::filesystem::path const& directory, std::string const& label,
                    std::vector<ReportRow> const& rows, std::filesystem::path& output) {
    if (rows.empty() || directory.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) return false;
    auto stamp = rows.front().timestampMs;
    for (unsigned i = 0; i < 1000; ++i) {
        auto candidate = directory / ("session-" + std::to_string(stamp) + "-" + std::to_string(i) + ".csv");
        bool exists = std::filesystem::exists(candidate, ec);
        if (ec) return false;
        if (exists) continue;
        std::ofstream file(candidate, std::ios::binary | std::ios::out);
        if (!file) return false;
        writeCsv(file, label, rows);
        file.close();
        if (!file) return false;
        output = candidate;
        return true;
    }
    return false;
}
}
