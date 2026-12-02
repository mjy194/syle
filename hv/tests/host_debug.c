#include "../../include/syle/host_debug.h"
#include <assert.h>
#include <stdio.h>
static const char *stop_reason;
static void (*inspect_stop)(void);
static bool (*read_guest_entry)(uint64_t,uint64_t *);
static unsigned stops,inspections;
static bool guest_expected;
static void inspect(void){inspections++;}
static bool read_guest(uint64_t address,uint64_t *value){
 assert(address==0x1000);*value=0x1234;return true;
}
static void kernel_debug_break(void){
 assert(stop_reason);stops++;
 if(inspect_stop)inspect_stop();
 assert((read_guest_entry!=0)==guest_expected);
 if(read_guest_entry){uint64_t value;assert(read_guest_entry(0x1000,&value)&&value==0x1234);}
}
#include "stop.inc"
int main(void){
 guest_expected=true;host_debug_stop("guest",inspect,read_guest);
 assert(stops==1&&inspections==1&&!stop_reason&&!inspect_stop&&!read_guest_entry);
 guest_expected=false;kernel_debug_stop("kernel",0);
 assert(stops==2&&inspections==1&&!stop_reason&&!inspect_stop&&!read_guest_entry);
 host_debug_stop("guest without memory",inspect,0);
 assert(stops==3&&inspections==2&&!stop_reason&&!inspect_stop&&!read_guest_entry);
 puts("host debug: actual stop callback scope, kernel isolation and revocation PASS");
}
