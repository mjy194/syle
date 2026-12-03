#include "../../hvpp/vm/devices/ps2_controller.h"
#include <assert.h>
#include <stdio.h>
struct source {unsigned reads,motions;uint8_t status;};
static uint8_t read_source(void *ctx,uint16_t port){struct source*s=ctx;assert(port==0x64);s->reads++;return s->status;}
static bool present(void *ctx){(void)ctx;return true;}
static bool motion(void *ctx,struct ps2_motion *out){struct source*s=ctx;s->motions++;*out=(struct ps2_motion){1,2,3};return true;}
int main(void){
 struct ps2_controller_state a,b;ps2_controller_reset(&a);ps2_controller_reset(&b);
 struct source one={.status=1},two={.status=0};
 struct ps2_controller_ops first={.ctx=&one,.read=read_source,.pointer_present=present,.pointer_read=motion},second=first;
 second.ctx=&two;
 uint8_t levels=0xaa;
 assert(!ps2_controller_poll(&a,&first,100,10,true,&levels)&&levels==0xaa&&!one.reads);
 a.initialized=b.initialized=true;a.mode=b.mode=3;
 assert(ps2_controller_poll(&a,&first,100,10,true,&levels)&&levels==1&&a.key_ready==1);
 assert(!ps2_controller_poll(&a,&first,109,10,true,&levels)&&one.reads==1);
 assert(ps2_controller_poll(&a,&first,110,10,true,&levels)&&a.key_ready==1);
 assert(ps2_controller_poll(&b,&second,100,10,true,&levels)&&!levels&&!b.key_ready);
 a.streaming=true;
 assert(ps2_controller_poll(&a,&first,120,10,true,&levels)&&levels==2&&one.motions==1&&a.aux_count==3);
 assert(ps2_controller_poll(&a,&first,130,10,true,&levels)&&levels==2&&one.motions==1);
 a.reply_status=1;a.reply=0xfa;
 assert(ps2_controller_poll(&a,&first,140,10,true,&levels)&&levels==1&&one.motions==1);
 a.reply_status=a.aux_count=0;a.remote=true;
 assert(ps2_controller_poll(&a,&first,150,10,false,&levels)&&levels==1&&one.motions==1);
 a.remote=false;a.mode=0x23;
 assert(ps2_controller_poll(&a,&first,160,10,true,&levels)&&one.motions==1);
 a.mode=0;levels=0xaa;
 assert(!ps2_controller_poll(&a,&first,170,10,true,&levels)&&levels==0xaa);
 puts("PS/2 poll: time gate, independent sources, queue backpressure, reply priority and device IRQ levels PASS");
}
