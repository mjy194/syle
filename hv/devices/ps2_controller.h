#ifndef SYLE_HV_PS2_CONTROLLER_H
#define SYLE_HV_PS2_CONTROLLER_H
#include "ps2_aux.h"
/* Borrowed serialized callbacks; no reentry or Guest resume. read/write bridge
 * the current host controller; clear_irqs returns true when no route is active.
 * Access may consume input before a callback fails. Failure requires caller
 * quarantine, not replay. Instruction validation and retirement are external. */
struct ps2_controller_ops {
 void *ctx;
 uint8_t (*read)(void*,uint16_t);
 bool (*write)(void*,uint16_t,uint8_t);
 bool (*pointer_present)(void*);
 /* False leaves the supplied motion unchanged. */
 bool (*pointer_read)(void*,struct ps2_motion*);
 bool (*clear_irqs)(void*);
};
static inline bool ps2_host_mode(struct ps2_controller_state *s,const struct ps2_controller_ops *ops){
 return ops->write(ops->ctx,0x64,0x60)&&ops->write(ops->ctx,0x60,s->mode&0x74);
}
static inline uint8_t ps2_controller_status(const struct ps2_controller_state *s,const struct ps2_controller_ops *ops){
 if(s->reply_status)return s->reply_status|4;
 if(s->aux_count)return 0x25;
 return ops->read(ops->ctx,0x64);
}
static inline void ps2_controller_reply(struct ps2_controller_state *s,uint8_t byte,bool aux){
 s->reply=byte;s->reply_status=aux?0x21:1;
}
static inline void ps2_controller_aux(struct ps2_controller_state *s,const struct ps2_controller_ops *ops,uint8_t command){
 struct ps2_motion motion={s->buttons,0,0};
 if(command==0xeb&&!s->parameter)(void)ops->pointer_read(ops->ctx,&motion);
 ps2_aux_command(s,command,&motion);
}
static inline bool ps2_controller_access(struct ps2_controller_state *s,const struct ps2_controller_ops *ops,
 unsigned port,bool input,uint8_t *byte,uint64_t reference,bool observe){
 if(port!=0x60&&port!=0x64)return false;
 uint8_t value=*byte;
 if(!s->initialized){
  if(!ps2_host_mode(s,ops))return false;
  for(unsigned i=0;i<64&&(ops->read(ops->ctx,0x64)&1);i++)(void)ops->read(ops->ctx,0x60);
  s->initialized=true;
 }
 if(input){
  if(port==0x64)value=ps2_controller_status(s,ops);
  else{
   if(s->reply_status){value=s->reply;s->reply_status=0;}
   else if(s->aux_count){
    value=s->aux[s->aux_at++];
    if(!--s->aux_count)s->aux_at=0;
   }else{
    if(observe){
     if((ops->read(ops->ctx,0x64)&0x21)==1){
      s->key_reads++;
      s->last_key_ref=reference;
      s->key_pending=false;
     }
    }
    value=ops->read(ops->ctx,0x60);
   }
   if(!ops->clear_irqs(ops->ctx))return false;
   s->last_poll=0;
  }
  *byte=value;
 }else if(port==0x64){
  s->pending=0;
  switch(value){
  case 0x20:ps2_controller_reply(s,s->mode,false);break;
  case 0x60:case 0xd1:case 0xd2:case 0xd3:case 0xd4:s->pending=value;break;
  case 0xaa:s->mode|=4;ps2_controller_reply(s,0x55,false);break;
  case 0xa9:case 0xab:ps2_controller_reply(s,0,false);break;
  case 0xad:s->mode|=0x10;if(!ps2_host_mode(s,ops))return false;break;
  case 0xae:s->mode&=~0x10;if(!ps2_host_mode(s,ops))return false;break;
  case 0xa7:s->mode|=0x20;if(!ps2_host_mode(s,ops))return false;break;
  case 0xa8:s->mode&=~0x20;if(!ps2_host_mode(s,ops))return false;break;
  case 0xd0:ps2_controller_reply(s,s->output,false);break;
  default:break;
  }
 }else{
  switch(s->pending){
  case 0x60:s->mode=value;if(!ps2_host_mode(s,ops))return false;break;
  case 0xd1:s->output=value|1;break;
  case 0xd2:case 0xd3:ps2_controller_reply(s,value,s->pending==0xd3);break;
  default:
   if(s->pending==0xd4 && ops->pointer_present(ops->ctx)){ps2_controller_aux(s,ops,value);break;}
   if(s->pending==0xd4&&!ops->write(ops->ctx,0x64,0xd4))return false;
   if(!ops->write(ops->ctx,0x60,value))return false;
   break;
  }
  s->pending=0;
 }
 return true;
}
/* False means no sample was due and leaves levels untouched. Bits 0/1 request
 * keyboard/AUX interrupts before platform routing masks. interval/reference
 * use caller-defined matching units, with the existing unsigned time delta. */
static inline bool ps2_controller_poll(struct ps2_controller_state *s,const struct ps2_controller_ops *ops,
 uint64_t reference,uint64_t interval,bool observe,uint8_t *levels){
 if(!s->initialized||!(s->mode&3)||reference-s->last_poll<interval)return false;
 s->last_poll=reference;
 if(!s->aux_count&&!s->reply_status&&s->streaming&&!s->remote&&
    !(s->mode&0x20)&&ops->pointer_present(ops->ctx)){
  struct ps2_motion motion;
  if(ops->pointer_read(ops->ctx,&motion))ps2_aux_packet(s,&motion);
 }
 uint8_t status=ps2_controller_status(s,ops);
 if(observe){
  bool pending=!s->reply_status&&(status&0x21)==1;
  if(pending&&!s->key_pending)s->key_ready++;
  s->key_pending=pending;
 }
 *levels=0;
 for(unsigned device=0;device<2;device++)
  if((status&0x21)==(device?0x21:1)&&(s->mode&(1u<<device)))
   *levels|=1u<<device;
 return true;
}
#endif
