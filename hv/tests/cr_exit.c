#include "../../hvpp/vm/cr_exit.h"
#include "../firmware_cpu_mode.h"
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "../../hvpp/vm/bsp_exits.h"
static struct {
 struct {struct cpu_control_state mode;bool native_paging;
  struct {bool ready;struct {bool in_service,pending;} owner;} irq_session;
 } bsp;
} firmware_vm;
static struct {struct {struct {struct {uint64_t cr0_fixed0,cr4_fixed1;} caps;} host;} bsp;} host_pool;
static struct {uint64_t basic_edx;} cpu;
static uint64_t regs[16],last_rip;
static unsigned commits,writes,cr8_calls,failures,reads,fail_read;
static bool encoding_ok,register_ok,mode_ok,commit_ok,write_ok,identity_ok,bad_readback;
static void log_text(const char *s){(void)s;}
static void log_hex(uint64_t x){(void)x;}
static bool reg_read(unsigned r,uint64_t *v){*v=regs[r];return register_ok;}
static bool reg_write(unsigned r,uint64_t v){if(!register_ok)return false;regs[r]=v;return true;}
static bool disk_cr_encoding(uint64_t rip,uint64_t q,unsigned len){(void)rip;(void)q;(void)len;return encoding_ok;}
static bool irq_identity(void){return identity_ok;}
static bool fboot_cr_encoding(uint64_t q,unsigned len,const uint8_t *b,size_t n){(void)q;(void)len;(void)b;return n&&encoding_ok;}
static void io_instruction_diag(uint64_t rip){(void)rip;}
static size_t io_instruction_fetch(uint64_t rip,uint8_t *b){(void)rip;b[0]=0x0f;return 1;}
static bool rd(unsigned field,uint64_t *v){
 if(++reads==fail_read)return false;
 switch(field){
 case 0x6800:*v=firmware_vm.bsp.mode.cr0;break;
 case 0x6804:*v=firmware_vm.bsp.mode.cr4|0x2000;if(bad_readback&&commits)*v^=8;break;
 case 0x6004:*v=firmware_vm.bsp.mode.cr0;break;
 case 0x6006:*v=firmware_vm.bsp.mode.cr4;break;
 case 0x6000:*v=UINT64_MAX;break;
 case 0x6002:*v=UINT64_MAX;break;
 default:assert(0);
 }return true;
}
static bool wr(unsigned field,uint64_t value){
 writes++;assert(field==0x681e||field==0x6802);
 if(!write_ok)return false;
 if(field==0x681e)last_rip=value;
 return true;
}
static bool mode_commit_failed(void){failures++;return false;}
static bool de_mode_write(const struct cpu_control_state *s,enum fcm_register r,uint64_t v,struct cpu_control_state *n){
 *n=*s;if(!mode_ok)return false;
 switch(r){case FCM_CR0:n->cr0=v;break;case FCM_CR3:n->cr3=v;break;case FCM_CR4:n->cr4=v;break;default:assert(0);}
 return true;
}
static bool commit_mode(const struct cpu_control_state *n){commits++;if(!commit_ok)return false;firmware_vm.bsp.mode=*n;return true;}
static bool irq_cr8_access(uint64_t rip,uint64_t q,unsigned len,uint64_t flags,uint64_t blocking,uint64_t pending,uint32_t vector){
 assert(rip==0x1000&&(q&15)==8&&len==3&&flags==0x302&&!blocking&&!pending&&!vector);cr8_calls++;return commit_ok;
}
#ifdef SYLE_WINDOWS_GUEST
static uint64_t x86_flat_user_next_ip(uint64_t cs,uint64_t ar,uint64_t ip){(void)cs;(void)ar;return ip;}
#endif
static bool firmware_cr_exit(const struct firmware_exit_frame *f){
 const struct syle_cr_ops ops={
#ifdef SYLE_WINDOWS_GUEST
  .windows=true,.next_ip=x86_flat_user_next_ip,
#endif
  .native_paging=firmware_vm.bsp.native_paging,.irq_ready=firmware_vm.bsp.irq_session.ready,
  .irq_in_service=firmware_vm.bsp.irq_session.owner.in_service,.irq_pending=firmware_vm.bsp.irq_session.owner.pending,
  .cr0_fixed0=host_pool.bsp.host.caps.cr0_fixed0,.cr4_fixed1=host_pool.bsp.host.caps.cr4_fixed1,.host_edx=cpu.basic_edx,
  .cr8=irq_cr8_access,.encoding=disk_cr_encoding,.reg_read=reg_read,.reg_write=reg_write,
  .identity=irq_identity,.boot_encoding=fboot_cr_encoding,.fetch=io_instruction_fetch,.diag=io_instruction_diag,
  .read=rd,.write=wr,.commit_failed=mode_commit_failed,.mode_write=de_mode_write,.commit=commit_mode,
  .trace_text=log_text,.trace_hex=log_hex,
 };
 return syle_cr_exit(&firmware_vm.bsp.mode,f,&ops);
}
static struct firmware_exit_frame reset(void){
 memset(&firmware_vm,0,sizeof firmware_vm);memset(regs,0,sizeof regs);
 firmware_vm.bsp.mode.ia32e=true;firmware_vm.bsp.mode.cr0=0x11;firmware_vm.bsp.mode.cr3=0x2000;
 firmware_vm.bsp.irq_session.ready=true;
 encoding_ok=register_ok=mode_ok=commit_ok=write_ok=identity_ok=true;bad_readback=false;
 commits=writes=cr8_calls=failures=reads=fail_read=0;last_rip=0;
 return (struct firmware_exit_frame){.rip=0x1000,.len=3,.q=0x13,.flags=0x202};
}
int main(void){
 struct firmware_exit_frame f=reset();assert(firmware_cr_exit(&f)&&regs[0]==0x2000&&last_rip==0x1003);
 f=reset();f.q=3;regs[0]=0x5000;assert(firmware_cr_exit(&f)&&firmware_vm.bsp.mode.cr3==0x5000&&last_rip==0x1003);
 f=reset();f.flags|=0x100;assert(!firmware_cr_exit(&f)&&!writes);
 f.q=8;assert(firmware_cr_exit(&f)&&cr8_calls==1&&!writes);commit_ok=false;assert(!firmware_cr_exit(&f));
 f=reset();f.q=0x10000;assert(!firmware_cr_exit(&f)&&!writes);
 f=reset();f.len=0;assert(!firmware_cr_exit(&f)&&!writes);
 f=reset();f.rip=UINT64_MAX;assert(!firmware_cr_exit(&f)&&!writes);
 f=reset();encoding_ok=false;assert(!firmware_cr_exit(&f)&&!writes);
 f=reset();register_ok=false;assert(!firmware_cr_exit(&f)&&!writes);
 f=reset();write_ok=false;assert(!firmware_cr_exit(&f)&&failures==1&&!last_rip);
 f=reset();f.q=0;regs[0]=0x22;commit_ok=false;assert(!firmware_cr_exit(&f)&&!writes&&firmware_vm.bsp.mode.cr0==0x11);
 f=reset();f.q=0;regs[0]=0x22;mode_ok=false;assert(!firmware_cr_exit(&f)&&!commits&&!writes);
 f=reset();f.q=4;regs[0]=8;assert(firmware_cr_exit(&f)&&firmware_vm.bsp.mode.cr4==8&&last_rip==0x1003);
 for(unsigned i=1;i<=8;i++){
  f=reset();f.q=4;regs[0]=8;fail_read=i;assert(!firmware_cr_exit(&f)&&!last_rip);
  if(i<=6)assert(!commits);else assert(commits==1&&failures==1&&firmware_vm.bsp.mode.cr4==8);
 }
 f=reset();f.q=4;regs[0]=8;bad_readback=true;assert(!firmware_cr_exit(&f)&&failures==1&&!last_rip);
 puts("CR exit: actual handler read/write, CR8 admission, DE readback and commit failures PASS");
}
