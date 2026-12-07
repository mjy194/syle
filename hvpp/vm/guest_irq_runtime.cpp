#include "guest_irq_runtime.hpp"
#include "../support/diag_types.h"
#include "bus_legacy.h"
#include "hpet_runtime.hpp"
extern "C" {
#include "../../hv/arch/x86/vmx/paging_controls.h"
#include "vcpu/lapic_register.h"
#include "vcpu/state.h"
}
namespace syle::vm_runtime {
uint64_t girq_primary_controls(uint64_t planned, uint64_t cp, uint64_t npc, bool msr, bool np, bool tsc, bool pause, bool tpr) noexcept {
 if (msr) planned |= UINT64_C(1) << 28;
 if (np) planned = vmx_paging_primary(planned, cp, npc);
 if (tsc) planned = (planned & ~(UINT64_C(1) << 12)) | UINT64_C(8);
 if (pause) planned &= ~(UINT64_C(1) << 30);
 return tpr ? ((planned | (UINT64_C(1) << 21)) & ~(UINT64_C(1) << 19) & ~(UINT64_C(1) << 20)) : planned;
}
bool girq_sync_paging(uint64_t *cr3, uint64_t &cr4, bool sc, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *), bool (*ok)(void *, uint64_t)) noexcept {
 if (!rd) return false;
 uint64_t hw = 0; if (!rd(ctx, 0x6804, &hw)) return false;
 if (sc) { uint64_t root = 0; if (!cr3 || !ok || !rd(ctx, 0x6802, &root) || (root & 4095u) || !ok(ctx, root)) return false; *cr3 = root; }
 cr4 = (cr4 & ~UINT64_C(0x80)) | (hw & UINT64_C(0x80)); return true;
}
bool girq_tsc_update(uint32_t &bseq, uint64_t &badj, uint64_t adj, bool el, bool act, uint64_t cp, uint64_t cs, uint64_t mult, uint64_t off, uint64_t orig, uint32_t vseq, bool sok, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *), bool (*wr)(void *, uint32_t, uint64_t)) noexcept {
 if (!rd || !wr) return false;
 const uint64_t trap = UINT64_C(1) << 12, offset = UINT64_C(1) << 3, scale = UINT64_C(1) << 25;
 uint32_t seq = (el && act && !(cp & trap) && (cp & (offset << 32)) && (cs & (scale << 32)) && mult && sok) ? vseq : 0;
 if (bseq == seq && (!seq || badj == adj)) return true;
 uint64_t p = 0, s = 0; if (!rd(ctx, 0x4002, &p) || !rd(ctx, 0x401e, &s)) return false;
 if (seq) { if (!wr(ctx, 0x2032, mult) || !wr(ctx, 0x2010, off - orig + adj) || !wr(ctx, 0x401e, s | scale) || !wr(ctx, 0x4002, (p & ~trap) | offset)) return false; }
 else if (!wr(ctx, 0x4002, (p & ~offset) | trap) || !wr(ctx, 0x401e, s & ~scale)) return false;
 bseq = seq; badj = adj; return true;
}
void girq_tpr_readback(guest_apic &a, const volatile uint8_t *sh, const char *src, void *ctx, void (*cb)(void *, const char *, uint8_t, uint8_t)) noexcept {
 if (!sh) return;
 const uint8_t tpr = *sh;
 if (cb) cb(ctx, src, a.irq.tpr, tpr);
 a.irq.tpr = tpr;
}
bool girq_tpr_threshold(const guest_apic &a, const volatile uint8_t *val, uint8_t &thr, bool smp, void *ctx, bool (*wr)(void *, uint32_t, uint64_t)) noexcept {
 if (!val || smp) return true;
 if (!wr) return false;
 lapic unm = a.irq; unm.tpr = 0; uint8_t vec = 0, t = 0;
 if (lapic_select(&unm, &vec) && (vec >> 4) <= (a.irq.tpr >> 4)) t = static_cast<uint8_t>(vec >> 4);
 if (t == thr) return true;
 if (!wr(ctx, 0x401c, t)) return false;
 thr = t; return true;
}
bool girq_ioapic_enqueue(routed_ioapic_state &r, uint8_t vec, unsigned ncpu, bool smp, void *ctx, guest_apic *(*get)(void *, unsigned), void (*on_bsp)(void *, uint8_t, unsigned)) noexcept {
 if (!get || !ncpu) return false;
 for (unsigned pin = 0; pin < IOAPIC_PINS; pin++) {
  const uint32_t low = r.io.pins[pin].low;
  if ((low & 0x10000u) || static_cast<uint8_t>(low) != vec) continue;
  const unsigned dest = r.destination[pin], del = r.delivery[pin]; const bool lvl = (low & 0x8000u) != 0;
  if (smp) {
   guest_apic *lowest = nullptr, *bsp = get(ctx, 0);
   for (unsigned id = 0; id < ncpu; id++) {
    guest_apic *a = get(ctx, id); if (!a) continue;
    if (dest != 255u && ((del & 0x800u) ? !guest_apic_logical_target(a->dfr, a->ldr, dest) : dest != id)) continue;
    if (del & 0x100u) { if (!lowest || lapic_ppr(&a->irq) < lapic_ppr(&lowest->irq)) lowest = a; }
    else { if (!guest_apic_enqueue(a, vec, lvl)) return false; if (!id && on_bsp) on_bsp(ctx, vec, pin); }
   }
   if (!lowest) return true;
   if (!guest_apic_enqueue(lowest, vec, lvl)) return false;
   if (lowest == bsp && on_bsp) on_bsp(ctx, vec, pin);
   return true;
  }
  guest_apic *bsp = get(ctx, 0); if (!bsp) return false;
  if (dest != 255u && ((del & 0x800u) ? !guest_apic_logical_target(bsp->dfr, bsp->ldr, dest) : dest != 0u)) return false;
  return guest_apic_enqueue(bsp, vec, lvl);
 }
 return false;
}
bool girq_ioapic_register(routed_ioapic_state &r, unsigned off, bool wr, uint32_t &val) noexcept {
 ioapic &io = r.io; uint32_t v = val; if (off == 0 && wr) v &= 255u;
 if (off == 16u && io.selector == 1u && wr) {}
 else if (off == 16u && (io.selector == 0u || io.selector == 2u)) { if (wr) { if (io.selector == 0u) r.id = (v >> 24) & 15u; } else v = static_cast<uint32_t>(r.id) << 24; }
 else if (off == 16u && io.selector >= 16u && io.selector < 16u + 2u * IOAPIC_PINS) {
  const unsigned pin = (io.selector - 16u) / 2u;
  if (io.selector & 1u) { if (wr) r.destination[pin] = v >> 24; else v = static_cast<uint32_t>(r.destination[pin]) << 24; }
  else {
   if (wr) { const unsigned del = v & 0xf00u; if ((del & 0x700u) > 0x100u) return false; r.delivery[pin] = del; v &= ~0xf00u; }
   if (wr && v == 0x10000u && !io.pins[pin].remote_irr) io.pins[pin].low = v;
   else if (ioapic_mmio(&io, off, 4, wr, &v) != DEVICE_HANDLED) return false;
   if (!wr) v |= r.delivery[pin];
  }
 } else if (off == 16u && (io.selector < 16u || io.selector >= 16u + 2u * IOAPIC_PINS) && io.selector != 1u) v = 0;
 else if (ioapic_mmio(&io, off, 4, wr, &v) != DEVICE_HANDLED) return false;
 if (!wr) val = v;
 return true;
}
bool girq_bsp_lapic_register(guest_apic &a, routed_ioapic_state &r, volatile uint8_t *tpr, uint64_t &eois, uint64_t now, unsigned off, bool wr, uint32_t &val, void *ctx, void (*on_tmr)(void *, uint8_t), void (*on_pri)(void *, const char *, uint8_t, uint8_t)) noexcept {
 const uint8_t old = a.irq.tpr; if (!guest_apic_poll(&a, now)) return false;
 if (a.timer.last_expirations && !(a.timer.lvt & (1u << 16)) && (a.irq.svr & 256u) && on_tmr) on_tmr(ctx, static_cast<uint8_t>(a.timer.lvt & 255u));
 guest_apic_effect eff{}; if (!syle_lapic_register_mmio(&a, off, wr, &val, now, &eff)) return false;
 if (wr && off == 0x80u) { if (on_pri) on_pri(ctx, "lapic_write", old, a.irq.tpr); if (tpr) *tpr = a.irq.tpr; }
 if (eff.eoi) eois++;
 return !eff.level || ioapic_eoi(&r.io, eff.vector);
}
void girq_pmu_interrupt(bool &pmi, guest_apic &a, bool is_bsp, void *ctx, void (*on_pmu)(void *, uint8_t)) noexcept {
 if (!pmi) return;
 pmi = false;
 const uint32_t lvt = a.lvt[2]; if ((lvt & (1u << 16)) || !(a.irq.svr & (1u << 8))) return;
 const unsigned del = (lvt >> 8) & 7u;
 if (del == 4u) a.nmi_pending = true;
 else if (del || !guest_apic_enqueue(&a, static_cast<uint8_t>(lvt & 255u), false)) return;
 if (is_bsp && on_pmu) on_pmu(ctx, del == 4u ? 2u : static_cast<uint8_t>(lvt & 255u));
 a.lvt[2] |= 1u << 16;
}
bool girq_nmi_before(struct vcpu_event_commit &c, guest_apic &a, unsigned &inj, void *ctx, bool (*rd)(void *, uint32_t, uint64_t *), bool (*wr)(void *, uint32_t, uint64_t)) noexcept {
 if (!rd || !wr) return false;
 uint64_t pin = 0, blk = 0, ev = 0;
 if (!rd(ctx, 0x4000, &pin) || !(pin & (1u << 5)) || !rd(ctx, 0x4824, &blk) || !rd(ctx, 0x4016, &ev)) return false;
 if (!guest_apic_nmi_ready(blk, ev)) return true;
 if (!vcpu_event_stage_nmi(&c, &a, ctx, wr)) return false;
 inj = 2u; return true;
}
bool girq_before(const syle_girq_before_ops &ops, unsigned &inj) noexcept {
 if (!ops.bsp_apic || !ops.bsp_commit || !ops.staged_counter || !ops.vmread || !ops.vmwrite) return false;
 if (ops.deliver_pci_pt) ops.deliver_pci_pt(ops.ctx);
 if (ops.pmi_flag) girq_pmu_interrupt(*ops.pmi_flag, *ops.bsp_apic, true, ops.ctx, ops.on_pmu_queue);
 if ((ops.poll_ps2 && !ops.poll_ps2(ops.ctx)) ||
     (ops.devices && (!ops.irq_line || !syle_bus_poll_lines(ops.devices, ops.irq_line)))) return false;
 if (ops.sample_bsp_timer) {
  uint64_t now;
  auto &apic = *ops.bsp_apic;
  if (!ops.sample_bsp_timer(&now) || !guest_apic_poll(&apic, now)) return false;
  if (ops.on_timer_queue && apic.timer.last_expirations && !(apic.timer.lvt & (1u << 16)) && (apic.irq.svr & 256))
   ops.on_timer_queue(ops.ctx, apic.timer.lvt & 255);
 }
 if (ops.update_tpr_threshold && !ops.update_tpr_threshold(ops.ctx)) return false;
 if (ops.bsp_apic->nmi_pending) {
  if (!girq_nmi_before(*ops.bsp_commit, *ops.bsp_apic, inj, ops.ctx, ops.vmread, ops.vmwrite)) return false;
  if (inj) return true;
 }
 uint8_t vec = 0;
 if (!guest_apic_select(ops.bsp_apic, &vec)) return true;
 uint64_t fl = 0, blk = 0, ent = 0;
 if (!ops.vmread(ops.ctx, 0x6820, &fl) || !ops.vmread(ops.ctx, 0x4824, &blk) || !ops.vmread(ops.ctx, 0x4016, &ent)) return false;
 if (ent || !(fl & 512u) || (blk & 3u)) return true;
 if (!vcpu_event_stage_irq(ops.bsp_commit, ops.bsp_apic, vec, ops.ctx, ops.vmwrite)) return false;
 if (ops.on_staged) ops.on_staged(ops.ctx, vec);
 (*ops.staged_counter)++; inj = vec; return true;
}
uint64_t girq_native_paging_controls(bool host_parallel) noexcept {
 uint64_t native = (1u << 9) | (1u << 16);
 if (host_parallel) native |= 1u << 15;
 return native;
}
bool girq_lapic_time(uint64_t reference, uint64_t origin, uint64_t &now) noexcept {
 constexpr uint64_t scale = 10u * LAPIC_TIMER_BASE_TICKS;
 if (reference < origin || reference - origin > UINT64_MAX / scale) return false;
 now = (reference - origin) * scale;
 return true;
}
bool girq_irq_mmio(bool vmcs_active, const fmm_memory *m, const syle_device_mov_exit &e, uint64_t base,
                   uint64_t g[15], uint64_t rflags, routed_ioapic_state &ioapic, void *ctx,
                   bool (*handoff)(void *), bool (*lapic_reg)(void *, unsigned, bool, uint32_t *),
                   bool (*wr)(void *, uint32_t, uint64_t)) noexcept {
 if (!m || !g || !wr) return false;
 guest_mmio_mov mov{};
 if (!device_mov_decode_and_validate(vmcs_active, e, g, mov, base, 4u, m)) return false;
 uint32_t value = static_cast<uint32_t>(mov.store_value);
 const unsigned off = static_cast<unsigned>(e.physical - base);
 if (base == UINT64_C(0xfec00000)) {
  if ((e.rip >> 63) && (!handoff || !handoff(ctx))) return false;
  if (!syle_bus_ioapic(&ioapic, syle_girq_ioapic_register, off, 4u, mov.write, &value)) return false;
 } else {
  if (!lapic_reg || !lapic_reg(ctx, off, mov.write, &value)) return false;
 }
 if (!mov.write && !cpu_gpr_write(g, mov.reg, value, ctx, wr)) return false;
 return (!(rflags & 0x10000u) || wr(ctx, 0x6820u, rflags & ~UINT64_C(0x10000))) && wr(ctx, 0x681eu, mov.next_rip);
}
bool girq_nested_lapic_register(bool handoff,unsigned id,unsigned cpu_count,
                                unsigned off,bool write,uint32_t &value,
                                guest_apic *apic,uint32_t *bsp_icr_low,uint32_t *bsp_icr_high,
                                void *ctx,
                                bool (*bsp_reg)(void *,unsigned,bool,uint32_t *),
                                bool (*ap_reg)(void *,unsigned,unsigned,bool,uint32_t *),
                                bool (*send_ipi)(void *,unsigned,uint32_t,uint32_t)) noexcept{
 if(!handoff||id>=cpu_count)return false;
 if(off==0x20u&&!write){value=id<<24u;return true;}
 if(off!=0x300u&&off!=0x310u){
  if(!id)return bsp_reg&&bsp_reg(ctx,off,write,&value);
  return ap_reg&&ap_reg(ctx,id,off,write,&value);
 }
 if(!apic||(!id&&(!bsp_icr_low||!bsp_icr_high)))return false;
 uint32_t high=id?static_cast<uint32_t>(apic->icr>>32u):*bsp_icr_high;
 uint32_t low=id?static_cast<uint32_t>(apic->icr):*bsp_icr_low;
 if(!write){value=(off==0x310u)?high:low;return true;}
 if(off==0x310u){
  high=value&0xff000000u;
 }else{
  if(!send_ipi||!send_ipi(ctx,id,high,value))return false;
  low=value;
 }
 if(id)apic->icr=(static_cast<uint64_t>(high)<<32u)|low;
 else{*bsp_icr_low=low;*bsp_icr_high=high;}
 return true;
}
bool girq_nested_cr8(bool irq_active,unsigned id,unsigned cpu_count,
                     bool write,uint64_t &value,
                     guest_apic *apic,volatile uint8_t *tpr_shadow,
                     void *ctx,void (*on_priority)(void *,const char *,uint8_t,uint8_t)) noexcept{
 if(!irq_active||id>=cpu_count||!apic)return false;
 if(!write){value=apic->irq.tpr>>4u;return true;}
 if(value>15u)return false;
 const uint8_t tpr=static_cast<uint8_t>(value<<4u);
 if(!id&&on_priority)on_priority(ctx,"nested_cr8",apic->irq.tpr,tpr);
 apic->irq.tpr=tpr;
 if(tpr_shadow)*tpr_shadow=tpr;
 return true;
}
bool girq_nested_has_event(bool irq_active,unsigned id,unsigned cpu_count,
                           guest_apic *apic) noexcept{
 if(!irq_active||id>=cpu_count||!apic)return false;
 uint8_t vector=0;
 return apic->nmi_pending||guest_apic_select(apic,&vector);
}

bool girq_handoff(const syle_girq_handoff_ops &ops) noexcept {
 if (!ops.active)
  return false;
 if (*ops.active)
  return true;
 if (!ops.prepare_lapic || !ops.rd || !ops.irq_wr || !ops.bind_tpr || !ops.enable_paging ||
     !ops.rtc_calendar_writable)
  return false;
 if (ops.host_parallel) {
  if (!ops.bind_msr_lists)
   return false;
  if (ops.msr_bitmap_enabled && !ops.enable_msr_bitmap)
   return false;
  if (!ops.host_pause_exit_cap && (!ops.allow_native_pause || !ops.native_pause))
   return false;
 }
 if (!ops.prepare_lapic(ops.ctx))
  return false;
 *ops.rtc_calendar_writable = true;
 uint64_t bitmap = 0;
 if (!ops.rd(0x4004u, &bitmap) || !(bitmap & 2u) ||
     !ops.irq_wr(ops.ctx, 0x4004u, bitmap & ~UINT64_C(2)))
  return false;
 if (!ops.bind_tpr(ops.ctx))
  return false;
 if (ops.host_parallel) {
  if (!ops.bind_msr_lists(ops.ctx))
   return false;
  if (ops.msr_bitmap_enabled && !ops.enable_msr_bitmap(ops.ctx))
   return false;
  if (!ops.host_pause_exit_cap) {
   if (!ops.allow_native_pause(ops.ctx))
    return false;
   *ops.native_pause = true;
  }
 }
 if (!ops.enable_paging(ops.ctx))
  return false;
 *ops.active = true;
 return true;
}

void girq_watch_snapshot(const guest_apic &apic, uint8_t pic_irr, uint8_t pic_imr,
                         bool halted, bool pic_window, bool has_parked, bool parked,
                         bool has_nested, bool nested_halted, bool nested_if,
                         syle_diag_watch_view &out) noexcept {
 uint8_t vector = 0;
 const bool eligible = guest_apic_select(&apic, &vector);
 out = {};
 out.svr = apic.irq.svr;
 out.timer_lvt = apic.timer.lvt;
 out.vector = vector;
 out.tpr = apic.irq.tpr;
 out.ppr = lapic_ppr(&apic.irq);
 out.pic_irr = pic_irr;
 out.pic_imr = pic_imr;
 out.halted = halted;
 out.eligible = eligible;
 out.nmi = apic.nmi_pending;
 out.timer_armed = apic.timer.armed;
 out.pic_window = pic_window;
 out.has_parked = has_parked;
 out.parked = parked;
 out.has_nested = has_nested;
 out.nested_halted = nested_halted;
 out.nested_if = nested_if;
 for (unsigned i = 0; i < 8u; ++i) {
  out.irr[i] = apic.irq.irr[i];
  out.isr[i] = apic.irq.isr[i];
 }
}

void girq_deliver_pci_pt(const syle_girq_pci_pt_ops &ops) noexcept {
 if (!ops.interrupts_active || !ops.bsp_apic || !ops.take_irq)
  return;
 if (ops.has_smp_aps && ops.cpu_count > 1u && (!ops.ap_apic || !ops.mark_ap_runnable))
  return;
 uint8_t vec = 0, dest = 0;
 while (ops.take_irq(&vec, &dest)) {
  if (dest == 0u || dest >= ops.cpu_count || !ops.has_smp_aps) {
   if (guest_apic_enqueue(ops.bsp_apic, vec, false) && ops.on_bsp_msi)
    ops.on_bsp_msi(ops.ctx, "msi", vec, dest);
  } else {
   guest_apic *ap = ops.ap_apic(ops.ctx, dest);
   if (ap) {
    (void)guest_apic_enqueue(ap, vec, false);
    ops.mark_ap_runnable(ops.ctx, dest);
   }
  }
 }
}
}
extern "C" {
uint64_t syle_girq_primary_controls(uint64_t p,uint64_t cp,uint64_t npc,bool msr,bool np,bool tsc,bool pause,bool tpr){
 return syle::vm_runtime::girq_primary_controls(p,cp,npc,msr,np,tsc,pause,tpr);
}
bool syle_girq_sync_paging(uint64_t *cr3,uint64_t *cr4,bool sc,void *ctx,bool (*rd)(void *,uint32_t,uint64_t *),bool (*ok)(void *,uint64_t)){
 return cr4&&syle::vm_runtime::girq_sync_paging(cr3,*cr4,sc,ctx,rd,ok);
}
bool syle_girq_tsc_update(uint32_t *seq,uint64_t *adj,uint64_t adjust,bool eligible,bool active,uint64_t cp,uint64_t cs,uint64_t mult,uint64_t off,uint64_t origin,uint32_t vseq,bool sok,void *ctx,bool (*rd)(void *,uint32_t,uint64_t *),bool (*wr)(void *,uint32_t,uint64_t)){
 return seq&&adj&&syle::vm_runtime::girq_tsc_update(*seq,*adj,adjust,eligible,active,cp,cs,mult,off,origin,vseq,sok,ctx,rd,wr);
}
void syle_girq_tpr_readback(guest_apic *a,const volatile uint8_t *sh,const char *src,void *ctx,void (*log)(void *,const char *,uint8_t,uint8_t)){
 if(a)syle::vm_runtime::girq_tpr_readback(*a,sh,src,ctx,log);
}
bool syle_girq_tpr_threshold(const guest_apic *a,const volatile uint8_t *val,uint8_t *thr,bool smp,void *ctx,bool (*wr)(void *,uint32_t,uint64_t)){
 return a&&thr&&syle::vm_runtime::girq_tpr_threshold(*a,val,*thr,smp,ctx,wr);
}
bool syle_girq_ioapic_enqueue(routed_ioapic_state *r,uint8_t vec,unsigned ncpu,bool smp,void *ctx,guest_apic *(*get)(void *,unsigned),void (*on_bsp)(void *,uint8_t,unsigned)){
 return r&&syle::vm_runtime::girq_ioapic_enqueue(*r,vec,ncpu,smp,ctx,get,on_bsp);
}
bool syle_girq_ioapic_register(routed_ioapic_state *r,unsigned off,bool wr,uint32_t *val){
 return r&&val&&syle::vm_runtime::girq_ioapic_register(*r,off,wr,*val);
}
bool syle_girq_bsp_lapic_register(guest_apic *a,routed_ioapic_state *r,volatile uint8_t *tpr,uint64_t *eois,uint64_t now,unsigned off,bool wr,uint32_t *val,void *ctx,void (*on_tmr)(void *,uint8_t),void (*on_pri)(void *,const char *,uint8_t,uint8_t)){
 return a&&r&&eois&&val&&syle::vm_runtime::girq_bsp_lapic_register(*a,*r,tpr,*eois,now,off,wr,*val,ctx,on_tmr,on_pri);
}
void syle_girq_pmu_interrupt(bool *pmi,guest_apic *a,bool bsp,void *ctx,void (*on_pmu)(void *,uint8_t)){
 if(pmi&&a)syle::vm_runtime::girq_pmu_interrupt(*pmi,*a,bsp,ctx,on_pmu);
}
bool syle_girq_nmi_before(struct vcpu_event_commit *c,guest_apic *a,unsigned *inj,void *ctx,bool (*rd)(void *,uint32_t,uint64_t *),bool (*wr)(void *,uint32_t,uint64_t)){
 return c&&a&&inj&&syle::vm_runtime::girq_nmi_before(*c,*a,*inj,ctx,rd,wr);
}
bool syle_girq_before(const syle_girq_before_ops *ops,unsigned *inj){
 return ops&&inj&&syle::vm_runtime::girq_before(*ops,*inj);
}
uint64_t syle_girq_native_paging_controls(bool host_parallel){
 return syle::vm_runtime::girq_native_paging_controls(host_parallel);
}
bool syle_girq_lapic_time(uint64_t reference,uint64_t origin,uint64_t *now){
 return now&&syle::vm_runtime::girq_lapic_time(reference,origin,*now);
}
bool syle_girq_irq_mmio(bool vmcs_active,const struct fmm_memory *m,const struct syle_device_mov_exit *e,
                        uint64_t base,uint64_t g[15],uint64_t rflags,struct routed_ioapic_state *ioapic,
                        void *ctx,bool (*handoff)(void *),
                        bool (*lapic_reg)(void *,unsigned,bool,uint32_t *),
                        bool (*wr)(void *,uint32_t,uint64_t)){
 return e&&ioapic&&syle::vm_runtime::girq_irq_mmio(vmcs_active,m,*e,base,g,rflags,*ioapic,ctx,handoff,lapic_reg,wr);
}
bool syle_girq_nested_lapic_register(bool handoff,unsigned id,unsigned cpu_count,
                                     unsigned off,bool write,uint32_t *value,
                                     guest_apic *apic,uint32_t *bsp_icr_low,uint32_t *bsp_icr_high,
                                     void *ctx,
                                     bool (*bsp_reg)(void *,unsigned,bool,uint32_t *),
                                     bool (*ap_reg)(void *,unsigned,unsigned,bool,uint32_t *),
                                     bool (*send_ipi)(void *,unsigned,uint32_t,uint32_t)){
 return value&&syle::vm_runtime::girq_nested_lapic_register(handoff,id,cpu_count,off,write,*value,
  apic,bsp_icr_low,bsp_icr_high,ctx,bsp_reg,ap_reg,send_ipi);
}
bool syle_girq_nested_cr8(bool irq_active,unsigned id,unsigned cpu_count,
                          bool write,uint64_t *value,
                          guest_apic *apic,volatile uint8_t *tpr_shadow,
                          void *ctx,void (*on_priority)(void *,const char *,uint8_t,uint8_t)){
 return value&&syle::vm_runtime::girq_nested_cr8(irq_active,id,cpu_count,write,*value,
  apic,tpr_shadow,ctx,on_priority);
}
bool syle_girq_nested_has_event(bool irq_active,unsigned id,unsigned cpu_count,guest_apic *apic){
 return syle::vm_runtime::girq_nested_has_event(irq_active,id,cpu_count,apic);
}
bool syle_girq_handoff(const struct syle_girq_handoff_ops *ops){
 return ops&&syle::vm_runtime::girq_handoff(*ops);
}
void syle_girq_watch_snapshot(const struct guest_apic *apic,uint8_t pic_irr,uint8_t pic_imr,
                              bool halted,bool pic_window,bool has_parked,bool parked,
                              bool has_nested,bool nested_halted,bool nested_if,
                              struct syle_diag_watch_view *out){
 if(apic&&out)syle::vm_runtime::girq_watch_snapshot(*apic,pic_irr,pic_imr,halted,pic_window,
  has_parked,parked,has_nested,nested_halted,nested_if,*out);
}
void syle_girq_deliver_pci_pt(const struct syle_girq_pci_pt_ops *ops){
 if(ops)syle::vm_runtime::girq_deliver_pci_pt(*ops);
}
}
