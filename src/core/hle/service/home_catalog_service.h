// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "common/home_catalog.h"
#include "core/core.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/ipc_helpers.h"
#include "core/hle/kernel/process.h"
#include "core/hle/service/service.h"

namespace Service {
class HomeCatalogService final : public ServiceFramework<HomeCatalogService> {
public:
    HomeCatalogService() : ServiceFramework("ds:bank",1) {
        const FunctionInfo functions[]={{1,&HomeCatalogService::Status,"Status"},
            {2,&HomeCatalogService::Entry,"Entry"},{3,&HomeCatalogService::Select,"Select"}};
        RegisterHandlers(functions);
    }
private:
    void Status(Kernel::HLERequestContext& ctx) {
        const auto state=HomeCatalog::Snapshot();
        IPC::RequestBuilder reply(ctx,4,0);
        reply.Push(ResultSuccess);
        reply.Push<u32>(static_cast<u32>(state.counts.size()));
        reply.Push(state.active);
        reply.Push<u32>(1);
    }
    void Entry(Kernel::HLERequestContext& ctx) {
        IPC::RequestParser request(ctx);
        const auto index=request.Pop<u32>();
        const auto state=HomeCatalog::Snapshot();
        IPC::RequestBuilder reply(ctx,2,0);
        reply.Push<u32>(index<state.counts.size()?0:0xffffffff);
        reply.Push<u32>(index<state.counts.size()?state.counts[index]:0);
    }
    void Select(Kernel::HLERequestContext& ctx) {
        IPC::RequestParser request(ctx);
        const auto index=request.Pop<u32>();
        const auto caller=ctx.ClientThread()->owner_process.lock()->codeset->program_id;
        const auto processes=Core::System::GetInstance().Kernel().GetProcessList();
        const bool game_open=std::ranges::any_of(processes,[](const auto& process){
            return process->status==Kernel::ProcessStatus::Running && process->codeset &&
                HomeCatalog::IsGame(process->codeset->program_id) &&
                process->codeset->program_id!=HomeCatalog::SelectorId;
        });
        const bool accepted=!game_open && HomeCatalog::Request(index,caller);
        LOG_INFO(Service,"HOME catalogs: native selector requested bank {}, accepted={}",index+1,accepted);
        IPC::RequestBuilder reply(ctx,1,0);
        reply.Push<u32>(accepted?0:0xffffffff);
    }
    SERVICE_SERIALIZATION_SIMPLE
};
}
BOOST_CLASS_EXPORT_KEY(Service::HomeCatalogService)
