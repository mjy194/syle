/* Read-only symbol profile for nt 26100.7462 and BasicDisplay 26100.4202.
 * All addresses are guest addresses. Use the kernel address space even when
 * sampled at a user exit. Never substitute the firmware RAMFB for a missing
 * Windows blit destination. */
static uint64_t display_system_root,display_pdo;

static bool display_read(struct fmm_memory *m,uint64_t va,void *dst,unsigned size){
 if(va<UINT64_C(0xffff800000000000)||va>UINT64_MAX-size)return false;
 while(size){
  uint64_t gpa;
  unsigned chunk=4096-(unsigned)(va&4095);
  if(chunk>size)chunk=size;
  if(!fmm_translate(m,va,FMM_READ,&gpa)||!fwm_read_ram(&firmware_vm.memory,gpa,dst,chunk))return false;
  va+=chunk;dst=(uint8_t *)dst+chunk;size-=chunk;
 }
 return true;
}
static bool display_image(struct fmm_memory *m,uint64_t base,uint32_t stamp,uint32_t size){
 uint16_t mz;uint32_t off,signature,time,image_size;
 return display_read(m,base,&mz,2)&&mz==0x5a4d&&
        display_read(m,base+0x3c,&off,4)&&off<4096&&
        display_read(m,base+off,&signature,4)&&signature==0x4550&&
        display_read(m,base+off+8,&time,4)&&time==stamp&&
        display_read(m,base+off+0x50,&image_size,4)&&image_size==size;
}
/* Find the FDO attached to a started BasicDisplay PDO. DriverStart and the
 * miniport context's PDO back-pointer validate the chain at each sample. */
static uint64_t display_adapter(struct fmm_memory *m,uint64_t pdo){
 uint64_t dev,driver,image,ext,ctx,owner;
 if(!display_read(m,pdo+0x18,&dev,8))return 0;
 for(unsigned i=0;dev&&i<8;i++){
  if(display_read(m,dev+8,&driver,8)&&display_read(m,driver+0x18,&image,8)&&
     display_image(m,image,0x9c875403,0x1a000)&&display_read(m,dev+0x40,&ext,8)&&
     display_read(m,ext+0x30,&ctx,8)&&display_read(m,ctx,&owner,8)&&owner==pdo)return ctx;
  if(!display_read(m,dev+0x18,&dev,8))break;
 }
 return 0;
}
static uint64_t display_find_adapter(struct fmm_memory *m,uint64_t nt){
 uint64_t ctx=display_pdo?display_adapter(m,display_pdo):0;
 if(ctx)return ctx;
 uint64_t node,stack[32];unsigned depth=0;
 if(!display_read(m,nt+0xf8b400,&node,8))return 0; /* IopRootDeviceNode */
 for(unsigned seen=0;node&&seen<256;seen++){
  uint64_t pdo,child,sibling;
  if(display_read(m,node+32,&pdo,8)&&(ctx=display_adapter(m,pdo))){
   display_pdo=pdo;return ctx;
  }
  if(!display_read(m,node,&sibling,8)||!display_read(m,node+8,&child,8))break;
  if(child&&sibling){if(depth==32)break;stack[depth++]=sibling;}
  node=child?child:sibling?sibling:depth?stack[--depth]:0;
 }
 return 0;
}
static void perf_windows_display(void){
 uint64_t nt=firmware_vm.bsp.state.guest.msr[1]-0xbb3200; /* KiSystemCall64Shadow */
 struct fmm_memory m={.memory=&firmware_vm.memory,.cr0=0x80050033,.cr4=0x620,.efer=0xd01,
                      .cs_selector=0x10,.cs_ar=0xa09b,.cr3=display_system_root};
 if(!display_image(&m,nt,0x9ab641ba,0x1450000)){
  if(!rd(0x6802,&m.cr3)||!display_image(&m,nt,0x9ab641ba,0x1450000)){
   log_text(" win_display=kernel_unavailable");return;
  }
  uint64_t system,root;
  if(display_read(&m,nt+0xfc5ab0,&system,8)&&display_read(&m,system+40,&root,8))
   display_system_root=root;
 }
 uint64_t boot;
 if(display_read(&m,nt+0xeeff30,&boot,8))perf_number(" win_boot_gpa=",boot);
 uint64_t ctx=display_find_adapter(&m,nt),mapped,physical,gpa;uint32_t flags;
 if(!ctx||!display_read(&m,ctx+0x300,&physical,8)||!display_read(&m,ctx+0x314,&flags,4)||
    !display_read(&m,ctx+0x328,&mapped,8)){log_text(" win_display=adapter_unavailable");return;}
 perf_number(" win_mode_gpa=",physical);perf_number(" win_blit_va=",mapped);
 perf_number(" win_mode_flags=",flags);
 if(!mapped){log_text(" win_display=unmapped");return;}
 if(!fmm_translate(&m,mapped,FMM_READ,&gpa)){log_text(" win_display=translation_unavailable");return;}
 perf_number(" win_blit_gpa=",gpa);log_text(" win_display=mapped");
}
