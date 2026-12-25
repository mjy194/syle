#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../devices/virtio_blk/block_view.h"

static uint8_t gpt[3][512];
static unsigned reads;
static void le32(uint8_t *p, uint32_t x){
 for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(x>>(8u*i));
}
static void le64(uint8_t *p, uint64_t x){
 le32(p,(uint32_t)x);le32(p+4,(uint32_t)(x>>32));
}
static bool read_sector(void *ctx,uint64_t lba,uint8_t out[512]){
 assert(!ctx&&lba>=1u&&lba<=2u);++reads;memcpy(out,gpt[lba],512);return true;
}
int main(void){
 struct host_block_policy p={
  .transport=HOST_BLOCK_XHCI,.view=HOST_BLOCK_WHOLE,.bdf=0x20,.port=1,.expected_sectors=256,
 };
 struct block_view_span v={123,234};
 assert(block_view_resolve(&p,256,read_sector,0,&v)&&v.first==0&&v.count==256&&!reads);
 assert(!block_view_resolve(&p,255,read_sector,0,&v)&&v.first==0&&v.count==256&&!reads);
 p.persistent=true;
 assert(!host_block_policy_valid(&p));
 p.gpt_id_lo=UINT64_C(0x4b5c321112345678);p.gpt_id_hi=UINT64_C(0x1234123211125678);
 uint8_t *h=gpt[1],*e=gpt[2];
 memcpy(h,"EFI PART",8);le32(h+8,0x10000);le32(h+12,92);le64(h+24,1);le64(h+32,255);
 le64(h+40,34);le64(h+48,222);le64(h+56,p.gpt_id_lo);le64(h+64,p.gpt_id_hi);le64(h+72,2);
 le32(h+80,4);le32(h+84,128);le64(e,1);le64(e+16,2);le64(e+32,40);le64(e+40,71);
 le32(h+88,~block_view_crc(UINT32_MAX,e,512));le32(h+16,~block_view_crc(UINT32_MAX,h,92));
 /* The disk's label is not an input. The chosen GPT partition is one
  * exact owned span and whole-disk access is a distinct explicit mode. */
 assert(block_view_resolve(&p,256,read_sector,0,&v)&&v.first==0&&v.count==256&&reads==1);
 p.view=HOST_BLOCK_GPT;p.first=40;p.count=32;
 assert(block_view_resolve(&p,256,read_sector,0,&v)&&v.first==40&&v.count==32&&reads==3);
 p.first=80;assert(!block_view_resolve(&p,256,read_sector,0,&v)&&v.first==40&&v.count==32);
 puts("block view: explicit whole disk / GUID and exact GPT span, no fallback PASS");
}
