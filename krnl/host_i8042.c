#include "../include/syle/host_i8042.h"
uint8_t host_i8042_status(void){
 uint8_t value;__asm__ volatile("inb %w1,%0":"=a"(value):"Nd"((uint16_t)0x64));return value;
}
uint8_t host_i8042_read_data(void){
 uint8_t value;__asm__ volatile("inb %w1,%0":"=a"(value):"Nd"((uint16_t)0x60));return value;
}
static void output_byte(uint16_t port,uint8_t value){
 __asm__ volatile("outb %0,%w1"::"a"(value),"Nd"(port));
}
static bool write_port(uint16_t port,uint8_t value){
 for(unsigned i=0;i<100000u;i++){
  if(!(host_i8042_status()&2)){output_byte(port,value);return true;}
  __asm__ volatile("pause");
 }
 return false;
}
bool host_i8042_write_command(uint8_t value){return write_port(0x64,value);}
bool host_i8042_write_data(uint8_t value){return write_port(0x60,value);}
