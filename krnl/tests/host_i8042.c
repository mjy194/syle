#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
static unsigned polls,busy,outputs;
static uint8_t host_i8042_status(void){return polls++<busy?2:0;}
static void output_byte(uint16_t port,uint8_t value){assert(port==0x60&&value==0xf4);outputs++;}
#include "write_impl.h"
int main(void){
 busy=100000;assert(!write_port(0x60,0xf4)&&polls==100000&&!outputs);
 polls=0;busy=99999;assert(write_port(0x60,0xf4)&&polls==100000&&outputs==1);
 polls=0;busy=0;assert(write_port(0x60,0xf4)&&polls==1&&outputs==2);
 puts("i8042: busy timeout emits nothing, final ready sample and immediate output PASS");
}
