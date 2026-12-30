#pragma once
#include <matjson.hpp>
#include <string>
#include <fstream>
#include <filesystem>

namespace uie {
// Reuse only results for byte-identical settings. Never retain a JSON tree.
struct DisplayCache {
    std::string bytes,buffer,mode,flags;
    template<class Decode>
    std::string read(std::filesystem::path const& path,std::string& current,Decode decode){
        current="Unknown";
        std::ifstream file(path,std::ios::binary|std::ios::ate);
        if(!file) return "Unknown";
        std::streamoff size=file.tellg();
        if(size<=0) return "Unknown";
        file.seekg(0);
        bool cacheable=size<=131072;
        if(cacheable){
            buffer.resize(static_cast<size_t>(size));
            if(!file.read(buffer.data(),size) || file.peek()!=std::char_traits<char>::eof() || file.bad())
                return "Unknown";
            if(buffer==bytes){current=flags;return mode;}
        }
        auto parsed=cacheable ? matjson::Value::parse(std::string_view(buffer)) : matjson::Value::parse(file);
        if(!parsed.isOk()) return "Unknown";
        auto value=decode(parsed.unwrap());
        if(cacheable){
            bytes.clear();
            flags=current;
            mode=value;
            bytes.swap(buffer);
        }
        return value;
    }
};
inline std::string savedExtrapolation(matjson::Value const& root) {
    auto name = root["PROFILE"].asString().unwrapOr("");
    if (name.empty()) return "Unknown";
    auto const& active = root["PROFILES"][name];
    auto const& inactive = root["PROFILES_DISABLED"][name];
    if (!active.isArray() || !inactive.isArray()) return "Unknown";
    auto flags = [](matjson::Value const& list) {
        int mask = 0;
        for (auto const& entry : list) {
            if (!entry.isString()) return -1;
            auto key = entry.asString().unwrapOr("");
            if (key == "DISPLAY/HACK_FRAME_EXTRAPOLATION") mask |= 1;
            if (key == "DISPLAY/HACK_FRAME_EXTRAPOLATION_PRO") mask |= 2;
        }
        return mask;
    };
    auto on = flags(active), off = flags(inactive);
    if (on < 0 || off < 0 || (on & off) || (on | off) != 3) return "Unknown";
    if (on == 0) return "Off";
    if (on == 1) return "Classic";
    if (on == 2) return "Pro";
    return "Unknown";
}
}
