#include "../firmware_pause.h"
#include <assert.h>
#include <stdio.h>
static struct fpa_state state;
static unsigned writes,fail_at,reenter_at;
static uint64_t flags,blocking,rip;
/* This test exercises the commit boundary, without instruction decoding. */
size_t fmm_fetch(const struct fmm_memory *m,uint64_t a,uint8_t bytes[15]) {
 (void)m;(void)a;(void)bytes;return 0;
}
bool fwm_read_ram(struct firmware_memory *m,uint64_t a,void *out,size_t n){
 (void)m;(void)a;(void)out;(void)n;assert(false);return false;
}
static bool write_field(void *ctx,uint32_t field,uint64_t value){
 (void)ctx;writes++;
 if(field==0x6820)flags=value;
 else if(field==0x4824)blocking=value;
 else {assert(field==0x681e);rip=value;}
 if(writes==reenter_at)
  assert(fpa_commit(&state,true,flags,blocking,0x102,0,write_field)==FAT_FATAL);
 return writes!=fail_at;
}
int main(void){
 for(unsigned failure=0;failure<=3;failure++){
  state=(struct fpa_state){0};writes=0;fail_at=failure;reenter_at=0;
  flags=0x10202;blocking=1;rip=0x100;
  enum fat_result result=fpa_commit(&state,true,flags,blocking,0x102,0,write_field);
  if(!failure){assert(result==FAT_COMMITTED&&writes==3&&state.completed==1);
   assert(flags==0x202&&!blocking&&rip==0x102);
  }else{assert(result==FAT_FATAL&&state.failed&&!state.busy&&!state.completed);
   assert(writes==failure);fail_at=0;
   assert(fpa_commit(&state,true,flags,blocking,0x102,0,write_field)==FAT_REJECTED);
   assert(writes==failure);
  }
 }
 for(unsigned at=1;at<=3;at++){
  state=(struct fpa_state){0};writes=fail_at=0;reenter_at=at;
  flags=0x10202;blocking=1;rip=0x100;
  assert(fpa_commit(&state,true,flags,blocking,0x102,0,write_field)==FAT_FATAL);
  assert(writes==at&&state.failed&&!state.completed&&!state.busy);
 }
 state=(struct fpa_state){0};writes=0;
 assert(fpa_commit(&state,false,2,0,0x102,0,write_field)==FAT_REJECTED&&!writes);
 assert(fpa_commit(&state,true,2,3,0x102,0,write_field)==FAT_REJECTED&&!writes);
 assert(fpa_commit(&state,true,2,1,0x102,0,write_field)==FAT_REJECTED&&!writes);
 assert(!state.failed&&!state.busy&&!state.completed);
 state=(struct fpa_state){.completed=UINT64_MAX};writes=0;
 assert(fpa_commit(&state,true,2,0,0x102,0,write_field)==FAT_REJECTED&&!writes);
 puts("PAUSE commit: partial writes, sticky failure, reentry at every write and overflow PASS");
}
