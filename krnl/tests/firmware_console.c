#include "../../hvpp/vm/devices/pci_serial.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static bool fail;static uint64_t savedrip;
static bool wr(void*x,uint32_t f,uint64_t v){(void)x;assert(f==0x681e);savedrip=v;return !fail;}
static void cfg(struct fcon_state*s,unsigned o,unsigned w,uint64_t v){assert(fcon_config(s,o,w,false,&v));}
static uint64_t rd(struct fcon_state*s,unsigned o,unsigned w){uint64_t v=~0ULL;assert(fcon_config(s,o,w,true,&v));return v;}
static bool io(struct fcon_state*s,uint64_t*g,unsigned r,bool input,bool*emit,uint8_t*b){g[3]=s->bar+r;uint8_t op=input?0xec:0xee;return fcon_io(s,g,0x1000,(g[3]<<16)|(input?8:0),1,&op,1,0,wr,emit,b);}
struct reentry {struct fcon_state *device;unsigned kind,calls;};
static bool recurse(void *context,uint32_t field,uint64_t value){
 struct reentry *r=context;(void)value;assert(field==0x681e);r->calls++;
 assert(r->calls==1);
 uint64_t g[15]={'R'},v=0xd001;g[3]=r->device->bar;
 uint8_t op=0xee,byte=0;bool emitted=false;
 switch(r->kind){
 case 0:assert(!fcon_io(r->device,g,0x2000,g[3]<<16,1,&op,1,context,recurse,&emitted,&byte));break;
 case 1:assert(!fcon_receive(r->device,42));break;
 case 2:assert(!fcon_config(r->device,16,4,false,&v));break;
 case 3:assert(!fcon_config_commit(r->device,16,4,false,&v,0x2000,1,context,recurse));break;
 }
 return true; /* The outer operation must notice the nested failure itself. */
}
static void commit_tests(void){
 for(unsigned config=0;config<2;config++)for(unsigned kind=0;kind<4;kind++){
  struct fcon_state s={.bar=0xc000,.command=1,.uart={.lcr=3}};struct reentry r={&s,kind,0};
  uint64_t g[15]={config?0xd001:'X'};g[3]=s.bar;uint8_t op=0xee,byte=77;bool emit=true;
  if(config)assert(!fcon_config_commit(&s,16,4,false,&g[0],0x1000,1,&r,recurse));
  else assert(!fcon_io(&s,g,0x1000,g[3]<<16,1,&op,1,&r,recurse,&emit,&byte));
  assert(s.failed&&!s.busy&&r.calls==1&&s.bar==0xc000&&!s.received&&!s.writes&&!s.uart.tc);
  assert(g[0]==(config?0xd001:'X')&&byte==77&&emit);
  assert(!fcon_config_commit(&s,16,4,false,&g[0],0x1000,1,&r,recurse)&&r.calls==1);
 }
 struct fcon_state s={.bar=0xc000,.command=1};uint64_t v=0xd001;
 fail=true;assert(!fcon_config_commit(&s,16,4,false,&v,0x1000,1,0,wr));
 assert(s.failed&&!s.busy&&s.bar==0xc000&&v==0xd001);fail=false;
 s=(struct fcon_state){.bar=0xc000,.command=1};
 assert(fcon_config_commit(&s,16,4,false,&v,0x1000,1,0,wr)&&s.bar==0xd000&&!s.busy);
 v=UINT64_MAX;assert(fcon_config_commit(&s,16,4,true,&v,0x1000,1,0,wr)&&v==0xd001);
}
int main(void){commit_tests();struct fcon_state s={0};uint64_t g[15]={0};bool emit;uint8_t b;
 assert(rd(&s,0,4)==0x00021b36);assert(rd(&s,8,4)==0x07000200);
 cfg(&s,16,4,~0u);assert(rd(&s,16,4)==0xfffffff9);assert(!fcon_port(&s,0xc000));
 cfg(&s,16,4,0xc001);cfg(&s,4,2,7);assert(rd(&s,4,2)%65536==1);assert(fcon_port(&s,0xc007)&&!fcon_port(&s,0xc008));
 g[0]=3;assert(io(&s,g,3,false,&emit,&b)&&!emit);
 for(unsigned v=0;v<256;v++){g[0]=v;assert(io(&s,g,0,false,&emit,&b)&&emit&&b==v&&savedrip==0x1001);assert(fcon_receive(&s,(uint8_t)v));g[0]=0x123400;assert(io(&s,g,5,true,&emit,&b)&&(g[0]&1));assert(io(&s,g,0,true,&emit,&b)&&g[0]==(0x123400|v));}
 assert(fcon_receive(&s,42));struct fcon_state old=s;assert(!fcon_receive(&s,43)&&!memcmp(&old,&s,sizeof s));
 assert(io(&s,g,0,true,&emit,&b)&&((g[0]&255)==42));
 g[0]=0x83;assert(io(&s,g,3,false,&emit,&b));g[0]=1;assert(io(&s,g,1,false,&emit,&b));assert(s.uart.dlm==1);
 g[0]=3;assert(io(&s,g,3,false,&emit,&b));g[0]=1;old=s;assert(!io(&s,g,1,false,&emit,&b)&&!memcmp(&old,&s,sizeof s));
 uint8_t op=0xed;g[3]=s.bar;assert(!fcon_io(&s,g,0x1000,(uint64_t)s.bar<<16,1,&op,1,0,wr,&emit,&b));
 g[0]='X';old=s;uint64_t oldrax=g[0];fail=true;assert(!io(&s,g,0,false,&emit,&b)&&s.failed&&g[0]==oldrax&&s.uart.tc==old.uart.tc);fail=false;assert(!io(&s,g,0,false,&emit,&b));
 puts("firmware PCI serial config / 256-byte TX RX / decode gating / atomic commit PASS");}
