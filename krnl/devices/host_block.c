#include "host_block_policy.h"
#include "../mem/memory.h"
#include "../../include/syle/host_memory.h"
#include "../../include/syle/host_log.h"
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

/* One serialized boot binding. Page-backed sparse overlay: bounded RAM,
 * never evicts to storage, and is independent of a movable binding struct. */
#define OVERLAY_PAGES 4096u
#define OVERLAY_SLOT_BITS 13u
#define OVERLAY_SLOTS (1u << OVERLAY_SLOT_BITS)
_Static_assert(OVERLAY_SLOTS == 2u * OVERLAY_PAGES,"overlay hash capacity");
static bool (*selected_close)(void);
static bool closing,native_closed;
struct overlay_slot { uint64_t key, pa; uint8_t present; };
static struct {
 struct vrw_store raw;
 unsigned pages;
 struct overlay_slot slots[OVERLAY_SLOTS];
} overlay;

static struct overlay_slot *overlay_lookup(uint64_t lba){
 const uint64_t key=(lba >> 3)+1u;
 unsigned index=(unsigned)((key*UINT64_C(11400714819323198485)) >> (64u-OVERLAY_SLOT_BITS));
 while(overlay.slots[index].key && overlay.slots[index].key!=key)
  index=(index+1u)&(OVERLAY_SLOTS-1u);
 return &overlay.slots[index];
}
static void sector_copy(uint8_t *out,const uint8_t *in){
 for(unsigned i=0;i<512u;i++)out[i]=in[i];
}
static bool overlay_read(void *ctx,uint64_t lba,uint8_t out[512]){
 if(ctx!=&overlay||!selected_close||closing||!out||lba>=overlay.raw.sectors)return false;
 const struct overlay_slot *slot=overlay_lookup(lba);
 const unsigned at=(unsigned)(lba&7u);
 if(!(slot->present&(1u<<at)))return overlay.raw.read(overlay.raw.ctx,lba,out);
 const uint8_t *page=paging_phys_to_virt(slot->pa);
 if(!page)return false;
 sector_copy(out,page+512u*at);return true;
}
static bool overlay_write(void *ctx,uint64_t lba,const uint8_t in[512]){
 if(ctx!=&overlay||!selected_close||closing||!in||lba>=overlay.raw.sectors)return false;
 struct overlay_slot *slot=overlay_lookup(lba);
 const unsigned at=(unsigned)(lba&7u);
 if(!slot->pa){
  if(overlay.pages==OVERLAY_PAGES)return false;
  const uint64_t pa=pmm_alloc_page();
  if(!pa)return false;
  slot->pa=pa;
  slot->key=(lba>>3)+1u;
  ++overlay.pages;
 }
 uint8_t *page=paging_phys_to_virt(slot->pa);
 if(!page)return false;
 sector_copy(page+512u*at,in);
 slot->present|=(uint8_t)(1u<<at);return true;
}
static bool overlay_flush(void *ctx){
 /* Writes are already visible in RAM; this mode makes no durability promise. */
 return ctx==&overlay&&selected_close&&!closing;
}
static bool close_selected(void){
 if(!selected_close)return true;
 closing=true;
 if(!native_closed){
  if(!selected_close())return false;
  native_closed=true;
 }
 for(unsigned i=0;i<OVERLAY_SLOTS;i++){
  struct overlay_slot *slot=&overlay.slots[i];
  if(slot->pa){
   if(!pmm_free_page(slot->pa))return false;
   *slot=(struct overlay_slot){0};
   --overlay.pages;
  }
 }
 overlay.raw=(struct vrw_store){0};
 selected_close=0;closing=false;native_closed=false;
 return true;
}

bool host_block_bind_selected(struct host_block_binding *binding,const struct host_block_policy *policy){
 if(!binding||binding->close||binding->store.sectors||binding->pending||binding->servicing||selected_close||
    !host_block_policy_valid(policy))
  return false;
 struct host_block_binding next={0};
 if(policy->transport==HOST_BLOCK_ATA){
  if(!syle_ata_bind(&next.store,policy))return false;
  next.close=syle_ata_close;
  struct host_block_controller controller={0,5,0};
  host_block_register_boot_controller(&controller);
 }else{
  if(!syle_xhci_bind(&next.store,policy))return false;
  struct host_block_controller controller;
  if(syle_xhci_bound_bdf(&controller.bus,&controller.device,&controller.function))
   host_block_register_boot_controller(&controller);
  next.close=syle_xhci_close;next.usb=true;next.service=syle_xhci_service;
 }
 selected_close=next.close;next.close=close_selected;
 if(!policy->persistent){
  overlay.raw=next.store;
  next.store=(struct vrw_store){&overlay,next.store.sectors,overlay_read,overlay_write,overlay_flush,0};
 }
 *binding=next;return true;
}

bool host_block_bind(struct host_block_binding *binding){
 static const struct host_block_policy policy={
  SYLE_PLATFORM_BLOCK_TRANSPORT,SYLE_PLATFORM_BLOCK_VIEW,
  SYLE_PLATFORM_BLOCK_BDF,SYLE_PLATFORM_BLOCK_PORT,SYLE_PLATFORM_BLOCK_SECTORS,
  SYLE_PLATFORM_BLOCK_FIRST,SYLE_PLATFORM_BLOCK_COUNT,
  SYLE_PLATFORM_BLOCK_GPT_LO,SYLE_PLATFORM_BLOCK_GPT_HI,SYLE_PLATFORM_BLOCK_PERSIST
 };
 return host_block_bind_selected(binding,&policy);
}
bool host_block_bind_or_probe_ata(struct host_block_binding *binding){
 if(SYLE_PLATFORM_BLOCK_TRANSPORT!=HOST_BLOCK_NONE)
  return host_block_bind(binding);
 uint64_t ata_sectors=0u;
 if(!syle_ata_probe_kvm_sectors(&ata_sectors))return false;
 const struct host_block_policy ata_pol={
  HOST_BLOCK_ATA,HOST_BLOCK_WHOLE,0x28u,0u,ata_sectors,0u,0u,0u,0u,true,
 };
 return host_block_bind_selected(binding,&ata_pol);
}
bool host_block_take(struct host_block_binding *destination,struct host_block_binding *source){
 if(!destination||!source||destination==source||
    destination->close||destination->store.sectors||destination->pending||destination->servicing||
    !source->close||!source->store.sectors||source->pending||source->servicing||
    (source->close==close_selected&&closing))return false;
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
    (binding->close==close_selected&&closing)||(binding->pending&&work)||(!work&&context))return HOST_BLOCK_REJECTED;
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
