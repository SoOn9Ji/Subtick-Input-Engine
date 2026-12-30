#pragma once

#include <cstdint>

#include <Geode/loader/Dispatch.hpp>

#define MY_MOD_ID "wayago.click-between-ticks"

namespace wayago::cbt {
    inline constexpr std::uint32_t API_VERSION = 1;

    enum class InputMode : std::uint8_t {
        Disabled = 0,
        ExactSubtick = 1,
        CompatibilitySubtick = 2,
        PhysicsLock = 3,
    };

    struct Capabilities {
        std::uint32_t apiVersion;
        std::uint32_t physicsRateHz;
        std::uint32_t maximumBufferedInputs;
        std::uint64_t timestampFrequencyHz;
        bool changesPhysicsRate;
        bool patchesExecutable;
        bool usesRawInputTimestamps;
        bool usesFixedTickTimeline;
        bool supportsExactSubtick;
        bool allocatesInInputHotPath;
    };

    struct RuntimeInfo {
        InputMode mode;
        std::uint64_t framesScheduled;
        std::uint64_t splitTicks;
        std::uint64_t inputsResolved;
        std::uint64_t fallbackFrames;
        std::uint64_t framesWithoutPhysics;
        std::uint64_t staleTickFallbacks;
        std::uint64_t invalidTimingFallbacks;
        std::uint64_t captureFallbacks;
        std::uint64_t timelineFallbacks;
        std::uint64_t commitFallbacks;
        std::uint64_t queueOverflows;
        std::uint64_t clockResyncs;
        std::uint64_t lateInputs;
        std::uint64_t timestampedInputs;
        std::uint64_t inputLatencySamples;
        std::uint32_t queueHighWatermark;
        std::uint32_t lastPhysicsStepCount;
        double lastFrameDurationMs;
        double lastTickClockDriftMs;
        double maximumTickClockDriftMs;
        double lastInputApplyDelayMs;
        double averageInputApplyDelayMs;
        double maximumInputApplyDelayMs;
        bool enabled;
        bool active;
        bool conflictingModLoaded;
    };

    geode::Result<Capabilities> getCapabilities();

    geode::Result<RuntimeInfo> getRuntimeInfo();

    geode::Result<bool> isActive();
} // namespace wayago::cbt

#undef MY_MOD_ID
