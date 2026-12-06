#include "legacy_isa.h"
/* 16550 baud = 115200/divisor. Use half bits for 5-bit/1.5-stop
 * frames: delta PIT clocks * 230400 / (1193182 * divisor * half_bits).
 * No 128-bit division or unbounded product in the freestanding kernel. */
static uint64_t uart_period(const struct linux_uart*u){
 unsigned divisor=((unsigned)u->dlm<<8)|u->dll;
 unsigned data=5+(u->lcr&3);
 unsigned half_bits=2+2*data+((u->lcr&8)?2:0)+((u->lcr&4)?(data==5?3:4):2);
 return UINT64_C(1193182)*divisor*half_bits;
}
static bool uart_clock(struct lpd_domain*d,uint64_t delta){
 struct linux_uart*u=&d->uart.uart;uint64_t period=uart_period(u);
 if(!period||!u->rc||u->rx_idle==4){d->uart_fraction=0;return lurt_tick(&d->uart,0)==LURT_COMMITTED;}
 uint64_t need=(4-u->rx_idle)*period-d->uart_fraction;
 unsigned chars;
 if(delta>=need/230400+(need%230400!=0)){chars=4;d->uart_fraction=0;}
 else {uint64_t units=delta*230400+d->uart_fraction;chars=(unsigned)(units/period);d->uart_fraction=units%period;}
 return lurt_tick(&d->uart,chars)==LURT_COMMITTED;
}
static bool irq4(void*p,unsigned irq,bool level){auto*d=static_cast<lpd_domain*>(p);return d&&irq==4&&pm04_level4(&d->master,d->master.domain,level);}
void lpd_bind(struct lpd_domain*d){if(d){d->uart.irq_context=d;d->uart.sync_irq=irq4;}}
bool lpd_valid(const struct lpd_domain*d){
 if(!d||d->failed||d->master.quarantined||d->slave.failed||!d->uart.ready||d->uart.busy||d->uart.irq_context!=d||d->uart.sync_irq!=irq4||(d->replay_periodic?d->master.seen0>d->timer.edges:d->master.seen0!=d->timer.edges)||d->slave.master!=255)return false;
 
 uint64_t period=uart_period(&d->uart.uart);
 if((!period&&d->uart_fraction)||(period&&d->uart_fraction>=period)||(!d->uart.uart.rc&&d->uart_fraction))return false;
 if(!d->uart.irq_dirty&&d->master.level4!=linux_uart_irq_level(&d->uart.uart))return false;
 const struct lpic_chip*c=&d->slave.chip[0];if(c->phase||c->vector||c->cascade||c->started||c->aeoi)return false;
 
 struct pic_master_04 m=d->master;struct pit0 t=d->timer;struct linux_uart u=d->uart.uart;uint8_t v=0;
 return pm04_edges0(&m,m.domain,m.seen0)&&pit0_advance(&t,t.tick)&&linux_uart_access(&u,3,false,&v);
}
bool lpd_init_sources(struct lpd_domain*d,uint64_t domain,uint8_t sources){if(!d||!domain)return false;
 *d=lpd_domain{};pit0_init(&d->timer);lpic_init(&d->slave);if(!pm04_init_sources(&d->master,domain,0,false,sources)||!lurt_init(&d->uart,d,irq4))return false;
 return lpd_valid(d);}
bool lpd_init(struct lpd_domain*d,uint64_t domain){return lpd_init_sources(d,domain,17);}
static bool idle(const struct lpd_domain*d){return lpd_valid(d)&&!d->master.reserved.serial;}
static void commit(struct lpd_domain*d,const struct lpd_domain*n){*d=*n;lpd_bind(d);}
bool lpd_sync(struct lpd_domain*d){if(!idle(d))return false;
 struct lpd_domain n=*d;lpd_bind(&n);if(lurt_retry_irq(&n.uart)!=LURT_COMMITTED||!lpd_valid(&n))return false;
 commit(d,&n);return true;}
bool lpd_entry_ok(const struct lpd_domain*d,uint64_t flags){return lpd_valid(d)&&lpic_entry_ok(&d->slave,flags)&&!((d->master.phase||d->master.mask_pending)&&(flags&512))&&((d->master.imr&4)||d->master.mask_pending||d->slave.slave==255);}
/* The PIT owns elapsed periods until it can present an edge to the PIC.
 * Keep the normal single-bit PIC latch and its reservation protocol intact.
 * Cancel deferred edges when the periodic source is stopped or reprogrammed. */
static bool pit_edges(struct lpd_domain*d,uint64_t previous_edges){
 struct pic_master_04 *pic=&d->master;
 uint64_t edges=d->timer.edges;
 if(d->replay_periodic&&d->timer.running&&!d->timer.mode0&&!d->timer.mode4&&pic->initialized){
  if(pic->imr&1){
   /* Masked edges coalesce in IRR. Carry only the debt accumulated
    * while unmasked across a temporary mask during acknowledgement. */
   edges=pic->seen0+(edges-previous_edges);
  }else if(pic->seen0<edges){
   edges=pic->seen0+!(pic->irr&1);
  }
 }
 return pm04_edges0(pic,pic->domain,edges);
}
bool lpd_tick(struct lpd_domain*d,uint64_t tick){if(!idle(d))return false;
 struct lpd_domain n=*d;lpd_bind(&n);if(tick<n.timer.tick||!uart_clock(&n,tick-n.timer.tick)||!pit0_advance(&n.timer,tick)||!pit_edges(&n,d->timer.edges)||!lpd_sync(&n))return false;
 commit(d,&n);return true;}
bool lpd_pic_access(struct lpd_domain*d,unsigned port,bool write,uint8_t *value,uint64_t flags){
 if(!idle(d)||!value||!lpd_entry_ok(d,flags)||
    (port!=0x20&&port!=0x21&&port!=0xa0&&port!=0xa1))return false;
 struct lpd_domain n=*d;lpd_bind(&n);uint8_t v=*value;
 if(port<0xa0){
  if(write&&port==0x20&&v==17&&(flags&512))return false;
  if(!pm04_access(&n.master,port,write,&v,n.slave.slave==255))return false;
 }else if(!lpic_access(&n.slave,port,write,&v,flags))return false;
 if(!lpd_entry_ok(&n,flags))return false;
 commit(d,&n);if(!write)*value=v;return true;
}
bool lpd_pit_access(struct lpd_domain*d,uint64_t tick,unsigned port,bool write,uint8_t *value){
 if(!idle(d)||!value||(port!=0x40&&port!=0x43))return false;
 struct lpd_domain n=*d;lpd_bind(&n);uint8_t v=*value;
 if(!lpd_tick(&n,tick))return false;
 uint64_t before=n.timer.edges;
 if(!pit0_access(&n.timer,tick,port,write,&v)||!pit_edges(&n,before))return false;
 commit(d,&n);if(!write)*value=v;return true;
}
bool lpd_uart_access(struct lpd_domain*d,unsigned port,bool write,uint8_t *value){
 if(!idle(d)||!value||port<0x3f8||port>0x3ff)return false;
 struct lpd_domain n=*d;lpd_bind(&n);uint8_t v=*value;
 unsigned reg=port-0x3f8;
 if(!linux_uart_access(&n.uart.uart,reg,write,&v))return false;
 const struct linux_uart*old=&d->uart.uart;struct linux_uart*now=&n.uart.uart;
 bool dlab=!!(old->lcr&128);
 bool activity=reg==0&&!dlab&&((!write&&old->rc)||(write&&(old->mcr&16)));
 bool config=old->dll!=now->dll||old->dlm!=now->dlm||((old->lcr^now->lcr)&0x3f)||old->fcr!=now->fcr;
 bool reset_fifo=write&&reg==2&&(*value&2);
 if(activity||config||reset_fifo||!now->rc){n.uart_fraction=0;now->rx_idle=0;}
 if(lurt_retry_irq(&n.uart)!=LURT_COMMITTED||!lpd_valid(&n))return false;
 commit(d,&n);if(!write)*value=v;return true;
}
bool lpd_send(struct lpd_domain*d,uint8_t b,bool*accepted){if(!idle(d)||!accepted)return false;
 struct lpd_domain n=*d;lpd_bind(&n);bool a=false;if(lurt_receive(&n.uart,b,&a)!=LURT_COMMITTED)return false;
 n.uart_fraction=0;if(!lpd_valid(&n))return false;
 commit(d,&n);*accepted=a;return true;}
bool lpd_recv(struct lpd_domain*d,bool*available,uint8_t*byte){if(!idle(d)||!available||!byte)return false;
 struct lpd_domain n=*d;lpd_bind(&n);bool a=false;uint8_t b=0;if(lurt_pop_tx(&n.uart,&a,&b)!=LURT_COMMITTED||!lpd_valid(&n))return false;
 commit(d,&n);*available=a;*byte=b;return true;}
