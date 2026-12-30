#include "runtime.hpp"

#include "engine/subtick_engine.hpp"

#include <Geode/Geode.hpp>

#include <array>
#include <string_view>

using namespace geode::prelude;

namespace wayago::cbt::detail {
    namespace {

    } // namespace

    std::string findInputConflictId() {
        constexpr std::array<std::string_view, 5> conflictIds = {
            "syzzi.click_between_frames",
            "zmx.cbf-lite",
            "square3ang.cbfextrapolate",
            "wayago.click-between-ticks",
            "chizz.superb-input-precision",
        };
        std::string found;
        auto loader = Loader::get();
        for (auto mod : loader->getAllMods()) {
            if (!mod || !mod->isLoaded()) {
                continue;
            }
            auto const& id = mod->getID();
            for (auto conflictId : conflictIds) {
                if (id == conflictId) {
                    if(!found.empty()) return "multiple";
                    found=id;
                }
            }
        }
        return found;
    }

    namespace {
        bool hasInputConflict() {
            return !findInputConflictId().empty();
        }
    } // namespace

    Runtime& Runtime::get() {
        static Runtime instance;
        return instance;
    }

    void Runtime::reloadSettings() {
        auto mod = Mod::get();
        m_enabled.store(mod->getSettingValue<bool>("enabled"), std::memory_order_relaxed);

        m_mode.store(InputMode::ExactSubtick, std::memory_order_relaxed);
        m_conflict.store(hasInputConflict(), std::memory_order_relaxed);
    }

    bool Runtime::isEnabled() const {
        return m_enabled.load(std::memory_order_relaxed) && !m_nativeTrial.load(std::memory_order_relaxed);
    }

    bool Runtime::isActive() const {
        return isEnabled() && !hasConflict();
    }

    bool Runtime::hasConflict() const {
        return m_conflict.load(std::memory_order_relaxed);
    }

    InputMode Runtime::mode() const {
        if (!isEnabled()) {
            return InputMode::Disabled;
        }
        return m_mode.load(std::memory_order_relaxed);
    }

    Capabilities Runtime::capabilities() const {
        return {
            .apiVersion = API_VERSION,
            .physicsRateHz = 240,
            .maximumBufferedInputs = 2048,
            .timestampFrequencyHz = SubtickEngine::get().timestampFrequencyHz(),
            .changesPhysicsRate = false,
            .patchesExecutable = false,
            .usesRawInputTimestamps = true,
            .usesFixedTickTimeline = true,
            .supportsExactSubtick = true,
            .allocatesInInputHotPath = false,
        };
    }

    RuntimeInfo Runtime::info() const {
        auto const metrics = SubtickEngine::get().metrics();
        return {
            .mode = mode(),
            .framesScheduled = metrics.framesScheduled,
            .splitTicks = metrics.splitTicks,
            .inputsResolved = metrics.inputsResolved,
            .fallbackFrames = metrics.fallbackFrames,
            .framesWithoutPhysics = metrics.framesWithoutPhysics,
            .staleTickFallbacks = metrics.staleTickFallbacks,
            .invalidTimingFallbacks = metrics.invalidTimingFallbacks,
            .captureFallbacks = metrics.captureFallbacks,
            .timelineFallbacks = metrics.timelineFallbacks,
            .commitFallbacks = metrics.commitFallbacks,
            .queueOverflows = metrics.queueOverflows,
            .clockResyncs = metrics.clockResyncs,
            .lateInputs = metrics.lateInputs,
            .timestampedInputs = metrics.timestampedInputs,
            .inputLatencySamples = metrics.inputLatencySamples,
            .queueHighWatermark = metrics.queueHighWatermark,
            .lastPhysicsStepCount = metrics.lastPhysicsStepCount,
            .lastFrameDurationMs = metrics.lastFrameDurationMs,
            .lastTickClockDriftMs = metrics.lastTickClockDriftMs,
            .maximumTickClockDriftMs = metrics.maximumTickClockDriftMs,
            .lastInputApplyDelayMs = metrics.lastInputApplyDelayMs,
            .averageInputApplyDelayMs = metrics.averageInputApplyDelayMs,
            .maximumInputApplyDelayMs = metrics.maximumInputApplyDelayMs,
            .enabled = isEnabled(),
            .active = isActive(),
            .conflictingModLoaded = hasConflict(),
        };
    }
} // namespace wayago::cbt::detail
