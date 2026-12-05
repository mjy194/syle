#include "../../include/syle/host_block.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../virtio_blk/xhci_bot.h"
#include "../../include/syle/host_log.h"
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
bool syle_ata_bind(struct vrw_store*s){ata_calls++;s->sectors=11;return ata_ok;}
bool syle_xhci_bind(struct vrw_store*s){usb_calls++;assert(!s->sectors);s->sectors=22;return usb_ok;}
bool syle_ata_close(void){closes++;ata_closes++;return close_ok;}
bool syle_xhci_close(void){closes++;usb_closes++;return close_ok;}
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
 assert(!host_block_bind(&binding)&&ata_calls==1&&usb_calls==1);
 assert(!binding.store.sectors&&!binding.close&&!binding.usb);
 ata_ok=true;assert(host_block_bind(&binding)&&binding.store.sectors==11&&!binding.usb);
 assert(!host_block_bind(&binding)&&ata_calls==2&&usb_calls==1);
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
 assert(host_block_bind(&binding)&&binding.usb&&binding.store.sectors==22&&controller_queries==queries+1);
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
 puts("host block: bind/close retry, deferred continuation, duplicate/reentrant rejection and drain-before-close PASS");
}
