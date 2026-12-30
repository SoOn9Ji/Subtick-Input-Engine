#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <cmath>

namespace wayago::cbt::detail {
    inline constexpr std::size_t MAX_BUFFERED_INPUTS = 2048;

    struct InputRecord {
        std::int32_t button = 0;
        std::int32_t originalStep = 0;
        bool push = false;
        bool player2 = false;
        double timestamp = 0.0;
        std::uint64_t sequence = 0;
    };

    // Non-owning preview of the native queue. No sequence IDs or phase until commit.
    struct RestartBatch {
        std::array<InputRecord,3> records{};
        unsigned count=0;
        double seen=0;
        template<class Queue>
        void stage(Queue const& q,double now){
            count=0;
            if(!(now>0) || !std::isfinite(now) || q.empty() || q.size()>records.size()) return;
            for(auto const& c:q){
                if(c.m_isPlayer2 || static_cast<int>(c.m_button)!=1 ||
                   !(c.m_timestamp>0 && c.m_timestamp<=now)){count=0;return;}
                records[count++]={1,c.m_step,c.m_isPush,false,c.m_timestamp};
            }
            seen=now;
        }
        template<class Queue>
        unsigned take(Queue const& q){
            auto n=count;
            count=0;
            if(q.size()!=n) return 0;
            for(unsigned i=0;i<n;++i){
                auto const& c=q[i];
                auto const& r=records[i];
                if(c.m_timestamp!=r.timestamp || c.m_isPush!=r.push || c.m_isPlayer2 ||
                   static_cast<int>(c.m_button)!=r.button || c.m_step!=r.originalStep) return 0;
            }
            return n;
        }
    };

    // One explicitly untimed P1 edge. Consume once before entering downstream hooks.
    struct UntimedCallback {
        inline static thread_local UntimedCallback* active=nullptr;
        UntimedCallback* previous=active;
        void const* layer;
        bool down;
        UntimedCallback(void const* owner,bool push):layer(owner),down(push){active=this;}
        ~UntimedCallback(){active=previous;}
        static bool take(void const* owner,bool push){
            if(!active || active->layer!=owner || active->down!=push) return false;
            active->layer=nullptr;
            return true;
        }
    };

    struct ScheduledInput {
        InputRecord input;
        std::uint32_t physicsStep = 0;
        double fraction = 0.0;
    };

    class Timeline final {
      public:
        bool enqueue(InputRecord input);
        bool matches(std::size_t index,InputRecord const& edge) const {
            if(index>=m_pendingCount || unconsumedCount()) return false;
            auto const& e=m_pending[m_head+index];
            return e.sequence==edge.sequence && e.timestamp==edge.timestamp &&
                   e.button==edge.button && e.push==edge.push && e.player2==edge.player2;
        }
        // Keep the second command owned by the timeline across callbacks.
        bool consumePairHead(InputRecord const& first,InputRecord const& second) {
            if(m_pendingCount!=2 || !matches(0,first) || !matches(1,second) ||
               !(first.timestamp<second.timestamp)) return false;
            ++m_head;
            m_pendingCount=1;
            m_needsSort=false;
            return true;
        }
        bool consumeIsolated(InputRecord const& edge) {
            if(m_pendingCount!=1 || !matches(0,edge)) return false;
            m_head=m_pendingCount=0;
            m_needsSort=false;
            return true;
        }
        bool beginFrame(double tickStart, double tickDuration, double inputHorizon,
                        std::uint32_t physicsSteps);

        std::span<ScheduledInput const> peekStep() const;
        bool commitStep();
        std::span<ScheduledInput const> nextStep();
        std::span<InputRecord const> pendingInputs() const {
            return std::span(m_pending).subspan(m_head,m_pendingCount);
        }
        std::span<ScheduledInput const> unconsumedInputs() const;

        void clearFrame() {
            m_scheduledCount = 0;
            m_scheduleCursor = 0;
            m_lastFrameLateInputCount = 0;
            m_physicsSteps = 0;
            m_nextPhysicsStep = 0;
        }
        void reset();

        std::size_t pendingCount() const {
            return m_pendingCount;
        }
        std::size_t scheduledCount() const {
            return m_scheduledCount;
        }
        std::size_t unconsumedCount() const {
            return m_scheduledCount - m_scheduleCursor;
        }
        std::size_t availableCapacity() const {
            return m_pending.size() - m_pendingCount;
        }
        std::size_t highWatermark() const {
            return m_highWatermark;
        }
        std::size_t lastFrameLateInputCount() const {
            return m_lastFrameLateInputCount;
        }
        std::uint32_t physicsStepCount() const {
            return m_physicsSteps;
        }

      private:
        std::array<InputRecord, MAX_BUFFERED_INPUTS> m_pending{};
        std::array<ScheduledInput, MAX_BUFFERED_INPUTS> m_scheduled{};
        std::size_t m_pendingCount = 0;
        std::size_t m_head = 0;
        bool m_needsSort = false;
        std::size_t m_scheduledCount = 0;
        std::size_t m_scheduleCursor = 0;
        std::size_t m_highWatermark = 0;
        std::size_t m_lastFrameLateInputCount = 0;
        std::uint32_t m_physicsSteps = 0;
        std::uint32_t m_nextPhysicsStep = 0;
        std::uint64_t m_nextSequence = 1;
    };
} // namespace wayago::cbt::detail
