#include "../../include/syle/host_block.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../devices/virtio_blk/xhci_bot.h"
#include "../devices/virtio_blk/ata_pio.h"
#include "../devices/mem_bridge.h"
#include "../../include/syle/host_log.h"
#ifdef __cplusplus
#include "../../include/krnl/mem.hpp"
#endif
static unsigned checkpoints,failure_checkpoints,failure_reports;
static bool checkpoint_ok;
static bool controller_ready;
static unsigned controller_queries;
bool syle_xhci_bound_bdf(uint8_t *bus,uint8_t *dev,uint8_t *fn){
 controller_queries++;*bus=7;*dev=31;*fn=6;return controller_ready;
}
bool syle_xhci_dump_log(void){checkpoints++;return checkpoint_ok;}
bool syle_xhci_dump_failure_log(void){failure_checkpoints++;return checkpoint_ok;}
void syle_xhci_report_failure(void){failure_reports++;}
static char log_buffer[4096];
static unsigned samples;
void log_text(const char *s){assert(strlen(log_buffer)+strlen(s)<sizeof log_buffer);strcat(log_buffer,s);}
void syle_xhci_take_cost(enum usb_bot_operation op,struct usb_bot_cost *out){
 samples++;*out=(struct usb_bot_cost){0};
 if(op==USB_WRITE)*out=(struct usb_bot_cost){.commands=2,.bytes=1024,.failures=1,.barrier_write_ticks=9};
}
uint64_t syle_xhci_write_commands(void){return 42;}
static unsigned ata_calls,usb_calls,closes,ata_closes,usb_closes;
static bool ata_ok,usb_ok,close_ok;
static bool service_done;
static unsigned services,works;
static void (*saved_work)(void*);
static void *saved_context;
static struct host_block_binding *active;
static void work(void *context){
 assert(context==active);
 works++;
 assert(host_block_service(active,0,0)==HOST_BLOCK_REJECTED);
 assert(!host_block_close(active));
}
bool syle_xhci_service(void (*fn)(void*),void *context){
 services++;
 if(fn){assert(!saved_work);saved_work=fn;saved_context=context;}
 if(service_done&&saved_work){saved_work(saved_context);saved_work=0;saved_context=0;}
 return !saved_work;
}
static const struct host_block_policy ata={
 .transport=HOST_BLOCK_ATA,.view=HOST_BLOCK_WHOLE,.bdf=0x28,.expected_sectors=11,.persistent=true,
};
static const struct host_block_policy usb={
 .transport=HOST_BLOCK_XHCI,.view=HOST_BLOCK_WHOLE,.bdf=0x7fe,.port=2,.expected_sectors=22,
 .gpt_id_lo=1,.persistent=true,
};
static unsigned raw_reads,raw_writes,raw_flushes,pages_live;
static uint8_t pages[4][4096];
static bool page_used[4];
uint64_t krnl_dev_alloc_page(void){
 for(unsigned i=0;i<4;i++)if(!page_used[i]){page_used[i]=true;++pages_live;return (i+1u)*4096u;}
 return 0;
}
int krnl_dev_free_page(uint64_t pa){
 assert(pa>=4096&&pa<=sizeof pages&&pa%4096==0&&page_used[pa/4096-1]);
 page_used[pa/4096-1]=false;--pages_live;return 1;
}
void *krnl_dev_phys_to_virt(uint64_t pa){
 assert(pa>=4096&&pa<=sizeof pages&&pa%4096==0&&page_used[pa/4096-1]);
 return pages[pa/4096-1];
}
static bool raw_read(void *ctx,uint64_t lba,uint8_t out[512]){
 assert(!ctx);++raw_reads;memset(out,(int)lba,512);return true;
}
static bool raw_write(void *ctx,uint64_t lba,const uint8_t in[512]){
 assert(!ctx&&lba<22u&&in[511]==0x90);++raw_writes;return true;
}
static bool raw_flush(void *ctx){assert(!ctx);++raw_flushes;return true;}
static uint8_t raw_batch_bytes[512u * 2u];
static struct vrw_batch raw_batch={.sectors=2,.bytes=raw_batch_bytes};

bool syle_ata_bind(struct vrw_store*s,const struct host_block_policy *p){
 assert(p->transport==HOST_BLOCK_ATA);ata_calls++;
 if(!ata_ok)return false;
 *s=(struct vrw_store){0,11,raw_read,raw_write,raw_flush,&raw_batch};
 return true;
}
bool syle_xhci_bind(struct vrw_store*s,const struct host_block_policy *p){
 assert(p->transport==HOST_BLOCK_XHCI&&p->bdf==usb.bdf&&p->port==usb.port);
 usb_calls++;assert(!s->sectors);
 if(!usb_ok)return false;
 *s=(struct vrw_store){0,22,raw_read,raw_write,raw_flush,&raw_batch};
 return true;
}
bool syle_ata_close(void){closes++;ata_closes++;return close_ok;}
bool syle_ata_probe_kvm_sectors(uint64_t *out){(void)out;return false;}
bool syle_xhci_close(void){closes++;usb_closes++;return close_ok;}

static void check_volatile(struct host_block_policy selection){
 struct host_block_binding b={0},moved={0};
 selection.persistent=false;
 const unsigned r=raw_reads,w=raw_writes,f=raw_flushes;
 assert(host_block_bind_selected(&b,&selection)&&!b.store.batch&&!pages_live);
 uint8_t buf[512];
 assert(b.store.read(b.store.ctx,1,buf)&&buf[511]==1&&raw_reads==r+1);
 memset(buf,0x90,sizeof buf);
 assert(b.store.write(b.store.ctx,1,buf)&&b.store.write(b.store.ctx,9,buf)&&pages_live==2);
 assert(host_block_take(&moved,&b));
 assert(moved.store.flush(moved.store.ctx)&&raw_flushes==f);
 assert(moved.store.read(moved.store.ctx,9,buf)&&buf[511]==0x90);
 assert(moved.store.read(moved.store.ctx,1,buf)&&buf[511]==0x90&&raw_reads==r+1);
 assert(moved.store.read(moved.store.ctx,2,buf)&&buf[511]==2&&raw_reads==r+2);
 assert(!moved.store.read(moved.store.ctx,moved.store.sectors,buf));
 assert(raw_writes==w&&host_block_close(&moved)&&!pages_live);
 assert(host_block_bind_selected(&b,&selection));
 assert(b.store.read(b.store.ctx,1,buf)&&buf[511]==1&&raw_reads==r+3);
 assert(host_block_close(&b)&&raw_writes==w&&raw_flushes==f);
}
int main(void){
 struct host_block_controller controller={1,2,3};
 assert(!host_block_boot_controller(0)&&!controller_queries);
 assert(!host_block_boot_controller(&controller));
 assert(controller.bus==1&&controller.device==2&&controller.function==3);
 controller_ready=true;assert(host_block_boot_controller(&controller));
 assert(controller.bus==7&&controller.device==31&&controller.function==6);
 const struct host_block_controller boot={9,8,1};
 unsigned queries=controller_queries;
 host_block_register_boot_controller(&boot);
 host_block_register_boot_controller(0);
 assert(host_block_boot_controller(&controller)&&controller_queries==queries);
 assert(controller.bus==9&&controller.device==8&&controller.function==1);
 host_block_clear_boot_controller();
 assert(host_block_boot_controller(&controller)&&controller_queries==queries+1);
 assert(controller.bus==7&&controller.device==31&&controller.function==6);
 struct host_block_binding binding={0};
 assert(!host_block_bind(0)&&!host_block_close(0));
 assert(host_block_close(&binding)&&!closes);
 assert(!host_block_bind(&binding)&&!ata_calls&&!usb_calls);
 assert(!host_block_bind_selected(&binding,&ata)&&ata_calls==1&&!usb_calls);
 assert(!binding.store.sectors&&!binding.close&&!binding.usb);
 ata_ok=true;assert(host_block_bind_selected(&binding,&ata)&&binding.store.sectors==11&&!binding.usb);
 assert(!host_block_bind_selected(&binding,&usb)&&ata_calls==2&&!usb_calls);
 uint8_t written[512];memset(written,0x90,sizeof written);
 assert(binding.store.batch==&raw_batch&&binding.store.write(binding.store.ctx,1,written)&&
        binding.store.flush(binding.store.ctx)&&raw_writes==1&&raw_flushes==1);
 assert(host_block_service(&binding,work,&binding)==HOST_BLOCK_REJECTED&&!services);
 uint64_t count=123;
 host_block_report_cost(&binding,7,8);
 assert(!samples&&!log_buffer[0]);
 assert(!host_block_write_commands(&binding,&count)&&count==123);
 host_block_report_failure(&binding);assert(!failure_reports);
 assert(!host_block_close(&binding)&&closes==1&&binding.store.sectors==11&&binding.close);
 close_ok=true;assert(host_block_close(&binding)&&closes==2&&!binding.close&&!binding.store.sectors);
 assert(host_block_close(&binding)&&closes==2);
 assert(ata_closes==2&&!usb_closes);
 ata_ok=false;usb_ok=true;queries=controller_queries;
 assert(host_block_bind_selected(&binding,&usb)&&binding.usb&&binding.store.sectors==22&&controller_queries==queries+1);
 controller_ready=false; /* Closing the native driver may invalidate the live BDF. */
 queries=controller_queries;
 assert(host_block_boot_controller(&controller)&&controller_queries==queries);
 assert(controller.bus==7&&controller.device==31&&controller.function==6);
 /* Early binding transfers as a unit, with no reopened device. */
 struct host_block_binding moved={0};
 struct host_block_binding original=binding;
 assert(!host_block_take(0,&binding)&&!host_block_take(&moved,0));
 assert(!host_block_take(&binding,&binding));
 binding.pending=true;assert(!host_block_take(&moved,&binding)&&binding.pending&&!moved.close);
 binding.pending=false;binding.servicing=true;
 assert(!host_block_take(&moved,&binding)&&binding.servicing&&!moved.close);
 binding.servicing=false;moved=original;
 assert(!host_block_take(&moved,&binding)&&!memcmp(&moved,&original,sizeof moved));
 moved=(struct host_block_binding){0};
 assert(host_block_take(&moved,&binding)&&!memcmp(&moved,&original,sizeof moved));
 assert(!binding.close&&!binding.store.sectors&&!binding.service&&!binding.store.ctx);
 assert(!host_block_take(&binding,&binding));
 active=&moved;
 host_block_report_cost(active,7,8);
 assert(samples==USB_BOT_OPERATIONS);
 assert(strstr(log_buffer,"PERF.USB gen=7 tsc=8 op=write n=2 bytes=1024"));
 assert(strstr(log_buffer," barrier_write=9 read_drain=0 errors=1\n"));
 assert(!strstr(log_buffer,"op=sync"));
 assert(host_block_write_commands(active,&count)&&count==42);
 host_block_report_failure(active);assert(failure_reports==1);
 assert(!host_log_checkpoint()&&checkpoints==1&&!failure_checkpoints);
 assert(!host_log_failure_checkpoint()&&failure_checkpoints==1&&checkpoints==1);
 checkpoint_ok=true;
 assert(host_log_checkpoint()&&host_log_failure_checkpoint());
 assert(checkpoints==2&&failure_checkpoints==2);
 assert(host_block_service(active,0,0)==HOST_BLOCK_DONE&&!services);
 assert(host_block_service(active,work,active)==HOST_BLOCK_PENDING&&services==1&&!works);
 assert(host_block_service(active,work,active)==HOST_BLOCK_REJECTED&&services==1);
 assert(!host_block_close(active)&&!usb_closes);
 assert(host_block_service(active,0,&binding)==HOST_BLOCK_REJECTED&&services==1);
 assert(saved_context==active);
 assert(host_block_service(active,0,0)==HOST_BLOCK_PENDING&&services==2);
 service_done=true;
 assert(host_block_service(active,0,0)==HOST_BLOCK_DONE&&services==3&&works==1);
 assert(!active->pending&&!active->servicing);
 assert(host_block_service(active,0,0)==HOST_BLOCK_DONE&&services==3);
 assert(host_block_service(active,work,active)==HOST_BLOCK_DONE&&works==2);
 close_ok=false;assert(!host_block_close(&moved)&&moved.usb&&moved.store.sectors==22);
 close_ok=true;assert(host_block_close(&moved)&&!moved.usb&&!moved.close);
 assert(ata_closes==2&&usb_closes==2);
 assert(host_block_boot_controller(&controller)&&controller_queries==queries);
 assert(controller.bus==7&&controller.device==31&&controller.function==6);
 host_block_clear_boot_controller();
 assert(!host_block_boot_controller(&controller)&&controller_queries==queries+1);
 assert(controller.bus==7&&controller.device==31&&controller.function==6);
 assert(host_block_service(active,work,active)==HOST_BLOCK_REJECTED);
 host_block_report_cost(active,9,10);
 assert(samples==USB_BOT_OPERATIONS&&!host_block_write_commands(active,&count));
 host_block_report_failure(active);assert(failure_reports==1);
 ata_ok=true;usb_ok=true;
 check_volatile(ata);check_volatile(usb);
 puts("host block: explicit selection, read-after-write overlay, persistent mock, bind/close and continuation PASS");
}
