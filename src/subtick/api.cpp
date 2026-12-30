#include <ClickBetweenTicks.hpp>

#include "runtime.hpp"

namespace wayago::cbt {
    geode::Result<Capabilities> getCapabilities() {
        return geode::Ok(detail::Runtime::get().capabilities());
    }

    geode::Result<RuntimeInfo> getRuntimeInfo() {
        return geode::Ok(detail::Runtime::get().info());
    }

    geode::Result<bool> isActive() {
        return geode::Ok(detail::Runtime::get().isActive());
    }
} // namespace wayago::cbt
