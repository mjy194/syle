#include "legacy_adapters.h"
#include "../legacy_disk_runtime.h"
extern "C" {
#include "../../../hv/core/firmware_vcpu.h"
#include "../../../hv/firmware_lint0_quiet.h"
#include "../../../hv/firmware_mmio_memory.h"
#include "state.h"
#include "pio_adapters.h"
}
bool syle_pic_route(struct firmware_vcpu_execution *cpu, struct vm_device_state *dev, const struct syle_pic_io *io,uint64_t primary_caps,bool intercept_db){
 if(cpu->legacy_pic.route_busy){cpu->legacy_pic.route_failed=true;return false;}
 if(cpu->legacy_pic.route_failed)return false;
 if(cpu->legacy_pic.active)return true;
 if(!dev->legacy_ready||!io->identity()||!flq_pic_quiet(&dev->pic)||!cpu->irq_session.ready||
 cpu->irq_session.failed||cpu->irq_session.busy||cpu->irq_session.active_attempt||cpu->irq_session.event.phase!=LEI_IDLE||
 !cpu->irq_session.owner.masked||cpu->irq_session.owner.pending||cpu->irq_session.owner.in_service||cpu->irq_session.owner.reserved||
 cpu->irq_window.armed||cpu->halt.halted||!lpd_valid(&dev->legacy)||dev->legacy.master.initialized||
 dev->legacy.master.irr||dev->legacy.master.isr||dev->legacy.master.reserved.serial)return false;
 /* ICW1 reinitializes the cold source-free master. Preserve the slave's live
  * masks/configuration; PIT and UART state remain in this same device domain. */
 struct lpic_state slave=dev->pic;slave.master=255;
 struct lpr_runtime runtime;
 struct fag_state apic=cpu->firmware_apic.device;
 if(!lpr_init(&runtime,&dev->legacy.master,primary_caps)||!fag_lint0_route_enable(&apic))return false;
 cpu->legacy_pic.route_busy=true;
 uint64_t bitmap;
 bool read_ok=io->rd(0x4004,&bitmap);
 if(!cpu->legacy_pic.route_busy)cpu->legacy_pic.route_failed=true;
 if(!read_ok||bitmap>UINT32_MAX||cpu->legacy_pic.route_failed){
  cpu->legacy_pic.route_busy=false;return false;
 }
 /* Route owns #DB/#BP policy and retains the #UD intercept. Preserve other
  * owners, including the debugger's #PF intercept and PFEC controls. */
 uint32_t exceptions=syle_ldr_pic_route_exceptions(bitmap,intercept_db);
 if(!io->write(0,0x4004,exceptions)||cpu->legacy_pic.route_failed||!cpu->legacy_pic.route_busy){
  cpu->legacy_pic.route_failed=true;cpu->legacy_pic.route_busy=false;return false;
 }
 dev->legacy.slave=slave;cpu->legacy_pic.runtime=runtime;
 cpu->firmware_apic.device=apic;
 cpu->legacy_pic.route_busy=false;
 /* Publish route ownership only after the VMCS update succeeds. */
 cpu->legacy_pic.active=true;
 io->log("OVMF.DISK PIC_ExtINT_route enabled old_APIC_timer_masked_no_pending1\n");return true;
}
bool syle_pic_entry_ok(const struct firmware_vcpu_execution *cpu, const struct vm_device_state *dev,uint64_t flags){
 return !cpu->legacy_pic.route_failed&&!cpu->legacy_pic.route_busy&&cpu->legacy_pic.active&&dev->legacy_ready&&!cpu->legacy_pic.runtime.failed&&
 cpu->firmware_apic.device.lint0_extint_routed&&!cpu->firmware_apic.device.lint0_extint_deasserted&&
 cpu->firmware_apic.device.apic.lvt[3]==0x700&&(cpu->firmware_apic.device.apic.irq.svr&0x100)&&
 cpu->irq_session.owner.masked&&!cpu->irq_session.owner.pending&&!cpu->irq_session.owner.in_service&&!cpu->irq_session.owner.reserved&&
 !cpu->irq_window.armed&&lpd_entry_ok(&dev->legacy,flags);
}
bool syle_pic_before(struct firmware_vcpu_execution *cpu, struct vm_device_state *dev, const struct syle_pic_io *io,bool*staged, bool admitted){
 struct lei_snapshot snap;uint32_t primary;uint64_t value;
 if(!admitted||!io->snapshot(&snap,&primary)||
 !lpr_before(&cpu->legacy_pic.runtime,&dev->legacy.master,&snap,0,io->read_field,io->write)||!io->rd(0x4002,&value))return false;
 cpu->legacy_pic.window=(value&4)!=0;
 *staged=cpu->legacy_pic.runtime.irq.event.phase==LEI_STAGED;
 if(!io->rd(0x4016,&value)||value!=(*staged?(UINT64_C(0x80000000)|cpu->legacy_pic.runtime.irq.event.vector):0))return false;
 return true;
}
bool syle_pic_after(struct firmware_vcpu_execution *cpu, struct vm_device_state *dev, const struct syle_pic_io *io, bool proven,uint32_t reason,uint32_t vector,bool*receipt, bool allow_irq5){
 bool staged=cpu->legacy_pic.runtime.irq.event.phase==LEI_STAGED;unsigned source=cpu->legacy_pic.runtime.irq.ticket.source;
 if(!lpr_after(&cpu->legacy_pic.runtime,&dev->legacy.master,proven?PMG_EXIT:PMG_UNKNOWN,reason,vector,0,io->write))return false;
 *receipt=staged;
 return syle_ldr_pic_after_check(staged, source, allow_irq5, &cpu->legacy_pic.irq5_receipts);
}
