#ifndef SYLE_KRNL_BLOCK_VIEW_H
#define SYLE_KRNL_BLOCK_VIEW_H

#include "../host_block_policy.h"

/* This reads only the selected disk's primary GPT. It never chooses a view
 * on behalf of the platform. All offsets and sizes below are sector units. */
typedef bool (*block_view_read_fn)(void *,uint64_t,uint8_t[512]);
struct block_view_span { uint64_t first, count; };

static inline uint32_t block_view_le32(const uint8_t *p){
 return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static inline uint64_t block_view_le64(const uint8_t *p){
 return block_view_le32(p)|((uint64_t)block_view_le32(p+4)<<32);
}
static inline uint32_t block_view_crc(uint32_t crc,const uint8_t *p,unsigned count){
 for(unsigned i=0;i<count;i++){
  crc^=p[i];
  for(unsigned bit=0;bit<8;bit++)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1u)));
 }
 return crc;
}
static inline bool block_view_resolve(const struct host_block_policy *p,uint64_t capacity,
                                      block_view_read_fn read,void *ctx,struct block_view_span *out){
 if(!host_block_policy_valid(p)||p->transport!=HOST_BLOCK_XHCI||
    capacity!=p->expected_sectors||!out)return false;
 if(p->view==HOST_BLOCK_WHOLE&&!p->gpt_id_lo&&!p->gpt_id_hi){
  *out=(struct block_view_span){0,capacity};return true;
 }
 uint8_t sector[512];
 if(capacity<4u||!read||!read(ctx,1u,sector)||
    block_view_le64(sector)!=UINT64_C(0x5452415020494645)||
    block_view_le32(sector+8)!=0x00010000u||block_view_le64(sector+24)!=1u||
    block_view_le64(sector+32)!=capacity-1u||
    block_view_le64(sector+56)!=p->gpt_id_lo||block_view_le64(sector+64)!=p->gpt_id_hi)return false;
 const uint32_t head_bytes=block_view_le32(sector+12),head_crc=block_view_le32(sector+16);
 const uint64_t usable_first=block_view_le64(sector+40),usable_last=block_view_le64(sector+48);
 const uint64_t table_lba=block_view_le64(sector+72);
 const uint32_t entries=block_view_le32(sector+80),entry_size=block_view_le32(sector+84);
 const uint32_t table_crc=block_view_le32(sector+88);
 if(head_bytes<92u||head_bytes>512u||!entries||entries>128u||
    (entry_size!=128u&&entry_size!=256u&&entry_size!=512u)||
    usable_first<2u||usable_first>usable_last||usable_last>=capacity-1u||
    table_lba<2u||table_lba>=usable_first)return false;
 const uint32_t table_bytes=entries*entry_size,table_sectors=(table_bytes+511u)/512u;
 if(table_sectors>usable_first-table_lba)return false;
 for(unsigned i=16u;i<20u;i++)sector[i]=0;
 if((~block_view_crc(UINT32_MAX,sector,head_bytes))!=head_crc)return false;
 if(p->view==HOST_BLOCK_WHOLE){
  *out=(struct block_view_span){0,capacity};return true;
 }
 const uint64_t requested_last=p->first+p->count-1u;
 if(p->first<usable_first||requested_last>usable_last)return false;
 uint32_t crc=UINT32_MAX;
 unsigned hits=0;
 for(uint32_t i=0;i<table_sectors;i++){
  if(!read(ctx,table_lba+i,sector))return false;
  unsigned bytes=table_bytes-i*512u;
  if(bytes>512u)bytes=512u;
  crc=block_view_crc(crc,sector,bytes);
  for(unsigned off=0;off<bytes;off+=entry_size){
   const uint8_t *entry=sector+off;
   if(!block_view_le64(entry)&&!block_view_le64(entry+8))continue;
   const uint64_t first=block_view_le64(entry+32),last=block_view_le64(entry+40);
   if(first<usable_first||last<first||last>usable_last)return false;
   if(first==p->first&&requested_last==last)++hits;
   else if(first<=requested_last&&p->first<=last)return false;
  }
 }
 if((~crc)!=table_crc||hits!=1u)return false;
 *out=(struct block_view_span){p->first,p->count};return true;
}
#endif
