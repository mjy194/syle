#include "../devices/virtio_blk/write_window.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t disk[VRW_BATCH_SECTORS*2][512];
static unsigned commands;
static bool reject;
static bool submit(uint64_t lba,unsigned count,uint8_t *data){
 assert(lba+count<=sizeof disk/512);
 commands++;
 if(reject)return false;
 memcpy(disk[lba],data,count*512u);
 return true;
}

int main(void){
 static struct write_window w;
 uint8_t sector[512];
 for(unsigned i=0;i<VRW_BATCH_SECTORS;i++){
  memset(sector,i,sizeof sector);
  assert(window_write(&w,submit,i,1,sector));
 }
 assert(commands==1&&!w.count);
 for(unsigned i=0;i<VRW_BATCH_SECTORS;i++)
  for(unsigned j=0;j<512;j++)assert(disk[i][j]==i);
 memset(sector,21,sizeof sector);
 assert(window_write(&w,submit,9,1,sector));
 memset(sector,42,sizeof sector);
 assert(window_write(&w,submit,9,1,sector));
 reject=true;
 assert(!window_write(&w,submit,12,1,sector)&&w.first==9&&w.count==1);
 reject=false;
 assert(window_write(&w,submit,12,1,sector)&&disk[9][511]==42);
 assert(window_drain(&w,submit)&&disk[12][511]==42);
 unsigned before=commands;
 assert(window_drain(&w,submit)&&commands==before);
 puts("USB write window: adjacent sectors, overwrite, failed drain, barrier PASS");
}
