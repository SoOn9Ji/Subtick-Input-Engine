#pragma once

#include <Geode/Geode.hpp>

#include <atomic>
#include <string>

#include <ClickBetweenTicks.hpp>

namespace wayago::cbt::detail {
    class Runtime final {
      public:
        static Runtime& get();

        void reloadSettings();
        void setNativeTrial(bool native) { m_nativeTrial.store(native); }

        bool isEnabled() const;
        bool isActive() const;
        bool hasConflict() const;
        InputMode mode() const;

        Capabilities capabilities() const;
        RuntimeInfo info() const;

      private:
        std::atomic<bool> m_nativeTrial = false;
        std::atomic<bool> m_enabled = true;
        std::atomic<bool> m_conflict = false;
        std::atomic<InputMode> m_mode = InputMode::ExactSubtick;
    };

    void refreshCurrentLayer();
    std::string findInputConflictId();
} // namespace wayago::cbt::detail
