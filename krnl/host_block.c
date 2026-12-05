#include "../include/syle/host_block.h"
#include "../include/syle/host_log.h"
#include "virtio_blk/ata_pio.h"
#include "virtio_blk/xhci_bot.h"

static bool boot_controller_latched;
static struct host_block_controller boot_controller_snapshot;

void host_block_register_boot_controller(const struct host_block_controller *controller){
 if(!controller)return;
 boot_controller_snapshot=*controller;
 boot_controller_latched=true;
}
void host_block_clear_boot_controller(void){
 boot_controller_latched=false;
 boot_controller_snapshot=(struct host_block_controller){0};
}

bool host_block_bind(struct host_block_binding *binding){
 if(!binding||binding->close||binding->store.sectors)return false;
 struct host_block_binding next={0};
 if(syle_ata_bind(&next.store))next.close=syle_ata_close;
 else{
  next.store=(struct vrw_store){0};
  if(!syle_xhci_bind(&next.store))return false;
  struct host_block_controller controller;
  if(syle_xhci_bound_bdf(&controller.bus,&controller.device,&controller.function))
   host_block_register_boot_controller(&controller);
  next.close=syle_xhci_close;next.usb=true;next.service=syle_xhci_service;
 }
 *binding=next;return true;
}
bool host_block_take(struct host_block_binding *destination,struct host_block_binding *source){
 if(!destination||!source||destination==source||
    destination->close||destination->store.sectors||destination->pending||destination->servicing||
    !source->close||!source->store.sectors||source->pending||source->servicing)return false;
 *destination=*source;*source=(struct host_block_binding){0};return true;
}
bool host_block_close(struct host_block_binding *binding){
 if(!binding||binding->pending||binding->servicing)return false;
 if(!binding->close)return !binding->store.sectors;
 if(!binding->close())return false;
 *binding=(struct host_block_binding){0};return true;
}
enum host_block_progress host_block_service(struct host_block_binding *binding,void (*work)(void*),void *context){
 if(!binding||!binding->close||!binding->service||binding->servicing||
    (binding->pending&&work)||(!work&&context))return HOST_BLOCK_REJECTED;
 if(!binding->pending&&!work)return HOST_BLOCK_DONE;
 binding->servicing=true;
 bool done=binding->service(work,context);
 binding->pending=!done;
 binding->servicing=false;
 return done?HOST_BLOCK_DONE:HOST_BLOCK_PENDING;
}

static void block_number(const char *key,uint64_t n){
 char buf[21];
 char *p=buf+sizeof buf;
 *--p=0;
 do{*--p=(char)('0'+n%10);n/=10;}while(n);
 log_text(key);log_text(p);
}
void host_block_report_cost(const struct host_block_binding *binding,uint64_t generation,uint64_t ticks){
 static const char *const name[]={"write","sync","log_write","log_sync"};
 if(!binding||!binding->close||!binding->usb)return;
 for(unsigned op=0;op<USB_BOT_OPERATIONS;op++){
  struct usb_bot_cost c;
  syle_xhci_take_cost(op,&c);
  if(!c.commands)continue;
  log_text("PERF.USB");
  block_number(" gen=",generation);block_number(" tsc=",ticks);
  log_text(" op=");log_text(name[op]);
  block_number(" n=",c.commands);block_number(" bytes=",c.bytes);
  block_number(" cbw=",c.cbw);block_number(" data=",c.data);block_number(" csw=",c.csw);
  block_number(" yielded=",c.yielded);block_number(" max=",c.longest);
  block_number(" tag=",c.slow_tag);block_number(" slow_bytes=",c.slow_bytes);
  block_number(" slow_cbw=",c.slow_cbw);block_number(" slow_data=",c.slow_data);
  if(op==USB_WRITE || op==USB_LOG_WRITE){
   block_number(" slow_empty_tsc=",c.slow_empty_tsc);
   block_number(" slow_seen_tsc=",c.slow_seen_tsc);
  }
  if(op==USB_WRITE){
   block_number(" barrier_write=",c.barrier_write_ticks);block_number(" read_drain=",c.read_drain_ticks);
  }
  block_number(" errors=",c.failures);log_text("\n");
 }
}
bool host_block_write_commands(const struct host_block_binding *binding,uint64_t *out){
 if(!binding||!binding->close||!binding->usb||!out)return false;
 *out=syle_xhci_write_commands();return true;
}
void host_block_report_failure(const struct host_block_binding *binding){
 if(binding&&binding->close&&binding->usb)syle_xhci_report_failure();
}
bool host_log_checkpoint(void){return syle_xhci_dump_log();}
bool host_log_failure_checkpoint(void){return syle_xhci_dump_failure_log();}
bool host_block_boot_controller(struct host_block_controller *out){
 struct host_block_controller next;
 if(!out)return false;
 if(boot_controller_latched){*out=boot_controller_snapshot;return true;}
 if(!syle_xhci_bound_bdf(&next.bus,&next.device,&next.function))return false;
 *out=next;return true;
}
