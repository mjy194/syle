#include "../../hvpp/vm/devices/hpet.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct hpet_device timer;
static struct hpet_delivery delivery;
struct pic_master_04 {unsigned domain;};
struct ioapic {unsigned id;};
static struct pic_master_04 pic={.domain=7};
static struct ioapic io;
static unsigned calls, fail_at, reenter_at;
static bool pulse(void *);
static bool step(void){
 calls++;
 if(calls==reenter_at)
  assert(!hpet_poll_deliver(&timer,&delivery,100,0,pulse));
 return calls!=fail_at;
}
static bool ioapic_set_irq(struct ioapic *controller,unsigned pin,bool high){
 assert(controller==&io);
 assert(pin==3&&high==(calls==0));return step();
}
static bool pm04_pulse3(struct pic_master_04 *controller,unsigned domain){
 assert(controller==&pic&&domain==7&&calls==2);return step();
}
#include "../../hvpp/boot/hpet_runtime.h"
struct firmware_hpet_route { struct ioapic *ioapic; struct pic_master_04 *pic; struct hpet_delivery *delivery; };
static bool hd_ioapic(void *c,unsigned pin,bool high){return ioapic_set_irq(((struct firmware_hpet_route*)c)->ioapic,pin,high);}
static bool hd_pic(void *c){struct pic_master_04 *p=((struct firmware_hpet_route*)c)->pic;return pm04_pulse3(p,p->domain);}
static bool firmware_hpet_pulse(void *context){
 struct firmware_hpet_route *route=context;
 struct syle_hpet_pulse_io io={route,hd_ioapic,hd_pic};
 return syle_hpet_pulse(route->delivery,&io);
}
static bool pulse(void *context){
 struct firmware_hpet_route route={&io,&pic,context?context:&delivery};
 return firmware_hpet_pulse(&route);
}
static void setup(void){
 hpet_init(&timer,true);delivery=(struct hpet_delivery){0};
 calls=fail_at=reenter_at=0;
 uint64_t v=4;assert(hpet_access(&timer,0,0x100,4,true,&v));
 v=100;assert(hpet_access(&timer,0,0x108,4,true,&v));
 v=1;assert(hpet_access(&timer,0,0x10,4,true,&v));
}
int main(void){
 setup();
 assert(hpet_poll_deliver(&timer,&delivery,99,0,pulse)&&!calls);
 assert(hpet_poll_deliver(&timer,&delivery,100,0,pulse)&&calls==3);
 assert(!delivery.pending&&!delivery.failed&&!delivery.busy);
 assert(hpet_poll_deliver(&timer,&delivery,100,0,pulse)&&calls==3);
 for(unsigned stage=1;stage<=3;stage++){
  setup();fail_at=stage;
  assert(!hpet_poll_deliver(&timer,&delivery,100,0,pulse));
  assert(calls==stage&&delivery.pending&&delivery.failed&&!delivery.busy);
  struct hpet_device retained=timer;
  assert(!hpet_poll_deliver(&timer,&delivery,UINT64_C(1)<<40,0,pulse));
  assert(calls==stage&&!memcmp(&retained,&timer,sizeof timer));
 }
 for(unsigned stage=1;stage<=3;stage++){
  setup();reenter_at=stage;
  assert(!hpet_poll_deliver(&timer,&delivery,100,0,pulse));
  assert(calls==stage&&delivery.failed&&delivery.pending&&!delivery.busy);
  assert(!hpet_poll_deliver(&timer,&delivery,100,0,pulse)&&calls==stage);
 }
 setup();assert(!hpet_poll_deliver(&timer,&delivery,100,0,0));
 assert(delivery.failed&&!delivery.pending&&!calls&&timer.irq.deadline==100);
 setup();timer.started=200;
 assert(!hpet_poll_deliver(&timer,&delivery,199,0,pulse));
 assert(delivery.failed&&!delivery.pending&&!calls);
 setup();struct hpet_device other=timer;struct hpet_delivery other_delivery={0};
 fail_at=1;assert(!hpet_poll_deliver(&timer,&delivery,100,0,pulse));
 calls=fail_at=0;
 assert(hpet_poll_deliver(&other,&other_delivery,100,&other_delivery,pulse)&&calls==3);
 assert(delivery.failed&&delivery.pending&&!other_delivery.failed&&!other_delivery.pending);
 puts("HPET delivery: exact routing, partial failure retention, no replay and reentry PASS");
}
