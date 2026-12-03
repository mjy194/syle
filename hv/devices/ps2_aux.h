#ifndef SYLE_HV_PS2_AUX_H
#define SYLE_HV_PS2_AUX_H
#include "../../hvpp/vm/devices/ps2.h"
/* Caller serializes access and supplies bounded relative motion (-128..128),
 * positive Y upward. No host input, IRQ routing, VMCS or global VM dependency.
 * Command replies replace the AUX queue; streaming packets require room for
 * three bytes. Existing rate/resolution/scaling flags retain their semantics. */
struct ps2_motion { uint8_t buttons; int dx,dy; };
static inline void ps2_aux_byte(struct ps2_controller_state *s,uint8_t byte){
 if(s->aux_count<sizeof s->aux)s->aux[s->aux_count++]=byte;
}
static inline void ps2_aux_packet(struct ps2_controller_state *s,const struct ps2_motion *r){
 int x=r->dx,y=r->dy;
 s->buttons=r->buttons&7;
 ps2_aux_byte(s,8|s->buttons|(x<0?16:0)|(y<0?32:0));
 ps2_aux_byte(s,x);ps2_aux_byte(s,y);
}
static inline void ps2_aux_command(struct ps2_controller_state *s,uint8_t command,const struct ps2_motion *motion){
 s->aux_at=s->aux_count=0;
 ps2_aux_byte(s,0xfa);
 if(s->parameter){
  if(s->parameter==0xe8)s->resolution=command&3;
  else s->rate=command;
  s->parameter=0;
  return;
 }
 switch(command){
 case 0xff: case 0xf6:
  s->streaming=s->remote=s->scaled=false;
  s->rate=100;s->resolution=2;
  if(command==0xff){ps2_aux_byte(s,0xaa);ps2_aux_byte(s,0);}
  break;
 case 0xf5: s->streaming=false;break;
 case 0xf4: s->streaming=true;break;
 case 0xf3: case 0xe8: s->parameter=command;break;
 case 0xf2: ps2_aux_byte(s,0);break;
 case 0xf0: s->remote=true;break;
 case 0xea: s->remote=false;break;
 case 0xeb:{struct ps2_motion zero={s->buttons,0,0};ps2_aux_packet(s,motion?motion:&zero);break;}
 case 0xe6: case 0xe7: s->scaled=command==0xe7;break;
 case 0xe9:
  ps2_aux_byte(s,(s->remote?64:0)|(s->streaming?32:0)|(s->scaled?16:0)|
               ((s->buttons&1)<<2)|((s->buttons&6)>>1));
  ps2_aux_byte(s,s->resolution);ps2_aux_byte(s,s->rate);break;
 default: s->aux[0]=0xfe;break;
 }
}
#endif
