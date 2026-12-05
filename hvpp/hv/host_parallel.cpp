#include "host_parallel.hpp"
namespace syle::hv_runtime {
namespace {
inline void native_pause() noexcept {
#if defined(__x86_64__) || defined(__i386__)
 __asm__ volatile("pause");
#endif
}
inline void et(const syle_hp_report_ops &ops, const char *t) noexcept { if (ops.log_text) ops.log_text(ops.ctx, t); }
inline void eh(const syle_hp_report_ops &ops, uint64_t v) noexcept { if (ops.log_hex) ops.log_hex(ops.ctx, v); }
}
bool hp_close_ap(bool bound, bool cpu_active, bool &vmxe_changed, uint64_t saved_cr4, unsigned *entry_write_count, const syle_hp_close_ops &ops) noexcept {
 if (!ops.reset_closed) return false;
 if (bound) {
  if (!ops.is_owner || !ops.is_owner(ops.ctx)) return false;
  if (cpu_active && (!ops.release_primary || !ops.release_primary(ops.ctx))) return false;
  if (!ops.close_host || !ops.close_host(ops.ctx)) return false;
 }
 if (vmxe_changed) {
  if (!ops.restore_cr4) return false;
  const uint64_t cr4 = ops.restore_cr4(ops.ctx, saved_cr4);
  if (cr4 != saved_cr4) return false;
  vmxe_changed = false;
 }
 if (!ops.reset_closed(ops.ctx)) return false;
 if (entry_write_count) *entry_write_count = 0;
 return true;
}
bool hp_shared_invept(unsigned ap_count, bool bsp_active, uint64_t eptp, const syle_hp_invept_ops &ops) noexcept {
 if (ap_count > 127 || !ops.ap_idle || !ops.ap_active || !ops.submit_shootdown || !ops.wait_ap) return false;
 bool submitted[127]{};
 for (unsigned i = 0; i < ap_count; i++) if (!ops.ap_idle(ops.ctx, i)) return false;
 if (bsp_active && (!ops.bsp_invept || !ops.bsp_invept(ops.ctx, eptp))) return false;
 for (unsigned i = 0; i < ap_count; i++) {
  if (!ops.ap_active(ops.ctx, i)) continue;
  submitted[i] = true;
  ops.submit_shootdown(ops.ctx, i, eptp);
 }
 bool ok = true;
 for (unsigned i = 0; i < ap_count; i++) {
  if (!submitted[i]) continue;
  if (ops.wait_ap(ops.ctx, i)) { if (ops.on_shootdown_ack) ops.on_shootdown_ack(ops.ctx, i); }
  else ok = false;
 }
 return ok;
}
uint64_t hp_overlap_ticks(uint64_t e0, uint64_t x0, uint64_t e1, uint64_t x1, uint64_t unc) noexcept {
 const uint64_t begin = e0 > e1 ? e0 : e1, end = x0 < x1 ? x0 : x1;
 return (end <= begin || end - begin <= 8192u || end - begin - 8192u <= unc) ? 0 : (end - begin);
}
void hp_count_overlap(uint64_t bsp_e, uint64_t bsp_x, unsigned ncpu, bool all_matched, bool nested, const syle_hp_overlap_ops &ops) noexcept {
 if (!ops.ap_in_mask || !ops.get_ap_span || !ops.record_pair || !ops.record_all) return;
 uint64_t begin = bsp_e, end = bsp_x, unc = 0;
 for (unsigned id = 1; id < ncpu; id++) {
  if (!ops.ap_in_mask(ops.ctx, id)) continue;
  uint64_t re = 0, rx = 0, u = 0; ops.get_ap_span(ops.ctx, id, &re, &rx, &u);
  const uint64_t ov = hp_overlap_ticks(bsp_e, bsp_x, re, rx, u);
  if (ov) ops.record_pair(ops.ctx, id, ov, nested);
  if (re > begin) begin = re;
  if (rx < end) end = rx;
  if (u > unc) unc = u;
 }
 if (all_matched && end > begin && end - begin > 8192u && (end - begin - 8192u) / 2u > unc) ops.record_all(ops.ctx, nested);
}
void hp_calibrate_tsc(uint64_t &unc, void *ctx, uint64_t (*rd)(void *), bool (*rem)(void *, uint64_t *), void (*fatal)(void *)) noexcept {
 unc = UINT64_MAX; if (!rd || !rem || !fatal) return;
 for (unsigned i = 0; i < 16u; i++) {
  const uint64_t before = rd(ctx); uint64_t sample = 0; if (!rem(ctx, &sample)) { fatal(ctx); return; }
  const uint64_t after = rd(ctx);
  if (before <= sample && sample <= after && after - before < unc) unc = after - before;
 }
}
void hp_report(unsigned ap_count, const syle_hp_report_ops &ops) noexcept {
 if (!ops.read_and_reset_ap) return;
 for (unsigned id = 1; id <= ap_count; id++) {
  syle_hp_report_row r{}; ops.read_and_reset_ap(ops.ctx, id, &r);
  et(ops, "FMG.HOST_PARALLEL ap_entries="); eh(ops, r.entries); et(ops, " l1_cpu="); eh(ops, id);
  et(ops, " l1_overlap_pairs="); eh(ops, r.l1_pairs); et(ops, " l2_overlap_pairs="); eh(ops, r.nested_pairs);
  et(ops, " l2_overlap_tsc="); eh(ops, r.overlap_ticks); et(ops, " host_tsc_uncertainty="); eh(ops, r.tsc_uncertainty);
  et(ops, " cross_ipis="); eh(ops, r.cross_ipis); et(ops, " shared_ept_ack="); eh(ops, r.shootdowns);
  et(ops, " host_ipi_ack="); eh(ops, r.host_ipis); et(ops, " bsp_l2_invept="); eh(ops, r.bsp_flushes);
  et(ops, " ap_l2_invept="); eh(ops, r.nested_flushes); et(ops, " all_l1_overlap_groups="); eh(ops, r.all_l1_overlaps);
  et(ops, " all_l2_overlap_groups="); eh(ops, r.all_nested_overlaps); et(ops, " ap_vmx_active="); eh(ops, r.ap_vmx_active);
  et(ops, " ap_vmxon="); eh(ops, r.ap_vmxon); et(ops, " ap_vmcs="); eh(ops, r.ap_vmcs); et(ops, "\n");
 }
 if (ops.reset_pool_totals) ops.reset_pool_totals(ops.ctx);
}
bool hp_quiescent(unsigned sel, uint32_t bsp_id, uint32_t cur_id, unsigned ap_count, void *ctx, bool (*ap_q)(void *, unsigned)) noexcept {
 if (sel || bsp_id != cur_id || (ap_count && !ap_q)) return false;
 for (unsigned i = 0; i < ap_count; i++) if (!ap_q(ctx, i)) return false;
 return true;
}
bool hp_wait(uint64_t spins, void *ctx, bool (*idle)(void *), bool (*faulted)(void *), bool (*get_ok)(void *), void (*on_to)(void *), void (*fatal)(void *), void (*pause_fn)(void *)) noexcept {
 if (!idle || !faulted || !get_ok || !fatal) return false;
 for (uint64_t i = 0; i < spins; i++) {
  if (idle(ctx)) return get_ok(ctx);
  if (faulted(ctx)) { fatal(ctx); return false; }
  if (pause_fn) pause_fn(ctx); else native_pause();
 }
 if (on_to) on_to(ctx);
 fatal(ctx); return false;
}
}
extern "C" {
bool syle_hp_close_ap(bool bound,bool active,bool *changed,uint64_t cr4,unsigned *writes,const syle_hp_close_ops *ops){
 return changed&&ops&&syle::hv_runtime::hp_close_ap(bound,active,*changed,cr4,writes,*ops);
}
bool syle_hp_shared_invept(unsigned count,bool active,uint64_t eptp,const syle_hp_invept_ops *ops){
 return ops&&syle::hv_runtime::hp_shared_invept(count,active,eptp,*ops);
}
uint64_t syle_hp_overlap_ticks(uint64_t e0,uint64_t x0,uint64_t e1,uint64_t x1,uint64_t unc){
 return syle::hv_runtime::hp_overlap_ticks(e0,x0,e1,x1,unc);
}
void syle_hp_count_overlap(uint64_t e,uint64_t x,unsigned count,bool all,bool nested,const syle_hp_overlap_ops *ops){
 if(ops)syle::hv_runtime::hp_count_overlap(e,x,count,all,nested,*ops);
}
void syle_hp_calibrate_tsc(uint64_t *u,void *ctx,uint64_t (*rd)(void *),bool (*rem)(void *,uint64_t *),void (*fatal)(void *)){
 if(u)syle::hv_runtime::hp_calibrate_tsc(*u,ctx,rd,rem,fatal);
}
void syle_hp_report(unsigned count,const syle_hp_report_ops *ops){
 if(ops)syle::hv_runtime::hp_report(count,*ops);
}
bool syle_hp_quiescent(unsigned selected,uint32_t bsp,uint32_t current,unsigned count,void *ctx,bool (*quiescent)(void *,unsigned)){
 return syle::hv_runtime::hp_quiescent(selected,bsp,current,count,ctx,quiescent);
}
bool syle_hp_wait(uint64_t spins,void *ctx,bool (*idle)(void *),bool (*fault)(void *),bool (*ok)(void *),void (*timeout)(void *),void (*fatal)(void *),void (*pause)(void *)){
 return syle::hv_runtime::hp_wait(spins,ctx,idle,fault,ok,timeout,fatal,pause);
}
}
