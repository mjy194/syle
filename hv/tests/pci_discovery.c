#include "../firmware_pci_probe.h"
#include <assert.h>
#include <stdio.h>

static uint32_t read_config(struct fpi_state *s,unsigned offset){
 uint64_t value=0x80000000u|offset;
 assert(fpi_io(s,0xcf8,4,false,&value));
 assert(fpi_io(s,0xcfc,4,true,&value));return (uint32_t)value;
}
int main(void){
 struct fpi_state s={0};uint32_t original[64];
 for(unsigned i=0;i<64;i++)original[i]=read_config(&s,i*4);
 assert(original[0]==0x12378086&&original[1]==0);
 for(unsigned i=4;i<64;i++)assert(original[i]==0);
 /* Enumeration probes must never manufacture decode, bus mastering or BARs. */
 for(unsigned offset=0;offset<64;offset++){
  uint64_t address=0x80000000u|(offset&~3u),value=UINT64_MAX;
  assert(fpi_io(&s,0xcf8,4,false,&address));
  assert(fpi_io(&s,0xcfc+(offset&3),1,false,&value));
 }
 for(unsigned offset=0;offset<64;offset+=4){
  uint64_t address=0x80000000u|offset,value=UINT32_MAX;
  assert(fpi_io(&s,0xcf8,4,false,&address));assert(fpi_io(&s,0xcfc,4,false,&value));
 }
 for(unsigned i=0;i<64;i++)assert(read_config(&s,i*4)==original[i]);
 uint64_t address=0x80000040u,value=0;
 assert(fpi_io(&s,0xcf8,4,false,&address));assert(!fpi_io(&s,0xcfc,4,false,&value));
 puts("PCI discovery: enumeration writes preserve identity and absent decode/BAR capabilities PASS");
}
