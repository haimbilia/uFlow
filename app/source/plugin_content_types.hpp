#pragma once
#include "library.hpp"
#include <algorithm>
#include <mutex>

namespace PluginContentTypes {
// The scanner takes a snapshot. Package changes on the UI thread never change
// the definitions underneath an active scan.
inline std::mutex mutex;
inline std::vector<LibraryDefinition> registered;
inline bool Owned(const std::string &id) { return id.starts_with("plugin."); }
inline void Replace(std::vector<LibraryDefinition> types) {
    std::lock_guard lock(mutex);
    registered=std::move(types);
}
inline void Merge(std::vector<LibraryDefinition> &types) {
    std::lock_guard lock(mutex);
    const auto contains=[](const auto &list,const std::string &id){
        return std::any_of(list.begin(),list.end(),[&](const auto &v){return v.id==id;});
    };
    std::erase_if(types,[&](const auto &v){return Owned(v.id) && !contains(registered,v.id);});
    int order=0;
    for(const auto &v:types)order=std::max(order,v.order+1);
    for(auto v:registered)if(!contains(types,v.id)){v.order=order++;types.push_back(std::move(v));}
}
}
