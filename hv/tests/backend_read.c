#include "../linux_vcpu_backend.h"
#include <assert.h>
#include <stdio.h>
static unsigned reads;
static bool vmxe_on=true,read_ok=true;
static bool usable(struct lvb_context *c){return c&&c->bound;}
static bool vmxe(void){return vmxe_on;}
static unsigned char mock_read(uint32_t field,uint64_t *value){
 assert(field==0x681e);reads++;*value=0x123456;return !read_ok;
}
#include "read.inc"
int main(void){
 struct lvb_context c={.bound=true,.active=true,.root=0x1000};uint64_t value=77;
 assert(!lvb_read(&c,0x681e,&value)&&!reads&&value==77);
 c.current=0x2000;
 read_ok=false;assert(!lvb_read(&c,0x681e,&value)&&reads==1&&value==77);
 read_ok=true;assert(lvb_read(&c,0x681e,&value)&&reads==2&&value==0x123456);
 vmxe_on=false;assert(!lvb_read(&c,0x681e,&value)&&reads==2);
 vmxe_on=true;c.active=false;assert(!lvb_read(&c,0x681e,&value)&&reads==2);
 c.active=true;c.bound=false;assert(!lvb_read(&c,0x681e,&value)&&reads==2);
 c.bound=true;assert(!lvb_read(&c,0x681e,NULL)&&reads==2);
 assert(!lvb_read(NULL,0x681e,&value)&&reads==2);
 puts("backend VMREAD: no-current/disabled/unbound rejection, failed read preserves output, success publishes PASS");
}
