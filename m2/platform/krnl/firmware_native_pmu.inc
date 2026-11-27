/* Runs on the VMCS owner with interrupts disabled. Syle reserves two idle
 * counters. VM entry enables them and VM exit stops them in hardware. */
static bool lvn_pmu_probe(struct lvn_context *c){
 uint32_t a,b,x,d;
 cpuid(0,&a,&b,&x,&d);
 if(a<0xa)return false;
 cpuid(0xa,&a,&b,&x,&d);
 if((a&255)<2||((a>>8)&255)<2||((a>>16)&255)<40||(a>>24)<2||(b&3))return false;
 uint64_t basic,entry,exit,value;
 if(!lvn_read_raw(c,0x480,&basic))return false;
 bool true_controls=(basic&(UINT64_C(1)<<55))!=0;
 if(!lvn_read_raw(c,true_controls?0x490:0x484,&entry)||
    !lvn_read_raw(c,true_controls?0x48f:0x483,&exit)||
    !(entry&(UINT64_C(1)<<45))||!(exit&(UINT64_C(1)<<44)))return false;
 if(!lvn_read_raw(c,0x38f,&value)||!gpm_valid_global(value))return false;
 const uint32_t reserved[]={0x186,0x187,0xc1,0xc2};
 for(unsigned i=0;i<sizeof reserved/sizeof *reserved;i++)
  if(!lvn_read_raw(c,reserved[i],&value)||value)return false;
 return true;
}
static bool lvn_enter_counted(struct lvn_context *c){
 const uint32_t fields[]={0x2808,0x2c04,0x4012,0x400c};
 uint64_t old[4],delta[GPM_COUNTERS]={0};
 uint32_t events[GPM_COUNTERS],mask=0;
 for(unsigned i=0;i<4;i++)if(!pmu_vmread(fields[i],&old[i]))return false;
 for(unsigned i=0;i<GPM_COUNTERS;i++){
  events[i]=gpm_event(&c->pmu,i);
  if(events[i])mask|=1u<<i;
 }
 const uint64_t values[]={mask,0,old[2]|(1u<<13),old[3]|(1u<<12)};
 uint64_t host_global;
 if(!lvn_read_raw(c,0x38f,&host_global)||!gpm_valid_global(host_global))return false;
 if(host_global&&!lvn_write_raw(c,0x38f,0))return false;
 unsigned installed=0,armed=0;
 bool ran=false;
 for(;installed<4;installed++)if(!pmu_vmwrite(fields[installed],values[installed]))goto restore;
 for(;armed<GPM_COUNTERS;armed++)
  if(!lvn_write_raw(c,0x186+armed,events[armed]))goto restore;
 ran=lvn_enter_raw(c);
restore:
 /* Once the guest has executed, failure to recover owner state is fatal. */
 while(armed){
  unsigned i=--armed;
  if(!lvn_read_raw(c,0xc1+i,&delta[i])||!lvn_write_raw(c,0x186+i,0)||
     !lvn_write_raw(c,0xc1+i,0))__builtin_trap();
 }
 while(installed){
  unsigned i=--installed;
  if(!pmu_vmwrite(fields[i],old[i]))__builtin_trap();
 }
 if(host_global&&!lvn_write_raw(c,0x38f,host_global))__builtin_trap();
 if(ran)for(unsigned i=0;i<GPM_COUNTERS;i++)if(events[i])gpm_account(&c->pmu,i,delta[i]);
 return ran;
}
