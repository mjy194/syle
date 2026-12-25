#ifndef SYLE_VIRTIO_WRITE_WINDOW_H
#define SYLE_VIRTIO_WRITE_WINDOW_H
#include "../../../include/syle/host_block.h"

/* Exclusive USB BOT store. All LBAs are validated by the caller. */
struct write_window {
 uint64_t first;
 unsigned count;
 uint8_t data[512u*VRW_BATCH_SECTORS];
};
typedef bool (*window_submit)(uint64_t,unsigned,uint8_t *);

static inline bool window_drain(struct write_window *w,window_submit submit){
 if(w->count&&!submit(w->first,w->count,w->data))return false;
 w->count=0;
 return true;
}

static inline bool window_write(struct write_window *w,window_submit submit,
                                uint64_t lba,unsigned count,uint8_t *data){
 if(w->count&&(lba<w->first||lba-w->first>w->count||
               lba-w->first>VRW_BATCH_SECTORS-count)){
  if(!window_drain(w,submit))return false;
 }
 if(!w->count){
  if(count==VRW_BATCH_SECTORS)return submit(lba,count,data);
  w->first=lba;
 }
 unsigned offset=(unsigned)(lba-w->first);
 for(unsigned i=0;i<count*512u;i++)w->data[offset*512u+i]=data[i];
 if(w->count<offset+count)w->count=offset+count;
 return w->count<VRW_BATCH_SECTORS||window_drain(w,submit);
}
#endif
