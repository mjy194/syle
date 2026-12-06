#include "runtime_parallel.hpp"
#include "../hv/host_mp.hpp"
#include "../hv/host_parallel.hpp"
#include "../../hv/core/firmware_ap.h"
extern "C" {
#include "../../include/syle/host_log.h"
}
namespace syle::vm_runtime {
namespace {
bool pick_vcpu(const syle_rp_group_ops &ops, unsigned owner, unsigned &selected) noexcept {
 const unsigned first = owner ? owner : ops.host_cpus; selected = 0;
 if (first >= ops.guest_vcpus) return true;
 const unsigned count = 1u + (ops.guest_vcpus - 1u - first) / ops.host_cpus;
 unsigned cursor = ops.host_cursors[owner];
 if (cursor >= count) return false;
 for (unsigned scanned = 0; scanned < count; scanned++) {
  const unsigned id = first + cursor * ops.host_cpus;
  if (++cursor == count) cursor = 0;
  bool runnable = false;
  if (!ops.check_candidate(ops.ctx, id, &runnable)) return false;
  if (runnable) { selected = id; ops.host_cursors[owner] = cursor; return true; }
 }
 return true;
}
bool run_round(const syle_rp_group_ops &ops, const unsigned ids[SYLE_RP_MAX_OWNERS], lvs_result *bsp_outcome) noexcept {
 unsigned vectors[SYLE_RP_MAX_OWNERS]{};
 syle_hmp_job jobs[SYLE_RP_MAX_OWNERS]{};
 static_assert(unsigned(SYLE_RP_MAX_OWNERS) <= unsigned(SYLE_HMP_MAX_LANES));
 for (unsigned o = 0; o < ops.host_cpus; o++) {
  if (!ids[o]) continue;
  if (!ops.prepare_ap(ops.ctx, o, ids[o], &vectors[o])) return false;
  jobs[o].active = true; jobs[o].vcpu = ids[o]; jobs[o].tag = vectors[o];
 }
 if (bsp_outcome) { jobs[0].active = true; jobs[0].vcpu = 0; }
 struct batch { const syle_rp_group_ops &ops; bool bsp, remote_failed{}; } context{ops, bsp_outcome != nullptr};
 const syle_hmp_group_ops physical{
  .ctx = &context,
  .submit = [](void *, unsigned owner, unsigned id, unsigned vector) { syle_hmp_submit_entry(owner, id, vector ? 1 : 2); },
  .local = [](void *raw, unsigned id, lvs_result *out, bool *) {
   const auto &c = *static_cast<batch *>(raw);
   if (!c.bsp) return c.ops.run_local_ap(c.ops.ctx, id, out);
   *out = c.ops.run_bsp(c.ops.ctx);
   return true;
  },
  .join = [](void *raw, unsigned owner, lvs_result *out, bool *valid) {
   if (syle_hmp_wait_entry(owner, out, valid))
    return true;
   static_cast<batch *>(raw)->remote_failed = true;
   return false;
  },
  .safe = [](void *raw) {
   const auto &r = static_cast<batch *>(raw)->ops;
   if (r.host_safe()) return true;
   r.fatal();
   return false;
  },
 };
 if (!syle::hv_runtime::run_group(jobs, ops.host_cpus, physical)) {
  if (context.remote_failed) ops.fatal();
  return false;
 }
 if (bsp_outcome) *bsp_outcome = jobs[0].result;
 for (unsigned o = 0; o < ops.host_cpus; o++)
  if (ids[o] && !ops.collect_ap_exit(ops.ctx, ids[o], jobs[o].result, vectors[o])) return false;
 record_runtime_overlap(*ops.bsp, ops.aps, ops.host_cpus, ids, bsp_outcome && *bsp_outcome == LVS_EXIT);
 for (unsigned o = 0; o < ops.host_cpus; o++) if (ids[o] && !ops.dispatch_ap_burst(ops.ctx, ids[o])) return false;
 *ops.selected_ap = 1; return true;
}
}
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
bool rp_runtime_group(const syle_rp_group_ops &ops, lvs_result *bsp_outcome) noexcept {
 if (!ops.host_cpus || ops.host_cpus > SYLE_RP_MAX_OWNERS ||
     (ops.latency_slot && (!ops.sample_tsc || !ops.is_runnable)) || !ops.host_cursors || !ops.clock_sync || !ops.reference ||
     !ops.check_candidate || !ops.prepare_ap || !ops.run_bsp || !ops.run_local_ap ||
     !ops.host_safe || !ops.fatal || !ops.collect_ap_exit || !ops.bsp || !ops.aps ||
     !ops.dispatch_ap_burst || !ops.selected_ap || !ops.should_drop_ap) return false;
 unsigned ids[SYLE_RP_MAX_OWNERS]{}; const unsigned first = bsp_outcome ? 1u : 0u;
 if (!bsp_outcome && !ops.clock_sync()) return false;
 for (unsigned o = first; o < ops.host_cpus; o++) {
  if (!pick_vcpu(ops, o, ids[o])) return false;
  if (ids[o] && ops.step_nested_suspended) { bool keep = true; if (!ops.step_nested_suspended(ops.ctx, ids[o], &keep)) return false; if (!keep) ids[o] = 0; }
  if (ids[o] && ops.latency_slot) ops.latency_slot(ops.ctx, ids[o], true, false, *ops.reference);
 }
 unsigned entered[SYLE_RP_MAX_OWNERS]{};
 if (ops.latency_slot) for (unsigned o = 0; o < ops.host_cpus; o++) entered[o] = ids[o];
 const uint64_t start = *ops.reference, window = ops.guest_vcpus > 32u ? 3500u : 1500u;
 const unsigned budget = ops.guest_vcpus > 32u ? 16u : 4u;
 for (unsigned r = 0; r < budget; r++) {
  unsigned pend = 0; for (unsigned o = first; o < ops.host_cpus; o++) pend |= ids[o];
  if (!pend && !bsp_outcome) break;
  if (!run_round(ops, ids, bsp_outcome)) return false;
  if (bsp_outcome) break;
  if (!ops.clock_sync()) return false;
  if (*ops.reference - start >= window) break;
  for (unsigned o = first; o < ops.host_cpus; o++) if (ids[o] && ops.should_drop_ap(ops.ctx, ids[o])) ids[o] = 0;
 }
 if (ops.latency_slot && ops.sample_tsc && ops.is_runnable) {
  uint64_t tsc = 0; if (!ops.sample_tsc(ops.ctx, &tsc)) return false;
  for (unsigned o = first; o < ops.host_cpus; o++) if (entered[o]) ops.latency_slot(ops.ctx, entered[o], false, ops.is_runnable(ops.ctx, entered[o]), tsc);
 }
 return true;
}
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
bool syle_rp_runtime_group(const struct syle_rp_group_ops *ops, enum lvs_result *bsp_outcome) { return ops && syle::vm_runtime::rp_runtime_group(*ops, bsp_outcome); }
}
