#pragma once
#include "timeline.hpp"
#include <algorithm>
#include <limits>
#include <vector>

namespace wayago::cbt::detail {
// Keep the old stable priority: unconsumed, pending, then native on ties.
template<class Command,class Convert>
void restoreNative(Timeline const& timeline,std::vector<Command>& native,Convert convert){
    auto scheduled=timeline.unconsumedInputs();
    auto pending=timeline.pendingInputs();
    auto prefix=scheduled.size()+pending.size();
    if(!prefix) return;
    if(prefix<=native.capacity()-native.size()){
        // No allocation in the common case of a reused engine buffer.
        auto count=native.size();
        native.resize(count+prefix);
        std::move_backward(native.begin(),native.begin()+count,native.end());
        auto out=native.begin();
        for(auto const& edge:scheduled) *out++=convert(edge.input);
        for(auto const& edge:pending) *out++=convert(edge);
    }else{
        std::vector<Command> merged;
        merged.reserve(prefix+native.size());
        for(auto const& edge:scheduled) merged.push_back(convert(edge.input));
        for(auto const& edge:pending) merged.push_back(convert(edge));
        merged.insert(merged.end(),native.begin(),native.end());
        native.swap(merged);
    }
    auto earlier=[](auto const& a,auto const& b){
        auto key=[](double t){return t>0 && std::isfinite(t)?t:-std::numeric_limits<double>::infinity();};
        return key(a.m_timestamp)<key(b.m_timestamp);
    };
    if(!std::is_sorted(native.begin(),native.end(),earlier))
        std::stable_sort(native.begin(),native.end(),earlier);
}
}
