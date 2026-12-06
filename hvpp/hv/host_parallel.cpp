#include "host_parallel.hpp"
namespace syle::hv_runtime {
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
}
