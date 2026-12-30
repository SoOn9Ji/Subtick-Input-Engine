#pragma once

#include "open_slice.hpp"
#include "intraframe.hpp"
#include "tick_clock.hpp"

#include <cstdint>
#include <span>

class PlayLayer;

namespace wayago::cbt::detail {
    struct EngineMetrics {
        unsigned adjacentStalls=0;
        unsigned restartStaged=0,restartMatched=0;
        unsigned restartAtStart=0;
        std::uint64_t firstCommitGeneration=0,firstCommitTick=0;
        unsigned firstCommitEdges=0;
        double restartLeadUs=0;
        IntraFrameProbe intra;
        FrameClock frameClock;
        unsigned resumeClocks=0,untimedDown=0,untimedUp=0,invalidStart=0,invalidLong=0,invalidClock=0;
        unsigned coldStarts=0,lateBeforeOrigin=0,lateBeforeFrame=0;
        unsigned overdueSoloSteps=0;
        unsigned opened=0, resumed=0, interrupted=0, afterStep=0, continued=0;
        unsigned openCount=0, regularCount=0;
        double openFrameUs=0, regularFrameUs=0, openMaxUs=0, regularMaxUs=0;
        std::uint64_t framesScheduled = 0;
        std::uint64_t splitTicks = 0;
        std::uint64_t inputsResolved = 0;
        std::uint64_t fallbackFrames = 0;
        std::uint64_t framesWithoutPhysics = 0;
        std::uint64_t staleTickFallbacks = 0;
        std::uint64_t invalidTimingFallbacks = 0;
        std::uint64_t unprimedTimelineFallbacks = 0;
        std::uint64_t invalidFrameTimingFallbacks = 0;
        std::uint64_t invalidModifiedDeltaFallbacks = 0;
        std::uint64_t invalidTickTimingFallbacks = 0;
        std::uint64_t clockDriftFallbacks = 0;
        std::uint64_t deathAborts = 0;
        double maxLateUs = 0, meanLateUs = 0;
        std::uint64_t captureFallbacks = 0;
        std::uint64_t timelineFallbacks = 0;
        std::uint64_t commitFallbacks = 0;
        std::uint64_t queueOverflows = 0;
        std::uint64_t clockResyncs = 0, variableFrames = 0, idleSyncs = 0;
        double phaseCorrectionUs = 0, recheckUs = 0;
        std::uint64_t phaseAdjustments = 0, deferredFrames = 0, extendedEdges = 0;
        double maxDeferredGapUs = 0;
        std::uint64_t mappedHolds = 0;
        double linearMaeUs = 0, mappedMaeUs = 0, referenceMaeUs = 0;
        std::uint64_t lateInputs = 0;
        std::uint64_t timestampedInputs = 0;
        std::uint64_t inputLatencySamples = 0;
        std::uint32_t queueHighWatermark = 0;
        std::uint32_t lastPhysicsStepCount = 0;
        double lastFrameDurationMs = 0.0;
        double lastTickClockDriftMs = 0.0;
        double maximumTickClockDriftMs = 0.0;
        double lastInputApplyDelayMs = 0.0;
        double averageInputApplyDelayMs = 0.0;
        double maximumInputApplyDelayMs = 0.0;
    };

    class SubtickEngine final {
      public:
        static SubtickEngine& get();

        void resetForLayer(PlayLayer* layer);
        void stageRestart(PlayLayer* layer);
        void resumeIdle(PlayLayer* layer);
        bool beginFrame(PlayLayer* layer, double modifiedDelta, double observed,double frameDelta,bool openPrefix);
        bool beginTick(PlayLayer* layer, float stepDelta, bool allowTransfer, bool continuing);
        std::uint64_t generation() const { return m_generation; }
        bool scheduledFrame() const { return m_frameArmed; }
        unsigned completedSteps() const { return m_currentFrameTickCount; }
        void flushToVanilla(PlayLayer* layer);
        void abortForDeath(PlayLayer* layer);

        std::span<ScheduledInput const> peekStepInputs() const;
        bool commitStepInputs();
        void recordSplitTick();
        double mapFraction(double f) const { return m_localPhase.map(f); }
        void recordInputApplied(InputRecord const& input, double linear, double mapped, bool exact, bool early=false);
        void resetMetrics();
        double boundary() const { return m_inputHorizon; }
        double tickStart() const {return m_nextTickStart;}
        bool near480() const {
            double dt=m_inputHorizon-m_priorHorizon;
            return dt>=.0018 && dt<=.0024;
        }
        bool hasQueuedMotion() const { return m_timeline.pendingCount() || m_timeline.unconsumedCount(); }
        bool hasOpenCandidate() const { return m_timeline.pendingCount()==1 || m_timeline.pendingCount()==2; }
        OpenSlice previewOpen(OpenSlice& tail) const {
            tail={};
            if (!m_frameArmed || m_tickPrepared || std::abs(m_stepSeconds-1./240)>1e-7) return {};
            if (!OpenSlice::ready(m_metrics.framesScheduled,m_startup,m_carry,m_phase.residual)) {
                if(m_currentFrameTickCount || m_metrics.framesScheduled<6 ||
                   std::abs(m_stepSeconds-1./240)>1e-10) return {};
                return OpenSlice::startupSolo(m_timeline,m_nextTickStart,m_inputHorizon,m_phase,m_carry,m_cadence);
            }
            if (m_timeline.pendingCount()==2) {
                if ((m_currentFrameTickCount && !m_frameDeferred) ||
                    std::abs(m_stepSeconds-1./240)>1e-10) return {};
                auto next=m_cadence;
                next.finish(m_inputHorizon-m_nextTickStart,m_currentFrameTickCount);
                return OpenSlice::pair(m_timeline,m_nextTickStart,m_inputHorizon,m_phase,m_carry,next,tail);
            }
            if (m_currentFrameTickCount>0) {
                if (!m_frameDeferred) return {};
                if (m_currentFrameTickCount==1) {
                    auto slice=OpenSlice::afterStep(m_timeline,m_nextTickStart,m_inputHorizon,m_cadence,m_phase,m_carry);
                    if (slice) return slice;
                }
                if (std::abs(m_stepSeconds-1./240)>1e-10) return {};
                auto prior=OpenSlice::bounded(m_timeline,m_nextTickStart,m_inputHorizon,m_phase,m_carry);
                if (prior) return prior;
                auto next=m_cadence;
                next.finish(m_inputHorizon-m_nextTickStart,m_currentFrameTickCount);
                return OpenSlice::bounded(m_timeline,m_nextTickStart,m_inputHorizon,m_phase,m_carry,&next);
            }
            auto slice=OpenSlice::preview(m_timeline,m_nextTickStart,m_inputHorizon,m_cadence,m_phase,m_carry);
            if (slice || std::abs(m_stepSeconds-1./240)>1e-10) return slice;
            return OpenSlice::bounded(m_timeline,m_nextTickStart,m_inputHorizon,m_phase,m_carry,&m_cadence);
        }
        OpenSlice previewContinuation(float elapsed,double horizon,bool down) const {
            if (!m_frameArmed || m_tickPrepared || m_currentFrameTickCount ||
                !OpenSlice::ready(m_metrics.framesScheduled,m_startup,m_carry,m_phase.residual) ||
                std::abs(m_stepSeconds-1./240)>1e-10) return {};
            return OpenSlice::extend(m_timeline,m_nextTickStart,m_inputHorizon,m_phase,
                                     m_carry,m_cadence,elapsed,horizon,down);
        }
        bool pendingTail(OpenSlice const& tail) const {
            return tail && m_timeline.pendingCount()==1 && m_timeline.matches(0,tail.edge);
        }
        bool takeTail(OpenSlice const& tail,bool continuation) {
            if (!tail || !m_timeline.consumeIsolated(tail.edge)) return false;
            if (continuation) {
                m_preservePair=true;
                ++m_metrics.continued;
            }
            return true;
        }
        bool takeOpen(OpenSlice const& slice,OpenSlice const& tail) {
            if (!slice) return false;
            if (tail) {
                if (!m_timeline.consumePairHead(slice.edge,tail.edge)) return false;
            } else if (!m_timeline.consumeIsolated(slice.edge)) return false;
            if (m_currentFrameTickCount>0) {
                ++m_metrics.afterStep;
                m_frameDeferred=false;
            }
            m_preservePair=slice.preservePair;
            ++m_metrics.opened;
            return true;
        }
        void resumeOpen(bool normal) { if(normal) ++m_metrics.resumed; else ++m_metrics.interrupted; }

        EngineMetrics metrics() const;
        std::uint64_t timestampFrequencyHz() const;

      private:
        enum class CaptureResult : std::uint8_t {
            Success,
            Overflow,
            InvalidTimestamp,
        };

        enum class FallbackReason : std::uint8_t {
            StaleTick,
            InvalidTiming,
            Capture,
            Timeline,
            Commit,
        };

        double now() const;
        CaptureResult captureQueuedInputs(PlayLayer* layer);
        void recordFallback(FallbackReason reason);
        void enableNativeFallback(PlayLayer* layer);
        void requeueTimelineInputs(PlayLayer* layer);
        void primeTimeline(PlayLayer* layer, double boundary);

        std::uint64_t m_generation = 0;
        Timeline m_timeline;
        RestartBatch m_restart;
        unsigned m_restartReady=0;
        SubtickPhase m_phase, m_referencePhase, m_localPhase;
        double m_carry = 0;
        double m_simTime = 0, m_stepSeconds = 0;
        double m_pressStamp = 0, m_referencePress = 0, m_linearPress = 0, m_mappedPress = 0;
        VariableCadence m_cadence;
        StallHistory m_stalls;
        StartupPhase m_startup;
        PhaseRecheck m_recheck;
        bool m_frameHadInputs = false, m_frameDeferred = false;
        EngineMetrics m_metrics;
        PlayLayer* m_layer = nullptr;
        double m_lastBoundary = 0.0, m_clockOrigin=0;
        double m_nextTickStart = 0.0;
        double m_inputHorizon = 0.0, m_priorHorizon = 0.0;
        bool m_cleanFrame = false, m_preservePair = false;
        std::uint64_t m_timestampFrequency = 0;
        std::uint32_t m_lastCapturedTimestampedInputs = 0;
        std::uint32_t m_currentFrameTickCount = 0;
        double m_preparedTickDuration = 0.0;
        bool m_frameArmed = false;
        bool m_tickPrepared = false;
        bool m_clockDeferred = false;
        bool m_hasTimelineStep = false;
    };
} // namespace wayago::cbt::detail
