#include "runtime_parallel.h"
#include "hv_access.h"
#include "../hv/host/host_mp.h"
#include "../hv/host/host_parallel.h"
#include "../hv/host/host_pool.h"
#include "../../hv/core/firmware_ap.h"
#include "../../hv/core/firmware_vm.h"
#ifdef SYLE_NESTED_VMX
#include "../hv/vmx/nested/vmx_nested_context.h"
#endif
namespace syle::vm_runtime {
bool switch_vmcs(firmware_vm &vm, unsigned cpu_count, uint64_t from, uint64_t to) noexcept {
    const unsigned host_selected = syle::selected_vcpu();
#ifdef SYLE_NESTED_VMX
    if (vm.nested_enabled) {
        if (!vm.nested_current || !vm.nested)
            return false;
        const uint64_t nested_page = vm.nested_current->cpu.page;
        if (nested_page && (from == nested_page || to == nested_page)) {
            const unsigned nested_id = static_cast<unsigned>(vm.nested_current - vm.nested);
            if (host_selected != nested_id || nested_id >= cpu_count)
                return false;
            if (nested_id) {
                if (!vm.aps)
                    return false;
                vm.aps[nested_id - 1].exit_cached = 0;
            }
            return syle::hv_runtime::switch_lane(nested_id, from, to, true);
        }
    }
#endif
    if (!vm.aps)
        return false;
    const bool returning = host_selected != 0u;
    const unsigned id = returning ? host_selected : vm.selected_ap;
    if (!id || id >= cpu_count || vm.aps[id - 1].page != (returning ? from : to))
        return false;
    return syle::hv_runtime::switch_lane(id, from, to, false);
}

void l1_group_run(firmware_vm &vm, unsigned cpu_count, __uint128_t mask, lvs_result *bsp_result,
                  lvs_result (*local_run)(unsigned)) noexcept {
    syle_hmp_job jobs[SYLE_HMP_MAX_LANES]{};
    for (unsigned id = 1; id < cpu_count; ++id)
        if (mask & (static_cast<__uint128_t>(1) << id))
            jobs[id] = syle_hmp_job{.active = true, .valid_exit = false, .vcpu = id, .tag = 1, .result = LVS_BAD_STATE};
    jobs[0].active = bsp_result != nullptr;
    if (!syle_hmp_native_group(jobs, cpu_count, local_run, syle_vm_host_safe))
        syle_vm_host_fatal();
    __uint128_t entered = 1;
    for (unsigned id = 1; id < cpu_count; ++id)
        if (jobs[id].valid_exit)
            entered |= static_cast<__uint128_t>(1) << id;
    if (bsp_result)
        *bsp_result = jobs[0].result;
    if (jobs[0].valid_exit)
        syle_rp_fixed_overlap(&vm.bsp.native, vm.aps, cpu_count, entered, false);
}
}  // namespace syle::vm_runtime

extern "C" {
#include "../../include/syle/host_log.h"
}
#ifdef SYLE_RUNTIME_SMP
extern "C" {
bool syle_ap_resume_suspended(unsigned, bool *);
void syle_ap_trace_group_slot(unsigned, bool, bool, uint64_t);
bool syle_ap_reference_sample(uint64_t *);
bool syle_ap_prime_lane(unsigned, unsigned, unsigned *);
lvs_result syle_ap_enter_group_bsp();
bool syle_ap_enter_lane_zero(unsigned, lvs_result *);
bool syle_ap_settle_lane(unsigned, lvs_result, unsigned);
bool syle_ap_publish_lane(unsigned);
}
#endif

namespace syle::vm_runtime {
#ifdef SYLE_RUNTIME_SMP
namespace {
struct ap_group {
    firmware_vm &vm;
    unsigned physical_count, guest_count;

    uint64_t reference() const noexcept { return vm.bsp.firmware_apic.reference; }
    firmware_ap_cpu &ap(unsigned id) const noexcept { return vm.aps[id - 1]; }

    bool discard_backoff(unsigned id) const noexcept {
#ifdef SYLE_NESTED_VMX
        if (vm.nested_enabled && vm.nested && id < guest_count && vm.nested[id].pause_backoff) {
            --vm.nested[id].pause_backoff;
            return true;
        }
#else
        (void)id;
#endif
        return false;
    }

    bool is_suspended(unsigned id) const noexcept {
#ifdef SYLE_NESTED_VMX
        return vm.nested_enabled && vm.nested && id < guest_count && vm.nested[id].entry.suspended;
#else
        (void)id;
        return false;
#endif
    }

    bool pick(unsigned owner, unsigned &selected) const noexcept {
        const unsigned first = owner ? owner : physical_count;
        selected = 0;
        if (first >= guest_count)
            return true;
        const unsigned count = 1 + (guest_count - 1 - first) / physical_count;
        unsigned cursor = vm.smp.host_cursor[owner];
        if (cursor >= count)
            return false;
        for (unsigned scanned = 0; scanned < count; ++scanned) {
            const unsigned id = first + cursor * physical_count;
            if (++cursor == count)
                cursor = 0;
            auto &cpu = ap(id);
            if (discard_backoff(id) || cpu.pause_until > reference())
                continue;
            if (!cpu.initialized && !cpu.runnable && cpu.halt_if) {
                uint8_t vector;
                if (!syle_vm_poll_lapic(id))
                    return false;
                cpu.runnable = guest_apic_select(&cpu.execution.lapic, &vector);
            }
            if (!cpu.runnable)
                continue;
            selected = id;
            vm.smp.host_cursor[owner] = cursor;
            break;
        }
        return true;
    }

    bool run(const unsigned (&ids)[SYLE_RP_MAX_OWNERS], lvs_result *bsp_outcome) const noexcept {
        unsigned vectors[SYLE_RP_MAX_OWNERS]{};
        syle_hmp_job jobs[SYLE_RP_MAX_OWNERS]{};
        static_assert(unsigned(SYLE_RP_MAX_OWNERS) <= unsigned(SYLE_HMP_MAX_LANES));
        for (unsigned lane = 0; lane < physical_count; ++lane) {
            if (!ids[lane])
                continue;
            if (!syle_ap_prime_lane(lane, ids[lane], &vectors[lane]))
                return false;
            jobs[lane].active = true;
            jobs[lane].vcpu = ids[lane];
            jobs[lane].tag = vectors[lane];
        }
        if (bsp_outcome) {
            jobs[0].active = true;
            jobs[0].vcpu = 0;
        }
        struct batch { bool bsp, remote_failed{}; } context{bsp_outcome != nullptr};
        const syle_hmp_group_ops physical{
            .ctx = &context,
            .submit = [](void *, unsigned lane, unsigned id, unsigned vector) {
                syle_hmp_submit_entry(lane, id, vector ? 1 : 2);
            },
            .local = [](void *raw, unsigned id, lvs_result *out, bool *) {
                if (!static_cast<const batch *>(raw)->bsp)
                    return syle_ap_enter_lane_zero(id, out);
                *out = syle_ap_enter_group_bsp();
                return true;
            },
            .join = [](void *raw, unsigned lane, lvs_result *out, bool *valid) {
                if (syle_hmp_wait_entry(lane, out, valid))
                    return true;
                static_cast<batch *>(raw)->remote_failed = true;
                return false;
            },
            .safe = [](void *) {
                if (syle_vm_host_safe())
                    return true;
                syle_vm_host_fatal();
                return false;
            },
        };
        if (!hv_runtime::run_group(jobs, physical_count, physical)) {
            if (context.remote_failed)
                syle_vm_host_fatal();
            return false;
        }
        if (bsp_outcome)
            *bsp_outcome = jobs[0].result;
        for (unsigned lane = 0; lane < physical_count; ++lane)
            if (ids[lane] && !syle_ap_settle_lane(ids[lane], jobs[lane].result, vectors[lane]))
                return false;
        record_runtime_overlap(vm.bsp.native, vm.aps, physical_count, ids, bsp_outcome && *bsp_outcome == LVS_EXIT);
        for (unsigned lane = 0; lane < physical_count; ++lane)
            if (ids[lane] && !syle_ap_publish_lane(ids[lane]))
                return false;
        vm.selected_ap = 1;
        return true;
    }
};
}
#endif

void record_runtime_overlap(const lvn_context &bsp, const firmware_ap_cpu *aps, unsigned count,
                            const unsigned *ids, bool bsp_exited) noexcept {
 const lvn_context *spans[SYLE_RP_MAX_OWNERS]{};
 if (bsp_exited && bsp.entry_status == 1) spans[0] = &bsp;
 for (unsigned lane = 0; lane < count; ++lane)
  if (ids[lane] && aps[ids[lane] - 1].execution.native.entry_status == 1)
   spans[lane] = &aps[ids[lane] - 1].execution.native;
 uint64_t begin = 0, end = UINT64_MAX, unc = 0; unsigned participating = 0;
 for (unsigned o = 0; o < count; o++) {
  if (!spans[o]) continue;
  ++participating; const uint64_t skew = o ? syle::hv_runtime::lane_uncertainty(o) : 0;
  if (skew > unc) unc = skew;
  if (spans[o]->entry_tsc > begin) begin = spans[o]->entry_tsc;
  if (spans[o]->exit_tsc < end) end = spans[o]->exit_tsc;
  for (unsigned p = 0; p < o; p++) {
   if (!spans[p]) continue;
   const uint64_t other = p ? syle::hv_runtime::lane_uncertainty(p) : 0;
   if (skew != UINT64_MAX && other < UINT64_MAX - skew &&
       syle::hv_runtime::hp_overlap_ticks(spans[p]->entry_tsc, spans[p]->exit_tsc, spans[o]->entry_tsc, spans[o]->exit_tsc, skew + other))
    syle::hv_runtime::record_lane_overlap(o, 0, false);
  }
 }
 if (participating == count && end > begin && end - begin > 8192u && (end - begin - 8192u) / 2u > unc)
  syle::hv_runtime::record_group_overlap(false);
}
#ifdef SYLE_RUNTIME_SMP
bool run_ap_group(firmware_vm &vm, unsigned physical_count, unsigned guest_count, bool trace_latency,
                  lvs_result *bsp_outcome) noexcept {
    if (!physical_count || physical_count > SYLE_RP_MAX_OWNERS ||
        guest_count > SYLE_GUEST_MAX_VCPUS || !vm.aps)
        return false;
    const ap_group group{vm, physical_count, guest_count};
    unsigned ids[SYLE_RP_MAX_OWNERS]{}, entered[SYLE_RP_MAX_OWNERS]{};
    const unsigned first = bsp_outcome ? 1 : 0;
    if (!bsp_outcome && !syle_vm_clock_sync())
        return false;
    for (unsigned lane = first; lane < physical_count; ++lane) {
        if (!group.pick(lane, ids[lane]))
            return false;
        if (!ids[lane])
            continue;
        bool keep = true;
        if (!syle_ap_resume_suspended(ids[lane], &keep))
            return false;
        if (!keep) {
            ids[lane] = 0;
            continue;
        }
        if (trace_latency) {
            syle_ap_trace_group_slot(ids[lane], true, false, group.reference());
            entered[lane] = ids[lane];
        }
    }
    const uint64_t start = group.reference(), window = guest_count > 32 ? 3500 : 1500;
    const unsigned budget = guest_count > 32 ? 16 : 4;
    for (unsigned i = 0; i < budget; ++i) {
        unsigned pending = 0;
        for (unsigned lane = first; lane < physical_count; ++lane)
            pending |= ids[lane];
        if (!pending && !bsp_outcome)
            break;
        if (!group.run(ids, bsp_outcome))
            return false;
        if (bsp_outcome)
            break;
        if (!syle_vm_clock_sync())
            return false;
        if (group.reference() - start >= window)
            break;
        for (unsigned lane = first; lane < physical_count; ++lane) {
            const unsigned id = ids[lane];
            if (!id)
                continue;
            const auto &ap = group.ap(id);
            if (group.is_suspended(id) || !ap.runnable || ap.last_reason == 40 || ap.last_reason == 52)
                ids[lane] = 0;
        }
    }
    if (trace_latency) {
        uint64_t tsc{};
        if (!syle_ap_reference_sample(&tsc))
            return false;
        for (unsigned lane = first; lane < physical_count; ++lane)
            if (const auto id = entered[lane])
                syle_ap_trace_group_slot(id, false, group.ap(id).runnable, tsc);
    }
    return true;
}
#endif
}
extern "C" {
void syle_rp_fixed_overlap(const lvn_context *bsp, const firmware_ap_cpu *aps, unsigned count,
                           __uint128_t entered, bool nested) {
 if (!bsp || !aps || !count || count > SYLE_RP_MAX_OWNERS) return;
 uint64_t begin = bsp->entry_tsc, end = bsp->exit_tsc, uncertainty = 0;
 for (unsigned lane = 1; lane < count; ++lane) {
  if (!(entered & (static_cast<__uint128_t>(1) << lane))) continue;
  const auto &ap = aps[lane - 1].execution.native;
  const auto skew = syle::hv_runtime::lane_uncertainty(lane);
  const auto ticks = syle::hv_runtime::hp_overlap_ticks(bsp->entry_tsc, bsp->exit_tsc, ap.entry_tsc, ap.exit_tsc, skew);
  if (ticks) syle::hv_runtime::record_lane_overlap(lane, ticks, nested);
  if (ap.entry_tsc > begin) begin = ap.entry_tsc;
  if (ap.exit_tsc < end) end = ap.exit_tsc;
  if (skew > uncertainty) uncertainty = skew;
 }
 if (entered == (~static_cast<__uint128_t>(0) >> (128 - count)) && end > begin &&
     end - begin > 8192u && (end - begin - 8192u) / 2u > uncertainty)
  syle::hv_runtime::record_group_overlap(nested);
}
bool syle_rp_release_vcpus(firmware_ap_cpu *aps, unsigned count) {
 if (count <= 1) return true;
 if (!aps || count > SYLE_RP_MAX_OWNERS) return false;
 for (unsigned id = 1; id < count; ++id) {
  auto &ap = aps[id - 1];
  if (!ap.page) continue;
  unsigned owner;
  if (!syle_hmp_release_page(id, &ap.page, &owner)) return false;
  log_text("FMG.HOST_VCPU id="); log_hex(id);
  log_text(" owner="); log_hex(owner);
  log_text(" entries="); log_hex(ap.entries); log_text("\n");
 }
 return true;
}
#ifdef SYLE_RUNTIME_SMP
bool syle_vm_run_ap_group(firmware_vm *vm, unsigned physical_count, unsigned guest_count, bool trace_latency,
                         lvs_result *bsp_outcome) {
    return vm && syle::vm_runtime::run_ap_group(*vm, physical_count, guest_count, trace_latency, bsp_outcome);
}
#endif
bool syle_rp_switch_vm(firmware_vm *vm, unsigned cpu_count, uint64_t from, uint64_t to) {
    return vm && syle::vm_runtime::switch_vmcs(*vm, cpu_count, from, to);
}

void syle_rp_l1_group_run(firmware_vm *vm, unsigned cpu_count, __uint128_t mask,
                          lvs_result *bsp_result, lvs_result (*local_run)(unsigned)) {
    if (!vm) {
        syle_vm_host_fatal();
        return;
    }
    syle::vm_runtime::l1_group_run(*vm, cpu_count, mask, bsp_result, local_run);
}
}
