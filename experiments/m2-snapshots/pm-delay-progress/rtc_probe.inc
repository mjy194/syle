/* Historical RTC-triggered probe, removed from formal runtime.
 * Context fragment only; depends on the former runtime globals and helpers.
 * Not a standalone device implementation or a build input. */
/* Read-only observation: no source sample, no register/page-table writes.
 * Stack words are bounded heuristics, never authority to execute. */
static bool reg_read(unsigned,uint64_t*);
static bool rtc_observation(const char*phase){
 log_text("OVMF.RTC_OBSERVE phase=");log_text(phase);
 log_text(" reference=");log_hex(firmware_vm.bsp.firmware_apic.reference);log_text(" epoch=");log_hex(firmware_vm.bsp.firmware_apic.epoch);
 log_text(" tsc_origin=");log_hex(firmware_vm.tsc.origin);log_text(" tsc_last=");log_hex(firmware_vm.tsc.last);
 log_text(" tsc_commits=");log_hex(tsc_commits);log_text(" rtc_read_attempts=");log_hex(rtc_data_reads);
 log_text(" rtc_origin=");log_hex(firmware_vm.devices.rtc.origin);log_text(" rtc_last=");log_hex(firmware_vm.devices.rtc.last);
 log_text(" rtc_tick=");log_hex(firmware_vm.devices.rtc.rtc.tick);log_text(" rtc_seconds=");log_hex(firmware_vm.devices.rtc.rtc.tick/1193182);
 log_text(" index=");log_hex(firmware_vm.devices.rtc.rtc.index);log_text(" status_c=");log_hex(firmware_vm.devices.rtc.rtc.status_c);
 log_text(" pm_last=");log_hex(firmware_vm.devices.pci.pm.last);log_text(" pm_ticks=");log_hex(firmware_vm.devices.pci.pm.ticks);
 log_text(" owner_origin=");log_hex(firmware_vm.bsp.irq_session.owner.origin);log_text(" owner_last=");log_hex(firmware_vm.bsp.irq_session.owner.last);
 log_text(" deadline=");log_hex(firmware_vm.bsp.irq_session.owner.deadline_bus);log_text(" expirations=");log_hex(firmware_vm.bsp.irq_session.owner.expirations);
 log_text(" pending=");log_hex(firmware_vm.bsp.irq_session.owner.pending);log_text(" ISR=");log_hex(firmware_vm.bsp.irq_session.owner.in_service);
 log_text(" terminal=");log_hex(firmware_vm.bsp.irq_session.owner.terminal);log_text("\n");
 struct fmm_memory m={.memory=&firmware_vm.memory};uint64_t ar,cs,rbp,rsp,rip;
 if(!rd(0x6800,&m.cr0)||!rd(0x6802,&m.cr3)||!rd(0x6804,&m.cr4)||!rd(0x2806,&m.efer)||
 !rd(0x6808,&m.cs_base)||!rd(0x4816,&ar)||!rd(0x0802,&cs)||!rd(0x681e,&rip)||
 !reg_read(5,&rbp)||!reg_read(4,&rsp)){log_text("OVMF.RTC_STACK vmread_failed\n");return false;}
 m.cs_ar=(uint32_t)ar;m.cs_selector=(uint16_t)cs;struct fos_result result={0};
 bool ok=fos_observe(&m,rbp,rsp,true,&result);
 log_text("OVMF.RTC_STACK heuristic_only rip=");log_hex(rip);log_text(" rbp=");log_hex(rbp);
 log_text(" rsp=");log_hex(rsp);log_text(" ok=");log_hex(ok);log_text(" count=");log_hex(result.count);
 log_text(" stop=");log_hex(result.stop);log_text(" top_readable=");log_hex(result.top_readable);
 log_text(" top_word=");log_hex(result.top_return);log_text(" top_executable=");log_hex(result.top_executable);log_text("\n");
 for(unsigned i=0;i<result.count&&i<FOS_MAX_FRAMES;i++){
  log_text("OVMF.RTC_STACK frame=");log_hex(result.frames[i].frame);log_text(" previous=");log_hex(result.frames[i].previous);
  log_text(" return_word=");log_hex(result.frames[i].return_rip);log_text(" executable=");log_hex(result.frames[i].return_executable);log_text("\n");
 }

 /* Pinned Shell call site: MOV ECX,1000000; CALL [RAX+0xf8]. These reads
  * observe owned guest RAM only; a mismatch is diagnostic, never approval. */
 for(unsigned i=1;ok && i<result.count && i<FOS_MAX_FRAMES;i++){
  if(result.frames[i].return_rip!=0x685b97e || result.frames[i].frame<32 ||
     result.frames[i-1].return_rip!=0x7f1735e)continue;
  static const uint8_t expected[]={0xb9,0x40,0x42,0x0f,0,0xff,0x90,0xf8,0,0,0};
  uint8_t bytes[15];size_t n=fmm_fetch(&m,0x685b973,bytes);bool match=n>=sizeof expected;
  for(unsigned j=0;j<sizeof expected && match;j++)if(bytes[j]!=expected[j])match=false;
  uint64_t configured=0,remaining=0;
  bool readable=match && fos_read_word(&m,0x68ad080,&configured) &&
   fos_read_word(&m,result.frames[i].frame-32,&remaining);
  log_text("OVMF.PM_DELAY shell_countdown readable=");log_hex(readable);
  log_text(" configured_seconds=");log_hex(configured);log_text(" remaining_including_current=");log_hex(remaining);
  log_text(" pinned_callsite_readonly_no_clock_sample\n");
  break;
 }
 return true; /* Missing/non-frame-pointer chain is diagnostic, not a guest fault. */
}
