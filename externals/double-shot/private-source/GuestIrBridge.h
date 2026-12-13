// SPDX-License-Identifier: MIT
#pragma once
#include "LinkIr.h"
#include <string_view>
namespace gamepad::guest_ir {
inline bool Export(bool physical,std::string_view module,std::string_view name){
    if(!physical)return false;if(module.ends_with(".rpl"))module.remove_suffix(4);
    if(module=="nsysccr")return name=="CCRCDCPerIrdaControl";
    if(module=="vpad")return name=="VPADGetTVMenuStatus";
    return module=="vpadbase"&&(name=="VPADBASEInit"||name=="VPADBASEShutdown"||name=="VPADBASEIsInit"||name=="VPADBASEGetIRCStatus"||name=="VPADBASEClearIRCEvent");
}
// The DRC fills session/CRC. Native callers may reuse their entire scratch
// buffer; normalize only those fields and unused tail, retaining actual data.
inline bool Normalize(std::span<const std::uint8_t> input,std::array<std::uint8_t,520>& out,unsigned& n){
    if(input.empty()||input.size()>out.size())return false;out.fill(0);n=unsigned(input.size());std::copy(input.begin(),input.end(),out.begin());
    // Stock commands use a shared520-byte scratch buffer. Only send carries
    // variable payload; connect has8 meaningful bytes and receive/close1.
    if(out[0]==0){if(n!=8&&n!=520)return false;n=8;std::fill(out.begin()+8,out.end(),0);}
    else if(out[0]==2||out[0]==3){if(n!=1&&n!=520)return false;n=1;std::fill(out.begin()+1,out.end(),0);}
    if(out[0]==1){if(n<7)return false;const auto bytes=doubleshot::ir_transport::Be16(out.data()+1);
        if(bytes<4||bytes>517||(n!=3+bytes&&n!=520)||3+bytes>n||out[3]!=0xa5)return false;
        out[4]=0;out[2+bytes]=0;std::fill(out.begin()+3+bytes,out.end(),0);
    }
    return doubleshot::ir_transport::Request(out.data(),n);
}
template<class Yield>int Exchange(link_ir::Mailbox& box,unsigned destination,std::span<const std::uint8_t> request,std::span<std::uint8_t> response,Yield&& yield){
    if(destination!=2||response.empty()||response.size()>520)return -2;
    std::array<std::uint8_t,520> command{};unsigned n{};if(!Normalize(request,command,n))return -2;
    std::uint32_t id{};const auto error=box.Begin(std::span(command).first(n),id,link_ir::Now());
    if(error)return error==link_ir::NotReady?-3:error==link_ir::Busy?-4:-2;
    link_ir::Result result{};
    while(!box.TakeResult(id,result,link_ir::Now()))yield();
    if(result.error)return result.error==link_ir::Timeout?-5:-3;
    if(result.bytes>response.size())return -2;
    std::fill(response.begin(),response.end(),0);std::copy_n(result.data.begin(),result.bytes,response.begin());return 0;
}
}
