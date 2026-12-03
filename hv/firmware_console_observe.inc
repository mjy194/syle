#include "arch/x86/vmx/io_instruction.h"
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
static bool console_probe_complete;
static unsigned console_matches(const char*word){
 unsigned n=0;while(word[n])n++;unsigned count=0;
 for(unsigned i=0;i+n<=console_count;i++){unsigned j=0;while(j<n&&console_output[i+j]==(uint8_t)word[j])j++;if(j==n)count++;}
 return count;
}
#endif
static bool console_dispatch(uint64_t rip,uint64_t q,unsigned len){
 uint8_t b[15];size_t available=io_instruction_fetch(rip,b);bool emitted=false;uint8_t byte=0;
 if(!irq_identity()||!observation_ok())return false;
 if(!fcon_io(&firmware_vm.devices.state->console,firmware_vm.bsp.native.gpr,rip,q,len,b,available,0,pic_write,&emitted,&byte))return false;
 if(emitted){
  console_live_byte(byte);
#if defined(SYLE_FIRMWARE_CONSOLE_PROBE) || defined(SYLE_FIRMWARE_DISK_PROBE)
  if(firmware_vm.devices.state->console.received>=32 && console_matches("\nSYLE_CONSOLE_OK_20261117\r")>=1 && console_matches("Shell>")>=3)console_probe_complete=true;
#endif
 }
 return true;
}
static bool console_cpu_config(uint64_t g[15],uint64_t rip,uint64_t q,unsigned len){
 uint8_t b[15];unsigned available=(unsigned)io_instruction_fetch(rip,b);
 if(!vmx_scalar_io_encoding(q,len,b,available)||((q&64)==0&&(uint16_t)g[3]!=(uint16_t)(q>>16)))return false;
 unsigned size=q&7,width=size==3?4:size==1?2:1;
 unsigned off=(firmware_vm.devices.state->pci.pci.address&252)+((q>>16)&3);
 return fcon_config_commit(&firmware_vm.devices.state->console,off,width,(q&8)!=0,
                           &g[0],rip,len,0,pic_write);
}
static bool console_config(uint64_t rip,uint64_t q,unsigned len){
 return console_cpu_config(firmware_vm.bsp.native.gpr,rip,q,len);
}
static bool console_poll(void){
 if(!firmware_vm.devices.state->console.command||firmware_vm.devices.state->console.failed||firmware_vm.devices.state->console.uart.rc||firmware_vm.devices.state->console.uart.mcr&16)return !firmware_vm.devices.state->console.failed;
 uint8_t status;__asm__ volatile("inb %1,%0":"=a"(status):"Nd"((uint16_t)0x3fd));
 if(status==255||status&0x1e)return false;
 if(status&1){uint8_t b;__asm__ volatile("inb %1,%0":"=a"(b):"Nd"((uint16_t)0x3f8));return fcon_receive(&firmware_vm.devices.state->console,b);}
 return true;
}
