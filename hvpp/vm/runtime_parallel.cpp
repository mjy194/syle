#include "runtime_parallel.hpp"
#include "../hv/host_mp.h"
namespace syle::vm_runtime {
namespace {
inline bool lane_collides(const syle_rp_lane_info &a, const syle_rp_lane_info &b) noexcept {
 return a.cpu_page == b.cpu_page || a.vmcs_page == b.vmcs_page || a.tr_base == b.tr_base || a.idt_base == b.idt_base;
}
inline uint64_t tsc_overlap_ticks(uint64_t e0, uint64_t x0, uint64_t e1, uint64_t x1, uint64_t unc) noexcept {
 const uint64_t begin = e0 > e1 ? e0 : e1, end = x0 < x1 ? x0 : x1;
 return (end <= begin || end - begin <= 8192u || end - begin - 8192u <= unc) ? 0 : (end - begin);
}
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
void compute_overlap(const syle_rp_group_ops &ops, const unsigned ids[SYLE_RP_MAX_OWNERS], bool bsp_exited) noexcept {
 syle_rp_tsc_span spans[SYLE_RP_MAX_OWNERS]{};
 if (bsp_exited) ops.get_tsc_span(ops.ctx, 0, 0, true, &spans[0]);
 for (unsigned o = 0; o < ops.host_cpus; o++) if (ids[o]) ops.get_tsc_span(ops.ctx, o, ids[o], false, &spans[o]);
 uint64_t begin = 0, end = UINT64_MAX, unc = 0; unsigned count = 0;
 for (unsigned o = 0; o < ops.host_cpus; o++) {
  if (!spans[o].valid) continue;
  count++; const uint64_t skew = o ? spans[o].uncertainty : 0;
  if (skew > unc) unc = skew;
  if (spans[o].entry_tsc > begin) begin = spans[o].entry_tsc;
  if (spans[o].exit_tsc < end) end = spans[o].exit_tsc;
  for (unsigned p = 0; p < o; p++) {
   if (!spans[p].valid) continue;
   const uint64_t other = p ? spans[p].uncertainty : 0;
   if (skew != UINT64_MAX && other < UINT64_MAX - skew &&
       tsc_overlap_ticks(spans[p].entry_tsc, spans[p].exit_tsc, spans[o].entry_tsc, spans[o].exit_tsc, skew + other))
    ops.record_pair_overlap(ops.ctx, o);
  }
 }
 if (count == ops.host_cpus && end > begin && end - begin > 8192u && (end - begin - 8192u) / 2u > unc)
  ops.record_all_overlap(ops.ctx);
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
 struct batch { const syle_rp_group_ops &ops; bool bsp; } context{ops, bsp_outcome != nullptr};
 const syle_hmp_group_ops physical{
  .ctx = &context,
  .submit = [](void *raw, unsigned owner, unsigned id, unsigned vector) {
   const auto &r = static_cast<batch *>(raw)->ops;
   r.submit_remote(r.ctx, owner, id, vector);
  },
  .local = [](void *raw, unsigned id, lvs_result *out, bool *) {
   const auto &c = *static_cast<batch *>(raw);
   if (!c.bsp) return c.ops.run_local_ap(c.ops.ctx, id, out);
   *out = c.ops.run_bsp(c.ops.ctx);
   return true;
  },
  .join = [](void *raw, unsigned owner, lvs_result *out, bool *) {
   const auto &r = static_cast<batch *>(raw)->ops;
   *out = r.wait_remote(r.ctx, owner);
   return true;
  },
  .safe = [](void *raw) {
   const auto &r = static_cast<batch *>(raw)->ops;
   if (r.host_safe(r.ctx)) return true;
   r.fatal(r.ctx);
   return false;
  },
 };
 if (!syle_hmp_run_group(jobs, ops.host_cpus, &physical)) return false;
 if (bsp_outcome) *bsp_outcome = jobs[0].result;
 for (unsigned o = 0; o < ops.host_cpus; o++)
  if (ids[o] && !ops.collect_ap_exit(ops.ctx, ids[o], jobs[o].result, vectors[o])) return false;
 compute_overlap(ops, ids, bsp_outcome && *bsp_outcome == LVS_EXIT);
 for (unsigned o = 0; o < ops.host_cpus; o++) if (ids[o] && !ops.dispatch_ap_burst(ops.ctx, ids[o])) return false;
 ops.reset_selected_ap(ops.ctx); return true;
}
}
bool rp_open_lanes(const syle_rp_lane_ops &ops) noexcept {
 if (!ops.open_lane || !ops.calibrate_tsc || !ops.fatal || ops.host_cpus > SYLE_RP_MAX_OWNERS) return false;
 syle_rp_lane_info lanes[SYLE_RP_MAX_OWNERS]{};
 for (unsigned o = 1; o < ops.host_cpus && o < ops.guest_vcpus; o++) {
  uint64_t stage = 0;
  if (!ops.open_lane(ops.ctx, o, &stage, &lanes[o])) {
   if (ops.log_text) ops.log_text(ops.ctx, "FMG.HOST_AP_OPEN_FAILED stage=");
   if (ops.log_hex) ops.log_hex(ops.ctx, stage);
   if (ops.log_text) ops.log_text(ops.ctx, "\n");
   return false;
  }
  if (lane_collides(lanes[o], ops.bsp_info)) { ops.fatal(ops.ctx); return false; }
  for (unsigned p = 1; p < o; p++) {
   if (lane_collides(lanes[o], lanes[p])) { ops.fatal(ops.ctx); return false; }
  }
  ops.calibrate_tsc(ops.ctx, o);
 }
 return true;
}
bool rp_release_vcpus(const syle_rp_release_ops &ops) noexcept {
 if (!ops.release_vcpu) return false;
 for (unsigned id = 1; id < ops.guest_vcpus; id++) {
  bool rel = false; unsigned o = 0; uint64_t ent = 0;
  if (!ops.release_vcpu(ops.ctx, id, &rel, &o, &ent)) return false;
  if (!rel) continue;
  if (ops.log_text) ops.log_text(ops.ctx, "FMG.HOST_VCPU id=");
  if (ops.log_hex) ops.log_hex(ops.ctx, id);
  if (ops.log_text) ops.log_text(ops.ctx, " owner=");
  if (ops.log_hex) ops.log_hex(ops.ctx, o);
  if (ops.log_text) ops.log_text(ops.ctx, " entries=");
  if (ops.log_hex) ops.log_hex(ops.ctx, ent);
  if (ops.log_text) ops.log_text(ops.ctx, "\n");
 }
 return true;
}
bool rp_runtime_group(const syle_rp_group_ops &ops, lvs_result *bsp_outcome) noexcept {
 if (!ops.host_cpus || ops.host_cpus > SYLE_RP_MAX_OWNERS ||
     (ops.latency_slot && (!ops.sample_tsc || !ops.is_runnable)) || !ops.host_cursors || !ops.clock_sync || !ops.reference_now ||
     !ops.check_candidate || !ops.prepare_ap || !ops.submit_remote || !ops.run_bsp || !ops.run_local_ap || !ops.wait_remote ||
     !ops.host_safe || !ops.fatal || !ops.collect_ap_exit || !ops.get_tsc_span || !ops.record_pair_overlap ||
     !ops.record_all_overlap || !ops.dispatch_ap_burst || !ops.reset_selected_ap || !ops.should_drop_ap) return false;
 unsigned ids[SYLE_RP_MAX_OWNERS]{}; const unsigned first = bsp_outcome ? 1u : 0u;
 if (!bsp_outcome && !ops.clock_sync(ops.ctx)) return false;
 for (unsigned o = first; o < ops.host_cpus; o++) {
  if (!pick_vcpu(ops, o, ids[o])) return false;
  if (ids[o] && ops.step_nested_suspended) { bool keep = true; if (!ops.step_nested_suspended(ops.ctx, ids[o], &keep)) return false; if (!keep) ids[o] = 0; }
  if (ids[o] && ops.latency_slot) ops.latency_slot(ops.ctx, ids[o], true, false, ops.reference_now(ops.ctx));
 }
 unsigned entered[SYLE_RP_MAX_OWNERS]{};
 if (ops.latency_slot) for (unsigned o = 0; o < ops.host_cpus; o++) entered[o] = ids[o];
 const uint64_t start = ops.reference_now(ops.ctx), window = ops.guest_vcpus > 32u ? 3500u : 1500u;
 const unsigned budget = ops.guest_vcpus > 32u ? 16u : 4u;
 for (unsigned r = 0; r < budget; r++) {
  unsigned pend = 0; for (unsigned o = first; o < ops.host_cpus; o++) pend |= ids[o];
  if (!pend && !bsp_outcome) break;
  if (!run_round(ops, ids, bsp_outcome)) return false;
  if (bsp_outcome) break;
  if (!ops.clock_sync(ops.ctx)) return false;
  if (ops.reference_now(ops.ctx) - start >= window) break;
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
bool syle_rp_open_lanes(const struct syle_rp_lane_ops *ops) { return ops && syle::vm_runtime::rp_open_lanes(*ops); }
bool syle_rp_release_vcpus(const struct syle_rp_release_ops *ops) { return ops && syle::vm_runtime::rp_release_vcpus(*ops); }
bool syle_rp_runtime_group(const struct syle_rp_group_ops *ops, enum lvs_result *bsp_outcome) { return ops && syle::vm_runtime::rp_runtime_group(*ops, bsp_outcome); }
}
