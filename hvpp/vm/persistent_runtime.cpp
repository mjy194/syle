#include "persistent_runtime.hpp"
extern "C" {
#include "../../hv/arch/x86/vmx/io_instruction.h"
#include "../../hv/arch/x86/vmx/retire.h"
}
namespace syle::vm_runtime {
namespace {
struct platform_access_ctx { firmware_platform_control *control; host_block_binding *backing; uint64_t next_rip; vmx_retirement retirement; const syle_persistent_platform_io *io; };
bool platform_drain_cb(void *c) noexcept { auto *a = static_cast<platform_access_ctx *>(c); return a->io->drain(a->io->ctx); }
bool platform_flush_cb(void *c) noexcept { auto *a = static_cast<platform_access_ctx *>(c); return a->backing->store.flush && a->backing->store.flush(a->backing->store.ctx); }
bool platform_retire_cb(void *c) noexcept { auto *a = static_cast<platform_access_ctx *>(c); return vmx_retire(a->retirement.flags, a->retirement.blocking, a->next_rip, &a->control->failed, &a->control->busy, a->io->ctx, a->io->vmwrite); }
bool platform_io(firmware_platform_control &control, host_block_binding &backing, uint64_t *rax, uint16_t port, bool input, uint64_t next_rip, const syle_persistent_platform_io &io) noexcept {
 if (!io.vmread || !io.vmwrite) return false;
 platform_access_ctx access{&control, &backing, next_rip, {}, &io};
 if (!vmx_capture_quiet_retirement(&access.retirement, io.ctx, io.vmread)) return false;
 platform_control_ops ops{}; ops.context = &access; ops.flush = platform_flush_cb; ops.retire = platform_retire_cb; ops.drain = io.drain ? platform_drain_cb : nullptr;
 return platform_control_io(&control, port, input, rax, &ops);
}
}
bool persistent_init(host_block_binding &backing, vrwt &disk, vro_io io, const uint8_t *seed, size_t n, bool retain_backing, host_block_binding *boot_store, bool enable_deferred, const syle_persistent_block_ops &ops) noexcept {
 if (!seed || n != 64u * 1024u * 1024u || backing.pending || backing.servicing || !ops.init_disk) return false;
 if (!retain_backing) {
  if (boot_store && boot_store->store.sectors) { if (!ops.take || !ops.take(&backing, boot_store)) return false; }
  else { if (!ops.bind || !ops.bind(&backing)) return false; }
 }
 if (!ops.init_disk(&disk, io, backing.store)) return false;
 if (enable_deferred) disk.deferred = backing.service != nullptr;
 return true;
}
bool persistent_store_close(host_block_binding &backing, const syle_persistent_block_ops &ops) noexcept { return ops.close && ops.close(&backing); }
bool persistent_irq(bool legacy_ready, pic_master_04 *master, bool level, void *ioapic_ctx, bool (*ioapic_irq5)(void *, bool), bool (*pic_level5)(pic_master_04 *, uintptr_t, bool)) noexcept {
 if (ioapic_irq5 && !ioapic_irq5(ioapic_ctx, level)) return false;
 return legacy_ready && master && pic_level5 && pic_level5(master, master->domain, level);
}
bool persistent_busy(const host_block_binding &backing, const firmware_block_work *work, const vrwt *disk, const syle_persistent_work_ops &ops) noexcept {
 if (!work) return backing.pending || backing.servicing;
 return ops.busy && ops.busy(work, disk);
}
bool persistent_service(host_block_binding &backing, firmware_block_work *work, vrwt *disk, void (*job)(void *), void *job_ctx, const syle_persistent_work_ops &ops) noexcept {
 if (!work || !disk || !ops.service) return false;
 return ops.service(work, disk, &backing, job, job_ctx);
}
bool persistent_drain(host_block_binding &backing, firmware_block_work *work, vrwt *disk, void (*job)(void *), void *job_ctx, const syle_persistent_work_ops &ops) noexcept {
 while (persistent_busy(backing, work, disk, ops)) if (!persistent_service(backing, work, disk, job, job_ctx, ops)) return false;
 return true;
}
bool persistent_cpu_reset(firmware_platform_control &control, host_block_binding &backing, uint64_t *regs, uint64_t rip, uint64_t q, unsigned len, const syle_persistent_platform_io &io) noexcept {
 if (!platform_control_available(&control) || !len || len > 15u || rip > UINT64_MAX - len || !io.io_fetch || !io.vmread) return false;
 uint8_t b[15]{}; const size_t n = io.io_fetch(io.ctx, rip, b); const unsigned port = static_cast<unsigned>(q >> 16); uint64_t cs = 0;
 if (!io.vmread(io.ctx, 0x0802, &cs) || (cs & 3u) || !vmx_scalar_io_encoding(q, len, b, n) || (q & 7u) || (!(q & 64u) && static_cast<uint16_t>(regs[3]) != port)) return false;
 if (port != 0x64u && port != 0xcf9u) return false;
 return platform_io(control, backing, &regs[0], static_cast<uint16_t>(port), (q & 8u) != 0, rip + len, io);
}
bool persistent_cpu_config_probe(firmware_platform_control &control, host_block_binding &backing, uint64_t g[15], uint64_t rip, uint64_t q, unsigned len, const syle_persistent_platform_io &io) noexcept {
 if (!platform_control_available(&control) || !len || len > 15u || rip > UINT64_MAX - len || !io.io_fetch || !io.vmread) return false;
 uint8_t b[15]{}; const size_t n = io.io_fetch(io.ctx, rip, b); uint64_t cs = 0;
 if (!io.vmread(io.ctx, 0x0802, &cs) || (cs & 3u) || !vmx_scalar_io_encoding(q, len, b, n) || (q & 7u) || (q >> 16) != 0xcfbu || (!(q & 64u) && static_cast<uint16_t>(g[3]) != 0xcfbu)) return false;
 return platform_io(control, backing, &g[0], 0xcfbu, (q & 8u) != 0, rip + len, io);
}
}
extern "C" {
bool syle_persistent_init(host_block_binding *backing,vrwt *disk,vro_io io,const uint8_t *seed,size_t n,bool retain,host_block_binding *boot_store,bool deferred,const syle_persistent_block_ops *ops){
 return backing&&disk&&ops&&syle::vm_runtime::persistent_init(*backing,*disk,io,seed,n,retain,boot_store,deferred,*ops);
}
bool syle_persistent_store_close(host_block_binding *backing,const syle_persistent_block_ops *ops){
 return backing&&ops&&syle::vm_runtime::persistent_store_close(*backing,*ops);
}
bool syle_persistent_irq(bool ready,pic_master_04 *master,bool level,void *ctx,bool (*ioapic)(void *,bool),bool (*pic)(pic_master_04 *,uintptr_t,bool)){
 return syle::vm_runtime::persistent_irq(ready,master,level,ctx,ioapic,pic);
}
bool syle_persistent_busy(const host_block_binding *backing,const firmware_block_work *work,const vrwt *disk,const syle_persistent_work_ops *ops){
 return backing&&ops&&syle::vm_runtime::persistent_busy(*backing,work,disk,*ops);
}
bool syle_persistent_service(host_block_binding *backing,firmware_block_work *work,vrwt *disk,void (*job)(void *),void *ctx,const syle_persistent_work_ops *ops){
 return backing&&ops&&syle::vm_runtime::persistent_service(*backing,work,disk,job,ctx,*ops);
}
bool syle_persistent_drain(host_block_binding *backing,firmware_block_work *work,vrwt *disk,void (*job)(void *),void *ctx,const syle_persistent_work_ops *ops){
 return backing&&ops&&syle::vm_runtime::persistent_drain(*backing,work,disk,job,ctx,*ops);
}
bool syle_persistent_cpu_reset(firmware_platform_control *control,host_block_binding *backing,uint64_t *regs,uint64_t rip,uint64_t q,unsigned len,const syle_persistent_platform_io *io){
 return control&&backing&&regs&&io&&syle::vm_runtime::persistent_cpu_reset(*control,*backing,regs,rip,q,len,*io);
}
bool syle_persistent_cpu_config_probe(firmware_platform_control *control,host_block_binding *backing,uint64_t g[15],uint64_t rip,uint64_t q,unsigned len,const syle_persistent_platform_io *io){
 return control&&backing&&g&&io&&syle::vm_runtime::persistent_cpu_config_probe(*control,*backing,g,rip,q,len,*io);
}
}
