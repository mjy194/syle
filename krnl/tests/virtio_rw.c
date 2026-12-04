#define _POSIX_C_SOURCE 200809L
#include "../../hvpp/vm/devices/virtio_blk/rw_transport.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static uint8_t ram[65536];static FILE*file;static unsigned flushes,stores;static bool fail_flush,fail_write;
#ifdef SYLE_TEST_USB_TASK
#include "../virtio_blk/usb_task.h"
static unsigned wait_slices;
static struct vrwt *serviced;
static void delayed_request(void *context){assert(context==serviced);assert(vrwt_service_one(context)==1);}
static void wait_device(void){while(wait_slices){wait_slices--;usb_yield();}}
#else
static void wait_device(void){}
#endif
static bool admit(void*c,uint64_t a,size_t n,bool w){(void)c;(void)w;return a<sizeof ram&&n<=sizeof ram-a;}
static bool rd(void*c,uint64_t a,void*b,size_t n){if(!admit(c,a,n,0))return false;memcpy(b,ram+a,n);return true;}
static bool wr(void*c,uint64_t a,const void*b,size_t n){if(!admit(c,a,n,1))return false;memcpy(ram+a,b,n);return true;}
static void barrier(void*c){(void)c;__atomic_thread_fence(__ATOMIC_RELEASE);}
static bool diskread(void*c,uint64_t s,uint8_t b[512]){(void)c;return !fseek(file,(long)s*512,SEEK_SET)&&fread(b,1,512,file)==512;}
static bool diskwrite(void*c,uint64_t s,const uint8_t b[512]){(void)c;wait_device();stores++;return !fail_write&&!fseek(file,(long)s*512,SEEK_SET)&&fwrite(b,1,512,file)==512;}
static bool flush(void*c){(void)c;wait_device();flushes++;return !fail_flush&&!fflush(file)&&!fsync(fileno(file));}
static unsigned batches;
static bool batch_transfer(void *ctx,bool write,uint64_t sector,unsigned count,uint8_t *data){
 batches++;
 assert(count>=2&&count<=4);
 for(unsigned i=0;i<count;i++){
  if(write){if(!diskwrite(ctx,sector+i,data+512*i))return false;}
  else if(!diskread(ctx,sector+i,data+512*i))return false;
 }
 return true;
}
static struct vrw_batch batch={.sectors=4,.transfer=batch_transfer};
static void put(uint64_t a,uint64_t v,unsigned n){for(unsigned i=0;i<n;i++)ram[a+i]=v>>(i*8);}
static uint64_t get(uint64_t a,unsigned n){uint64_t v=0;for(unsigned i=0;i<n;i++)v|=(uint64_t)ram[a+i]<<(i*8);return v;}
static void desc(unsigned i,uint64_t a,unsigned len,unsigned flags,unsigned next){put(4096+16*i,a,8);put(4104+16*i,len,4);put(4108+16*i,flags,2);put(4110+16*i,next,2);}
static bool io(struct vrwt*t,unsigned o,unsigned n,uint32_t v){return vrwt_io(t,0xc000+o,n,true,&v);}
static struct vrwt init(void){memset(ram,0,sizeof ram);struct vrwt t;assert(vrwt_init(&t,(struct vro_io){0,admit,rd,wr,barrier},(struct vrw_store){0,16,diskread,diskwrite,flush,0}));uint32_t v=0xc001;assert(vrwt_config(&t,16,4,1,&v));v=5;assert(vrwt_config(&t,4,2,1,&v));assert(io(&t,18,1,3)&&io(&t,4,4,512)&&io(&t,8,4,1)&&io(&t,18,1,7));fail_flush=fail_write=false;return t;}
static void request(unsigned head,unsigned kind,uint64_t sector,unsigned slot){unsigned h=16384+head*32,data=24576+head*1024,status=49152+head;put(h,kind,4);put(h+8,sector,8);desc(head,h,16,1,head+1);if(kind==4)desc(head+1,status,1,2,0);else{desc(head+1,data,17,kind==1?1:3,head+2);desc(head+2,data+17,495,kind==1?1:3,head+3);desc(head+3,status,1,2,0);}ram[status]=99;put(6148+slot*2,head,2);put(6146,slot+1,2);}
int main(void){char name[]="/tmp/syle-rw-test.XXXXXX";int fd=mkstemp(name);assert(fd>=0);file=fdopen(fd,"w+b");uint8_t zero[8192]={0};assert(fwrite(zero,1,sizeof zero,file)==sizeof zero);assert(!fflush(file));
 struct vrwt t=init();
 assert(io(&t,8,4,0)&&io(&t,8,4,0));
 assert(!t.pfn&&!t.status&&!t.features&&!vrwt_irq(&t));
 assert(t.bar==0xc000&&t.command==5);
 assert(io(&t,18,1,3)&&io(&t,4,4,512)&&io(&t,8,4,1)&&io(&t,18,1,7));
 uint32_t capacity=0;
 assert(vrwt_io(&t,0xc014,4,false,&capacity)&&capacity==t.disk.sectors);
 assert(io(&t,20,2,0)&&io(&t,24,4,UINT32_MAX));
 assert(vrwt_io(&t,0xc014,4,false,&capacity)&&capacity==t.disk.sectors);
 assert(vrwt_io(&t,0xc018,4,false,&capacity)&&capacity==0);
 request(0,1,15,0);for(unsigned i=0;i<512;i++)ram[24576+i]=i*13;assert(io(&t,16,2,0));assert(ram[49152]==0&&get(8194,2)==1&&flushes==0&&stores==1&&vrwt_irq(&t));request(4,4,0,1);
 assert(io(&t,16,2,0)&&flushes==1&&t.flushes==1&&ram[49156]==0&&get(8194,2)==2);
#ifdef SYLE_WINDOWS_GUEST
 assert(t.write_ticks&&t.flush_ticks&&!t.read_ticks);
#endif
 assert(!fclose(file));file=fopen(name,"r+b");uint8_t saved[512];assert(diskread(0,15,saved)&&!memcmp(saved,ram+24576,512));uint32_t v=0;assert(vrwt_io(&t,0xc013,1,false,&v)&&v==1&&!vrwt_irq(&t));
 t=init();request(0,0,15,0);request(4,4,0,1);assert(io(&t,16,2,0)&&get(8194,2)==2&&!memcmp(ram+24576,saved,512)&&ram[49156]==0);
#ifdef SYLE_WINDOWS_GUEST
 assert(t.read_ticks&&t.flush_ticks&&!t.write_ticks);
#endif
 /* A delayed OUT and following FLUSH publish in order after the notify returns. */
 t=init();t.deferred=true;
 request(0,1,0,0);request(4,4,0,1);
 assert(io(&t,16,2,0)&&t.pending&&!vrwt_irq(&t)&&get(8194,2)==0);
 assert(vrwt_service_one(&t)==1&&t.writes==1&&!t.flushes&&ram[49156]==99);
 assert(vrwt_service_one(&t)==1&&t.flushes==1&&vrwt_irq(&t)&&get(8194,2)==2);
 assert(vrwt_service_one(&t)==0&&!t.pending);
#ifdef SYLE_TEST_USB_TASK
 t=init();t.deferred=true;serviced=&t;
 request(0,1,0,0);request(4,4,0,1);
 assert(io(&t,16,2,0));
 for(unsigned i=0;i<2;i++){
  wait_slices=12;usb_work=delayed_request;usb_work_context=serviced;
  do{
   /* The host gets control on every delayed completion poll. */
   assert(get(8194,2)==i&&ram[49152+4*i]==99);
   usb_resume();
  }while(usb_work);
  assert(get(8194,2)==i+1&&ram[49152+4*i]==0);
 }
 assert(t.flushes==1);
#endif
 /* Windows viostor can direct consecutive pages to the same buffer. */
 t=init();request(0,0,0,0);
 memset(ram+24576,0xaa,4096);
 desc(1,24576,4096,3,2);desc(2,24576,4096,3,3);
 assert(io(&t,16,2,0)&&t.reads==16&&get(8194,2)==1&&get(8200,4)==8193);
 assert(ram[49152]==0&&!memcmp(ram+24576,zero,3584)&&!memcmp(ram+24576+3584,saved,512));
 t=init();request(0,0,0,0);desc(3,24576,1,2,0);
 assert(!io(&t,16,2,0)&&t.reads==0&&get(8194,2)==0);
 t=init();request(0,0,0,0);desc(1,16384,17,3,2);
 assert(!io(&t,16,2,0)&&t.reads==0&&get(8194,2)==0);
 t=init();request(0,1,16,0);unsigned before=stores;assert(io(&t,16,2,0)&&ram[49152]==1&&stores==before);
 t=init();request(0,4,0,0);fail_flush=true;assert(!io(&t,16,2,0)&&t.failed&&get(8194,2)==0&&ram[49152]==99);assert(!io(&t,18,1,0));
 /* A legacy driver that declines FLUSH still expects durable OUT completion. */
 t=init();assert(io(&t,18,1,0));
 assert(io(&t,18,1,3)&&io(&t,8,4,1)&&io(&t,4,4,0)&&io(&t,18,1,7));
 request(0,1,0,0);assert(io(&t,16,2,0)&&t.flushes==1&&ram[49152]==0);
 t=init();request(0,1,0,0);fail_write=true;assert(!io(&t,16,2,0)&&t.failed&&get(8194,2)==0);
 t=init();request(0,0,0,0);desc(1,4096,512,3,3);assert(!io(&t,16,2,0)&&ram[49152]==99);
 /* Reading the ring page as disk payload leaves its metadata intact. */
 t=init();request(0,1,0,0);desc(1,4096,512,1,3);
 uint8_t ring_source[512];memcpy(ring_source,ram+4096,sizeof ring_source);
 assert(io(&t,16,2,0)&&diskread(0,0,saved)&&!memcmp(saved,ring_source,512));
 /* The dump page contains both its own request header and status byte. */
 t=init();request(0,1,0,0);desc(1,16384,512,1,3);desc(3,16400,1,2,0);
 ram[16400]=99;
 assert(io(&t,16,2,0)&&ram[16400]==0&&get(8194,2)==1);
 assert(diskread(0,0,saved)&&saved[16]==99&&saved[0]==1);
 t=init();request(0,0,0,0);desc(1,8194,512,3,3);
 assert(!io(&t,16,2,0)&&get(8194,2)==0);
 t=init();request(0,0,0,0);put(6146,129,2);assert(!io(&t,16,2,0));
 /* Two-sector and four-sector chunks coexist with a split final sector. */
 t=init();t.backend.store.batch=&batch;request(0,1,0,0);
 desc(1,24576,3073,1,2);desc(2,27649,511,1,3);
 for(unsigned i=0;i<3584;i++)ram[24576+i]=(uint8_t)(i*7+3);
 assert(io(&t,16,2,0)&&batches==2&&t.writes==7);
 t=init();t.backend.store.batch=&batch;request(0,0,0,0);
 desc(1,24576,3073,3,2);desc(2,27649,511,3,3);
 assert(io(&t,16,2,0)&&batches==4&&t.reads==7&&get(8200,4)==3585);
 for(unsigned i=0;i<3584;i++)assert(ram[24576+i]==(uint8_t)(i*7+3));
 /* Two disjoint guest fragments form one four-sector USB write. */
 t=init();t.backend.store.batch=&batch;request(0,1,0,0);
 unsigned calls=batches;
 desc(1,24576,513,1,2);desc(2,32768,1535,1,3);
 memset(ram+24576,0x55,513);memset(ram+32768,0xaa,1535);
 assert(io(&t,16,2,0)&&batches==calls+1&&t.writes==4&&t.flushes==0);
 assert(diskread(0,1,saved)&&saved[0]==0x55&&saved[1]==0xaa);
 t=init();t.backend.store.batch=&batch;request(0,1,0,0);
 desc(1,24576,2048,1,3);fail_write=true;
 assert(!io(&t,16,2,0)&&t.failed&&get(8194,2)==0&&ram[49152]==99);
 assert(!fclose(file));unlink(name);puts("RW virtqueue: split scatter, batched IN/FLUSH, durable reopen, bounds, IRQ ack, partial failure PASS");}
