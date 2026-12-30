#include "restore_native.hpp"
#include "subtick_engine.hpp"

#include "step_plan.hpp"
#include "../../flight.hpp"

#include <Geode/Geode.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <windows.h>

using namespace geode::prelude;

namespace wayago::cbt::detail {
    namespace {
        constexpr double PHYSICS_TICK_DURATION = 1.0 / 240.0;
        constexpr double MAX_FRAME_DURATION = 0.2;
        constexpr double MAX_TICK_CLOCK_DRIFT = PHYSICS_TICK_DURATION * 2.0;

        InputRecord toInputRecord(PlayerButtonCommand const& command) {
            return {
                .button = static_cast<std::int32_t>(command.m_button),
                .originalStep = command.m_step,
                .push = command.m_isPush,
                .player2 = command.m_isPlayer2,
                .timestamp = command.m_timestamp,
            };
        }

        PlayerButtonCommand toPlayerCommand(InputRecord const& input) {
            return {
                .m_button = static_cast<PlayerButton>(input.button),
                .m_isPush = input.push,
                .m_isPlayer2 = input.player2,
                .m_step = input.originalStep,
                .m_timestamp = input.timestamp,
            };
        }
    } // namespace

    SubtickEngine& SubtickEngine::get() {
        static SubtickEngine instance;
        return instance;
    }

    void SubtickEngine::resetForLayer(PlayLayer* layer) {
        if (m_timestampFrequency == 0) {
            LARGE_INTEGER frequency;
            QueryPerformanceFrequency(&frequency);
            m_timestampFrequency = static_cast<std::uint64_t>(frequency.QuadPart);
        }

        primeTimeline(layer, layer ? now() : 0.0);
    }

    void SubtickEngine::resumeIdle(PlayLayer* layer) {
        if(!layer || m_layer!=layer || layer->m_isPaused || layer->m_playerDied) return;
        bool queued=!layer->m_queuedButtons.empty() || m_timeline.pendingCount() ||
                    m_timeline.unconsumedCount();
        if(resumeIdleClock(m_lastBoundary,m_nextTickStart,m_inputHorizon,now(),
                           m_frameArmed,m_tickPrepared,queued)){
            m_clockOrigin=m_lastBoundary;
            ++m_metrics.resumeClocks;
        }
    }

    bool SubtickEngine::beginFrame(PlayLayer* layer, double modifiedDelta, double observed,double frameDelta,bool openPrefix) {
        if (!layer) {
            return false;
        }

        if (m_layer != layer) {
            resetForLayer(layer);
        }

        auto const boundary = m_metrics.frameClock.select(m_lastBoundary,observed,now(),
            MAX_FRAME_DURATION,m_timeline.pendingInputs(),layer->m_queuedButtons);
        if (m_lastBoundary == 0.0 || m_nextTickStart == 0.0) {
            ++m_metrics.unprimedTimelineFallbacks;
            primeTimeline(layer, boundary);
            enableNativeFallback(layer);
            recordFallback(FallbackReason::InvalidTiming);
            return false;
        }

        if(!m_frameArmed && boundary-m_lastBoundary>MAX_FRAME_DURATION &&
           std::isfinite(modifiedDelta) && !layer->m_isPaused && !layer->m_playerDied &&
           coldFrame(m_lastBoundary,m_nextTickStart,m_inputHorizon,boundary,frameDelta,
                     MAX_FRAME_DURATION,m_tickPrepared || m_hasTimelineStep || m_restart.count ||
                     m_restartReady || m_timeline.pendingCount() || m_timeline.unconsumedCount(),
                     layer->m_queuedButtons)){
            m_clockOrigin=m_lastBoundary;
            ++m_metrics.coldStarts;
        }
        auto const frameDuration = boundary - m_lastBoundary;
        m_metrics.lastFrameDurationMs = frameDuration * 1000.0;

        if (m_tickPrepared || m_timeline.unconsumedCount() != 0) {
            recordFallback(FallbackReason::StaleTick);
            flushToVanilla(layer);
            return false;
        }

        if (!std::isfinite(frameDuration) || frameDuration <= 0.0 ||
            frameDuration > MAX_FRAME_DURATION) {
            if(!m_frameArmed) ++m_metrics.invalidStart;
            if(frameDuration>MAX_FRAME_DURATION) ++m_metrics.invalidLong;
            else ++m_metrics.invalidClock;
            ++m_metrics.invalidFrameTimingFallbacks;
            recordFallback(FallbackReason::InvalidTiming);
            flushToVanilla(layer);
            return false;
        }

        if (!std::isfinite(modifiedDelta)) {
            ++m_metrics.invalidModifiedDeltaFallbacks;
            recordFallback(FallbackReason::InvalidTiming);
            flushToVanilla(layer);
            return false;
        }

        if (m_frameArmed) m_cadence.finish(m_inputHorizon - m_nextTickStart, m_currentFrameTickCount);
        m_cadence.observe(frameDuration);
        if (m_cadence.active()) ++m_metrics.variableFrames;
        if (m_frameArmed) {
            if (m_frameDeferred) {
                ++m_metrics.deferredFrames;
                m_metrics.maxDeferredGapUs = std::max(m_metrics.maxDeferredGapUs,
                    (m_inputHorizon - m_nextTickStart) * 1e6);
            }
            m_frameDeferred = false;
            m_metrics.lastPhysicsStepCount = m_currentFrameTickCount;
            if (m_currentFrameTickCount == 0) {
                ++m_metrics.framesWithoutPhysics;
            }

            auto const clockDrift = m_inputHorizon - m_nextTickStart;
            auto const absoluteClockDrift = std::abs(clockDrift);
            m_metrics.lastTickClockDriftMs = clockDrift * 1000.0;
            m_metrics.maximumTickClockDriftMs =
                std::max(m_metrics.maximumTickClockDriftMs, absoluteClockDrift * 1000.0);

            bool idle = !m_frameHadInputs && !m_timeline.pendingCount() && layer->m_queuedButtons.empty();
            // Only inspect queues on actual drift. Never discard an edge on rebase.
            auto timedPending = [&] {
                for (auto const& event : m_timeline.pendingInputs())
                    if (requiresClock(event.push, event.timestamp)) return true;
                return false;
            };
            auto timedQueued = [&] {
                for (auto const& event : layer->m_queuedButtons)
                    if (requiresClock(event.m_isPush, event.m_timestamp)) return true;
                return false;
            };
            auto safeStall = [&] {
                auto p=layer->m_player1;
                if(!p || !idle || openPrefix || m_preservePair || !m_currentFrameTickCount ||
                   m_restartReady || m_restart.count || m_pressStamp>0 ||
                   layer->m_gameState.m_isDualMode || p->m_isPlatformer || p->m_isDead ||
                   layer->m_playerDied || layer->m_isPaused || layer->m_levelEndAnimationStarted ||
                   layer->m_gameState.m_timeWarp!=1.f) return false;
                for(auto const& button:p->m_holdingButtons) if(button.second) return false;
                return true;
            };
            double const elapsed=m_inputHorizon-m_priorHorizon;
            bool const safe=clockDrift>MAX_TICK_CLOCK_DRIFT*.5 && elapsed>MAX_TICK_CLOCK_DRIFT*.5 && safeStall();
            bool const adjacent=m_stalls.observe(clockDrift,elapsed,MAX_TICK_CLOCK_DRIFT,
                safe && std::abs(m_stepSeconds-PHYSICS_TICK_DURATION)<1e-10);
            bool const needsSync=std::isfinite(clockDrift) && absoluteClockDrift>MAX_TICK_CLOCK_DRIFT;
            bool const startupSync=needsSync && canRebaseStartup(timedPending(),timedQueued(),
                m_metrics.timestampedInputs!=0,m_pressStamp>0);
            if (needsSync && (startupSync || adjacent || (safe && clockDrift<=elapsed && elapsed<=.2))) {
                if(adjacent && !startupSync) ++m_metrics.adjacentStalls;
                m_nextTickStart = m_inputHorizon;
                m_clockOrigin=m_inputHorizon;
                m_carry = 0;
                m_phase = m_referencePhase = {};
                m_startup = {};
                m_recheck = {};
                m_cadence = {};
                ++m_metrics.idleSyncs;
            } else if (!std::isfinite(clockDrift) || absoluteClockDrift > MAX_TICK_CLOCK_DRIFT) {
                ++m_metrics.clockDriftFallbacks;
                recordFallback(FallbackReason::InvalidTiming);
                ++m_metrics.clockResyncs;
                flushToVanilla(layer);
                return false;
            }
            // Calibrate only between empty frames. Never retime a queued event,
            // alter a physics delta or change the game's step count.
            if (m_cadence.active() || absoluteClockDrift > MAX_TICK_CLOCK_DRIFT) {
                m_startup.count = m_recheck.count = 0;
            } else if (!m_startup.done) {
                double offset = m_startup.observe(clockDrift, m_currentFrameTickCount != 0, idle);
                m_nextTickStart += offset;
                if (offset != 0) { m_phase = m_referencePhase = {}; m_carry = 0; m_cadence = {}; }
                if (offset != 0) m_metrics.phaseCorrectionUs = offset * 1e6;
            } else {
                double shift = m_recheck.observe(clockDrift, m_currentFrameTickCount, idle);
                if (shift != 0) {
                    m_nextTickStart += shift;
                    m_phase = m_referencePhase = {}; m_carry = 0; m_cadence = {};
                    m_metrics.recheckUs = shift * 1e6;
                    ++m_metrics.phaseAdjustments;
                }
            }
        }

        auto const captureResult = captureQueuedInputs(layer);
        if (captureResult != CaptureResult::Success) {
            recordFallback(FallbackReason::Capture);
            flushToVanilla(layer);
            if (captureResult == CaptureResult::Overflow) {
                ++m_metrics.queueOverflows;
            }
            return false;
        }

        m_frameHadInputs = m_timeline.pendingCount() != 0;
        m_priorHorizon = m_lastBoundary;
        m_cleanFrame = !m_frameHadInputs;
        m_lastBoundary = boundary;
        m_inputHorizon = boundary;
        m_currentFrameTickCount = 0;
        m_frameArmed = true;
        layer->m_clickBetweenSteps = false;
        layer->m_clickOnSteps = false;

        ++m_metrics.framesScheduled;
        m_metrics.timestampedInputs += m_lastCapturedTimestampedInputs;
        m_metrics.queueHighWatermark = std::max(
            m_metrics.queueHighWatermark, static_cast<std::uint32_t>(m_timeline.highWatermark()));
        return true;
    }

    bool SubtickEngine::beginTick(PlayLayer* layer, float stepDelta, bool allowTransfer, bool continuing) {
        if (!layer || layer != m_layer || !m_frameArmed || m_tickPrepared) {
            if (layer) {
                recordFallback(FallbackReason::StaleTick);
                flushToVanilla(layer);
            }
            return false;
        }

        auto const tickDuration = tickDurationFromStep(stepDelta, layer->m_gameState.m_timeWarp);
        if (!tickDuration || *tickDuration > MAX_FRAME_DURATION) {
            ++m_metrics.invalidTickTimingFallbacks;
            recordFallback(FallbackReason::InvalidTiming);
            flushToVanilla(layer);
            return false;
        }

        // Most physics ticks carry no input. Advance the same clock on commit,
        // without preparing a scheduling window or touching the event arrays.
        m_hasTimelineStep = m_timeline.pendingCount() != 0;
        // An early prefix must not make its successor eligible for the
        // isolated-edge extension of this same physics step.
        double stamp = !m_preservePair && m_timeline.pendingCount() == 1 ? m_timeline.pendingInputs().front().timestamp : 0;
        bool const paired=m_preservePair;
        m_preservePair=false;
        // The remaining duration comes from the already dispatched prefix.
        // No event needs mapping. Advance the clock only on successful commit.
        m_clockDeferred=canDeferClock(continuing,allowTransfer,m_hasTimelineStep,
            m_currentFrameTickCount,layer->m_queuedButtons.empty(),*tickDuration);
        if(m_clockDeferred){
            m_cleanFrame=m_frameDeferred=false;
            m_stepSeconds=*tickDuration;
            m_tickPrepared=true;
            return true;
        }
        if(m_restartReady){
            m_clockDeferred=!continuing && !m_currentFrameTickCount && !m_simTime &&
                layer->m_queuedButtons.empty() && !layer->m_gameState.m_isDualMode &&
                restartAtBoundary(m_timeline.pendingInputs(),m_restartReady,m_nextTickStart,
                                  m_inputHorizon,*tickDuration,m_carry);
            if(m_clockDeferred) m_metrics.restartAtStart=m_restartReady;
            m_restartReady=0;
        }else if(stamp>0 && stamp<m_nextTickStart && !paired && !continuing &&
                 !m_currentFrameTickCount && layer->m_queuedButtons.empty() &&
                 !layer->m_gameState.m_isDualMode &&
                 overdueSolo(m_timeline.pendingInputs(),m_nextTickStart,m_inputHorizon,*tickDuration,m_carry)){
            m_clockDeferred=true;
            ++m_metrics.overdueSoloSteps;
        }
        // All edges are already due. Use the same timeline and handleButton
        // dispatch, leaving the span calculation for successful commit.
        auto const plan = m_clockDeferred
            ? StepPlan{{m_nextTickStart,*tickDuration,0},*tickDuration,{},false}
            : planStep(m_cadence, m_phase, m_carry, m_nextTickStart,
                *tickDuration, m_inputHorizon, stamp);
        auto const& mapped = plan.capture;
        m_localPhase = plan.phase;
        // Never pump raw input here. Edges strictly inside the
        // base capture cannot extend planStep or alter the phase clock.
        m_cleanFrame = m_cleanFrame && allowTransfer && !m_hasTimelineStep;
        if (m_currentFrameTickCount && std::abs(*tickDuration-PHYSICS_TICK_DURATION)<=1e-10) {
            auto& probe=m_metrics.intra;
            ++probe.boundaries;
            if (!layer->m_queuedButtons.empty()) {
                if (m_hasTimelineStep || layer->m_queuedButtons.size()>2) ++probe.busy;
                else if (layer->m_queuedButtons.size()==2) {
                    auto& queue=layer->m_queuedButtons;
                    if (m_cleanFrame && transferPairInside(queue,m_timeline,
                            toInputRecord(queue.front()),toInputRecord(queue.back()),
                            mapped,m_nextTickStart,m_inputHorizon,m_priorHorizon)) {
                        m_hasTimelineStep=m_frameHadInputs=true;
                        ++probe.inside;
                        ++probe.transferred;
                        m_metrics.timestampedInputs+=2;
                        m_metrics.queueHighWatermark=std::max(m_metrics.queueHighWatermark,2u);
                    } else ++probe.busy;
                }
                else {
                    auto edge=toInputRecord(layer->m_queuedButtons.front());
                    probe.observe(edge,mapped,m_inputHorizon,m_nextTickStart);
                    if (m_cleanFrame && transferInside(layer->m_queuedButtons,m_timeline,edge,
                            mapped,m_nextTickStart,m_inputHorizon,m_priorHorizon)) {
                        m_hasTimelineStep=m_frameHadInputs=true;
                        ++probe.transferred;
                        ++m_metrics.timestampedInputs;
                        m_metrics.queueHighWatermark=std::max(m_metrics.queueHighWatermark,1u);
                    }
                }
            }
        }
        if (layer->m_queuedButtons.size()>1 || m_hasTimelineStep) m_cleanFrame=false;
        if (m_hasTimelineStep && !m_timeline.beginFrame(mapped.start, mapped.duration, m_inputHorizon, 1)) {
            recordFallback(FallbackReason::Timeline);
            flushToVanilla(layer);
            return false;
        }

        // A ready command still pending after the final tick of a frame
        // has to wait for another frame. Count it once per affected frame.
        if (m_hasTimelineStep && m_timeline.pendingCount() != 0 &&
            m_timeline.pendingInputs().front().timestamp < m_inputHorizon) {
            m_frameDeferred = true;
        } else {
            m_frameDeferred = false;
        }
        if (m_hasTimelineStep && m_timeline.lastFrameLateInputCount()) {
            for (auto const& event : m_timeline.peekStep()) {
                double stamp = event.input.timestamp;
                if (stamp <= 0 || stamp >= mapped.start) continue;
                double late = (mapped.start - stamp) * 1e6;
                ++m_metrics.lateInputs;
                if(stamp<m_clockOrigin) ++m_metrics.lateBeforeOrigin;
                else if(stamp<m_priorHorizon) ++m_metrics.lateBeforeFrame;
                m_metrics.meanLateUs += (late - m_metrics.meanLateUs) / static_cast<double>(m_metrics.lateInputs);
                m_metrics.maxLateUs = std::max(m_metrics.maxLateUs, late);
            }
        }
        if (m_hasTimelineStep && (plan.expanded || plan.span > *tickDuration + 0.0005)) {
            for (auto const& event : m_timeline.peekStep()) {
                if (event.input.timestamp >= mapped.start + *tickDuration) ++m_metrics.extendedEdges;
            }
        }
        m_stepSeconds = *tickDuration;
        if(!m_clockDeferred) m_referencePhase.prepare(mapped.duration, m_stepSeconds);

        if (std::abs(m_stepSeconds - PHYSICS_TICK_DURATION) > 1e-7) m_pressStamp = 0;
        m_preparedTickDuration = plan.span;
        m_tickPrepared = true;
        return true;
    }

    void SubtickEngine::flushToVanilla(PlayLayer* layer) {
        if (!layer) {
            return;
        }

        requeueTimelineInputs(layer);
        enableNativeFallback(layer);
        primeTimeline(layer, now());
    }

    void SubtickEngine::abortForDeath(PlayLayer* layer) {
        ++m_metrics.deathAborts;
        if (layer) {
            layer->m_queuedButtons.clear();
            enableNativeFallback(layer);
        }
        primeTimeline(layer, layer ? now() : 0.0);
    }

    std::span<ScheduledInput const> SubtickEngine::peekStepInputs() const {
        if (!m_hasTimelineStep) return {};
        return m_timeline.peekStep();
    }

    bool SubtickEngine::commitStepInputs() {
        if (!m_tickPrepared || (m_hasTimelineStep && !m_timeline.commitStep())) {
            recordFallback(FallbackReason::Commit);
            return false;
        }

        if(m_clockDeferred){
            m_preparedTickDuration=completeEmptyClock(m_cadence,m_phase,m_carry,
                m_nextTickStart,m_stepSeconds,m_inputHorizon,m_localPhase,m_referencePhase);
            m_clockDeferred=false;
        }
        m_nextTickStart += m_preparedTickDuration;
        m_simTime += m_stepSeconds;
        auto& trace=uie::flight;
        if(trace.enabled){
            ++trace.tick;
            if(!m_metrics.firstCommitGeneration){
                m_metrics.firstCommitGeneration=m_generation;
                m_metrics.firstCommitTick=trace.tick;
                m_metrics.firstCommitEdges=trace.edges;
            }
            auto p=m_layer ? m_layer->m_player1 : nullptr;
            if(p && !m_layer->m_gameState.m_isDualMode && !p->m_isPlatformer && !p->m_isDead &&
               (p->m_isDart || p->m_isShip)){
                auto pos=p->getPosition();
                trace.append(m_generation,p->m_yVelocity,pos.x,pos.y,p->m_playerSpeed,
                    float(m_stepSeconds),p->m_isDart,p->m_isUpsideDown,p->m_isOnGround,
                    p->m_vehicleSize,p->m_gravity,p->m_gravityMod);
            }
            trace.clearTick();
        }
        ++m_currentFrameTickCount;
        m_preparedTickDuration = 0.0;
        m_tickPrepared = false;
        return true;
    }

    void SubtickEngine::recordSplitTick() {
        ++m_metrics.splitTicks;
    }

    void SubtickEngine::recordInputApplied(InputRecord const& input, double linear, double mapped, bool exact, bool early) {
        double const inputTimestamp = input.timestamp;
        if(!input.player2 && input.button==1 && inputTimestamp==0)
            ++(input.push ? m_metrics.untimedDown : m_metrics.untimedUp);
        if(uie::flight.enabled && input.button==1 && !input.player2)
            uie::flight.edge(exact ? mapped : linear,early,input.push,
                m_inputHorizon-m_priorHorizon,m_inputHorizon-inputTimestamp);
        // Score the two mappings against identical P1 jump timestamps and tick assignments.
        if (exact && input.button == 1 && !input.player2) {
            if (inputTimestamp <= 0 || std::abs(m_stepSeconds - PHYSICS_TICK_DURATION) > 1e-7) {
                m_pressStamp = 0;
            } else if (input.push) {
                m_pressStamp = inputTimestamp;
                m_linearPress = m_simTime + linear * m_stepSeconds;
                m_referencePress = m_simTime + m_referencePhase.map(linear) * m_stepSeconds;
                m_mappedPress = m_simTime + mapped * m_stepSeconds;
            } else if (m_pressStamp > 0) {
                if (inputTimestamp >= m_pressStamp) {
                    double hold = inputTimestamp - m_pressStamp;
                    double n = static_cast<double>(++m_metrics.mappedHolds);
                    auto update = [&](double& mean, double start, double fraction) {
                        double error = std::abs(m_simTime + fraction * m_stepSeconds - start - hold);
                        mean += (error * 1e6 - mean) / n;
                    };
                    update(m_metrics.linearMaeUs, m_linearPress, linear);
                    update(m_metrics.referenceMaeUs, m_referencePress, m_referencePhase.map(linear));
                    update(m_metrics.mappedMaeUs, m_mappedPress, mapped);
                }
                m_pressStamp = 0;
            }
        }
        ++m_metrics.inputsResolved;

        if (!std::isfinite(inputTimestamp) || inputTimestamp <= 0.0) {
            return;
        }

        auto const appliedAt = now();
        if(uie::flight.enabled && input.button==1 && !input.player2){
            uie::flight.stamp=inputTimestamp;
            uie::flight.applied=appliedAt;
        }
        auto const delayMs = (appliedAt - inputTimestamp) * 1000.0;
        if (input.button==1 && !input.player2 && appliedAt>=m_inputHorizon && m_inputHorizon>0) {
            double us=(appliedAt-m_inputHorizon)*1e6;
            auto& count=early ? m_metrics.openCount : m_metrics.regularCount;
            auto& sum=early ? m_metrics.openFrameUs : m_metrics.regularFrameUs;
            auto& peak=early ? m_metrics.openMaxUs : m_metrics.regularMaxUs;
            ++count;
            sum+=us;
            peak=std::max(peak,us);
        }
        if (!std::isfinite(delayMs) || delayMs < 0.0 || delayMs > 1000.0) {
            return;
        }

        ++m_metrics.inputLatencySamples;
        m_metrics.lastInputApplyDelayMs = delayMs;
        m_metrics.averageInputApplyDelayMs += (delayMs - m_metrics.averageInputApplyDelayMs) /
                                              static_cast<double>(m_metrics.inputLatencySamples);
        m_metrics.maximumInputApplyDelayMs = std::max(m_metrics.maximumInputApplyDelayMs, delayMs);
    }

    void SubtickEngine::resetMetrics() {
        m_metrics = {};
    }

    EngineMetrics SubtickEngine::metrics() const {
        return m_metrics;
    }

    std::uint64_t SubtickEngine::timestampFrequencyHz() const {
        if (m_timestampFrequency != 0) {
            return m_timestampFrequency;
        }

        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        return static_cast<std::uint64_t>(frequency.QuadPart);
    }

    double SubtickEngine::now() const {
        return geode::utils::getInputTimestamp();
    }

    void SubtickEngine::stageRestart(PlayLayer* layer){
        if(!layer || m_layer!=layer || m_frameArmed || layer->m_queuedButtons.empty()) return;
        m_restart.stage(layer->m_queuedButtons,now());
        m_metrics.restartStaged=m_restart.count;
    }

    SubtickEngine::CaptureResult SubtickEngine::captureQueuedInputs(PlayLayer* layer) {
        m_lastCapturedTimestampedInputs = 0;
        auto const inputCount = layer->m_queuedButtons.size();
        if(m_restart.count){
            auto n=m_restart.take(layer->m_queuedButtons);
            if(n && n<=m_timeline.availableCapacity()){
                for(unsigned i=0;i<n;++i)
                    if(!m_timeline.enqueue(m_restart.records[i])) return CaptureResult::Overflow;
                m_metrics.restartMatched=n;
                m_restartReady=n;
                m_metrics.restartLeadUs=(now()-m_restart.seen)*1e6;
                m_lastCapturedTimestampedInputs=n;
                layer->m_queuedButtons.clear();
                return CaptureResult::Success;
            }
        }
        if (inputCount == 0) return CaptureResult::Success;
        if (inputCount == 1) {
            auto const& command = layer->m_queuedButtons.front();
            if (!std::isfinite(command.m_timestamp)) return CaptureResult::InvalidTimestamp;
            if (!m_timeline.enqueue(toInputRecord(command))) return CaptureResult::Overflow;
            m_lastCapturedTimestampedInputs = command.m_timestamp > 0 ? 1 : 0;
            layer->m_queuedButtons.clear();
            return CaptureResult::Success;
        }
        if (inputCount > m_timeline.availableCapacity()) {
            return CaptureResult::Overflow;
        }

        for (auto const& input : layer->m_queuedButtons) {
            if (!std::isfinite(input.m_timestamp)) {
                return CaptureResult::InvalidTimestamp;
            }
        }

        for (auto const& input : layer->m_queuedButtons) {
            if (!m_timeline.enqueue(toInputRecord(input))) {
                return CaptureResult::Overflow;
            }
            if (input.m_timestamp > 0.0) {
                ++m_lastCapturedTimestampedInputs;
            }
        }
        layer->m_queuedButtons.clear();
        return CaptureResult::Success;
    }

    void SubtickEngine::recordFallback(FallbackReason reason) {
        ++m_metrics.fallbackFrames;

        switch (reason) {
        case FallbackReason::StaleTick:
            ++m_metrics.staleTickFallbacks;
            break;
        case FallbackReason::InvalidTiming:
            ++m_metrics.invalidTimingFallbacks;
            break;
        case FallbackReason::Capture:
            ++m_metrics.captureFallbacks;
            break;
        case FallbackReason::Timeline:
            ++m_metrics.timelineFallbacks;
            break;
        case FallbackReason::Commit:
            ++m_metrics.commitFallbacks;
            break;
        }
    }

    void SubtickEngine::enableNativeFallback(PlayLayer* layer) {
        layer->m_clickBetweenSteps = true;
        layer->m_clickOnSteps = false;
    }

    void SubtickEngine::requeueTimelineInputs(PlayLayer* layer) {
        restoreNative(m_timeline,layer->m_queuedButtons,toPlayerCommand);
    }

    void SubtickEngine::primeTimeline(PlayLayer* layer, double boundary) {
        m_stalls={};
        m_restart.count=0;
        m_restartReady=0;
        ++m_generation;
        uie::flight.reset();
        m_phase = m_referencePhase = {};
        m_carry = m_simTime = m_stepSeconds = m_pressStamp = 0;
        m_cadence = {};
        m_startup = {};
        m_recheck = {};
        m_frameHadInputs = false;
        m_frameDeferred = false;
        m_preservePair=false;
        m_timeline.reset();
        m_layer = layer;
        m_lastBoundary = layer ? boundary : 0.0;
        m_clockOrigin=m_lastBoundary;
        m_nextTickStart = layer ? boundary : 0.0;
        m_cleanFrame=false;
        m_priorHorizon=0;
        m_inputHorizon = layer ? boundary : 0.0;
        m_lastCapturedTimestampedInputs = 0;
        m_currentFrameTickCount = 0;
        m_preparedTickDuration = 0.0;
        m_frameArmed = false;
        m_clockDeferred=false;
        m_tickPrepared = false;
        m_hasTimelineStep = false;
    }
} // namespace wayago::cbt::detail
