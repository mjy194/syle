#pragma once
#include "state_binding.h"
#include "debug.h"
#include "gp_event.h"
#include "debug_pf.h"
#include "events.h"
#include "../../hv/cpu_native.h"
namespace syle {
// Borrowed entry-state view. Owns no register/event storage; the bound records
// must outlive this view and remain stable until the vCPU is closed.
class cpu_entry_state final {
public:
    bool bind(const cpu_state_binding& state) noexcept {
        if(!state.native||!state.debug||!state.gp||!state.debug_pf||!state.event)return false;
        if(_binding.native)return _binding.native==state.native&&_binding.debug==state.debug&&
            _binding.gp==state.gp&&_binding.debug_pf==state.debug_pf&&_binding.event==state.event;
        _binding=state;return true;
    }
    bool ready() const noexcept {
        // Standalone software-switch probes have no native or event backend.
        if(!_binding.native)return true;
        const auto& n=*_binding.native;
        return n.enabled&&n.resume<=1&&!_binding.debug->failed&&!_binding.debug->busy&&
            events_valid(*_binding.gp,*_binding.debug_pf,*_binding.event);
    }
    static bool events_valid(const vcpu_gp_event& gp,const vcpu_debug_pf& pf,
                             const struct vcpu_event_commit& event) noexcept {
        if(gp.failed||gp.busy||pf.failed||pf.busy||event.failed||event.busy)return false;
        if(event.vector&&event.vector!=2&&(event.vector<32||event.vector>255))return false;
        return static_cast<unsigned>(gp.pending)+static_cast<unsigned>(pf.pending)+(event.vector!=0)<=1;
    }
private:
    cpu_state_binding _binding{};
};
}
