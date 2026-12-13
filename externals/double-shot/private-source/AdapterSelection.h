// SPDX-License-Identifier: MIT
#pragma once
#include <cwctype>
#include <optional>
#include <string_view>
namespace doubleshot::device {
inline bool SameNativeIdentity(std::wstring_view a,std::wstring_view b){
    if(a.size()!=b.size())return false;
    for(unsigned i=0;i<a.size();++i)if(std::towupper(a[i])!=std::towupper(b[i]))return false;
    return true;
}
// Candidates have already been filtered to ESP native USB by NativePorts().
// A USB-port/driver identity change must not strand the sole detected adapter.
// With multiple candidates, retain the remembered match or require selection.
template<class Ports> std::optional<unsigned> SelectNativeAdapter(const Ports& ports,std::wstring_view saved){
    for(unsigned i=0;i<ports.size();++i)if(!saved.empty()&&SameNativeIdentity(ports[i].identity,saved))return i;
    if(ports.size()==1)return 0;
    return {};
}
}
