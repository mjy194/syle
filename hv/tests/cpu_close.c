#include "../core/firmware_cpu.h"
#include "../../hvpp/hv/host/host_parallel.h"
#include <assert.h>
#include <stdio.h>
struct fmp_cpu {struct firmware_cpu_session session;};
static bool owner_ok,detach_ok,close_ok,restore_ok;
static unsigned restores,closes,detaches;
bool lvb_is_owner(const struct lvb_context *c){(void)c;return owner_ok;}
static bool fmp_release_primary(struct fmp_cpu *ap){(void)ap;detaches++;return detach_ok;}
bool lvh_close(struct lvh_context *h){
 closes++;if(!close_ok)return false;
 h->cpu=(struct vmx_cpu_resource){0};h->vmcs=(struct vmx_vmcs_resource){0};h->ready=false;
 return true;
}
static uint64_t restore_cr4(uint64_t saved){restores++;return restore_ok?saved:saved^1;}
static bool test_owner(void *c){return lvb_is_owner(&((struct fmp_cpu *)c)->session.backend);}
static bool test_release(void *c){return fmp_release_primary(c);}
static bool test_close(void *c){return lvh_close(&((struct fmp_cpu *)c)->session.host);}
static bool test_reset(void *c){return firmware_cpu_reset_closed(&((struct fmp_cpu *)c)->session);}
static uint64_t test_restore(void *c,uint64_t saved){(void)c;return restore_cr4(saved);}
static bool fmp_close_ap(struct fmp_cpu *ap){
 const struct syle_hp_close_ops ops={ap,test_owner,test_release,test_close,test_restore,test_reset};
 return syle_hp_close_ap(ap->session.backend.bound,ap->session.host.cpu.active,
   &ap->session.control.vmxe_changed,ap->session.control.cr4,0,&ops);
}
static struct fmp_cpu ap;
static void setup(void){
 ap=(struct fmp_cpu){0};ap.session.backend.bound=true;
 ap.session.control.cr4=0x620;ap.session.control.vmxe_changed=true;
 owner_ok=detach_ok=close_ok=restore_ok=true;restores=closes=detaches=0;
}
int main(void){
 setup();owner_ok=false;
 assert(!fmp_close_ap(&ap)&&!restores&&!closes&&ap.session.control.vmxe_changed);
 setup();ap.session.host.cpu.active=true;detach_ok=false;
 assert(!fmp_close_ap(&ap)&&detaches==1&&!closes&&!restores);
 setup();close_ok=false;
 assert(!fmp_close_ap(&ap)&&!restores&&ap.session.control.vmxe_changed);
 setup();restore_ok=false;
 assert(!fmp_close_ap(&ap)&&restores==1&&ap.session.control.vmxe_changed);
 restore_ok=true;assert(fmp_close_ap(&ap)&&restores==2&&!ap.session.backend.bound);
 assert(fmp_close_ap(&ap)&&restores==2); /* Idempotent after reset. */
 setup();ap.session.control.vmxe_changed=false;
 assert(fmp_close_ap(&ap)&&!restores); /* Observing CR4 does not authorize restore. */
 puts("AP CPU close: owner/detach/close/CR4 failure retention, retry and explicit restore receipt PASS");
}
