#include "timeline.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace wayago::cbt::detail {
    namespace {
        // Exact binary64 predecessor of 1, equivalent to nextafter(1.,0.).
        constexpr double lastFraction=0x1.fffffffffffffp-1;
        double sortableTimestamp(InputRecord const& input) {
            if (!std::isfinite(input.timestamp) || input.timestamp <= 0.0) {
                return -std::numeric_limits<double>::infinity();
            }
            return input.timestamp;
        }
        bool earlier(InputRecord const& left, InputRecord const& right) {
            double a = sortableTimestamp(left), b = sortableTimestamp(right);
            return a == b ? left.sequence < right.sequence : a < b;
        }
    } // namespace

    bool Timeline::enqueue(InputRecord input) {
        if (!std::isfinite(input.timestamp) || m_pendingCount == m_pending.size()) {
            return false;
        }

        if (input.sequence == 0) {
            input.sequence = m_nextSequence++;
        }

        // Keep the live range contiguous. Reclaim the prefix only on refill.
        if(m_head+m_pendingCount==m_pending.size()){
            std::move(m_pending.begin()+m_head,m_pending.end(),m_pending.begin());
            m_head=0;
        }
        if (m_pendingCount && earlier(input, m_pending[m_head+m_pendingCount - 1])) m_needsSort = true;
        m_pending[m_head+m_pendingCount++] = input;
        m_highWatermark = std::max(m_highWatermark, m_pendingCount);
        return true;
    }

    bool Timeline::beginFrame(double tickStart, double tickDuration, double inputHorizon,
                              std::uint32_t physicsSteps) {
        if (!std::isfinite(tickStart) || !std::isfinite(tickDuration) ||
            !std::isfinite(inputHorizon) || tickDuration <= 0.0 || physicsSteps == 0 ||
            unconsumedCount() != 0) {
            return false;
        }

        clearFrame();

        auto const frameEnd = tickStart + tickDuration * static_cast<double>(physicsSteps);
        if (!std::isfinite(frameEnd) || frameEnd <= tickStart) {
            return false;
        }

        if (m_pendingCount == 0) {
            m_physicsSteps = physicsSteps;
            return true;
        }

        if (m_needsSort) {
            std::sort(m_pending.begin()+m_head, m_pending.begin()+m_head+m_pendingCount, earlier);
            m_needsSort = false;
        }

        auto const schedulableEnd = std::min(frameEnd, inputHorizon);
        if (sortableTimestamp(m_pending[m_head]) >= schedulableEnd) {
            m_physicsSteps = physicsSteps;
            return true;
        }
        // Normal gameplay: one eligible edge and one physics step. The tests
        // above already excluded future stamps and sorted the queue.
        if (m_pendingCount == 1 && physicsSteps == 1) {
            auto const& edge = m_pending[m_head];
            double fraction = 0;
            if (edge.timestamp > 0) {
                if (edge.timestamp < tickStart) ++m_lastFrameLateInputCount;
                else fraction = std::min((edge.timestamp - tickStart) / tickDuration,
                                         lastFraction);
            }
            m_scheduled[0] = {edge, 0, fraction};
            m_head=m_pendingCount = 0;
            m_scheduledCount = m_physicsSteps = 1;
            return true;
        }
        // One native tick with a burst. Sorted timestamps make the eligible
        // edges a prefix. Preserve the same division and strict horizon as
        // the single-edge case. Leave later events in place across catch-up ticks.
        if (physicsSteps == 1) {
            while (m_scheduledCount < m_pendingCount) {
                auto const& edge=m_pending[m_head+m_scheduledCount];
                if (edge.timestamp>0 && edge.timestamp>=schedulableEnd) break;
                double fraction=0;
                if (edge.timestamp>0) {
                    if (edge.timestamp<tickStart) ++m_lastFrameLateInputCount;
                    else fraction=std::min((edge.timestamp-tickStart)/tickDuration,
                                           lastFraction);
                }
                m_scheduled[m_scheduledCount++]={edge,0,fraction};
            }
            m_pendingCount-=m_scheduledCount;
            m_head=m_pendingCount ? m_head+m_scheduledCount : 0;
            m_physicsSteps=1;
            return true;
        }
        std::size_t futureCount = 0;

        for (std::size_t index = 0; index < m_pendingCount; ++index) {
            auto const& input = m_pending[m_head+index];
            auto const timestamp = sortableTimestamp(input);

            if (std::isfinite(timestamp) && timestamp >= schedulableEnd) {
                m_pending[futureCount++] = input;
                continue;
            }

            double scaled = 0.0;
            if (std::isfinite(timestamp)) {
                if (timestamp < tickStart) {
                    ++m_lastFrameLateInputCount;
                } else {
                    scaled = (timestamp - tickStart) / tickDuration;
                }
            }

            std::uint32_t physicsStep = 0;
            double fraction = 0.0;

            if (scaled >= static_cast<double>(physicsSteps)) {
                physicsStep = physicsSteps - 1;
                fraction = lastFraction;
            } else {
                physicsStep = static_cast<std::uint32_t>(scaled);
                fraction = scaled - static_cast<double>(physicsStep);
            }

            m_scheduled[m_scheduledCount++] = {
                .input = input,
                .physicsStep = physicsStep,
                .fraction = fraction,
            };
        }

        m_pendingCount = futureCount;
        m_head=0;
        m_physicsSteps = physicsSteps;
        return true;
    }

    std::span<ScheduledInput const> Timeline::peekStep() const {
        if (m_nextPhysicsStep >= m_physicsSteps) {
            return {};
        }

        if (m_physicsSteps == 1) return std::span(m_scheduled).first(m_scheduledCount);
        auto begin = m_scheduleCursor;
        while (begin < m_scheduledCount && m_scheduled[begin].physicsStep < m_nextPhysicsStep) {
            ++begin;
        }

        auto end = begin;
        while (end < m_scheduledCount && m_scheduled[end].physicsStep == m_nextPhysicsStep) {
            ++end;
        }

        return std::span(m_scheduled).subspan(begin, end - begin);
    }

    bool Timeline::commitStep() {
        if (m_nextPhysicsStep >= m_physicsSteps) {
            return false;
        }

        if (m_physicsSteps == 1) {
            m_scheduleCursor = m_scheduledCount;
            ++m_nextPhysicsStep;
            return true;
        }
        while (m_scheduleCursor < m_scheduledCount &&
               m_scheduled[m_scheduleCursor].physicsStep <= m_nextPhysicsStep) {
            ++m_scheduleCursor;
        }
        ++m_nextPhysicsStep;
        return true;
    }

    std::span<ScheduledInput const> Timeline::nextStep() {
        auto const step = peekStep();
        commitStep();
        return step;
    }

    std::span<ScheduledInput const> Timeline::unconsumedInputs() const {
        return std::span(m_scheduled)
            .subspan(m_scheduleCursor, m_scheduledCount - m_scheduleCursor);
    }

    void Timeline::reset() {
        m_needsSort = false;
        m_head=0;
        m_pendingCount = 0;
        m_highWatermark = 0;
        // Keep generated IDs unique across attempts. A stale OpenSlice must
        // never consume an identical edge queued after reset.
        clearFrame();
    }

} // namespace wayago::cbt::detail
