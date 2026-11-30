/* The Q35 test machine dedicates its PS/2 devices to the Windows guest.
 * Keep controller commands local: never expose the host reset/A20 outputs
 * or let a guest enable physical keyboard interrupts on a VMX owner. */
static struct {
 uint8_t mode,pending,reply,reply_status,output;
 uint8_t aux[8],aux_at,aux_count,parameter,rate,resolution,buttons;
 bool streaming,remote,scaled;
 bool initialized;
 uint64_t last_poll;
#ifdef SYLE_BOOT_PERF
 uint64_t key_ready,key_reads,last_key_ref;
 bool key_pending;
#endif
} win_ps2;
static void win_ps2_reset(void){
 win_ps2=(__typeof__(win_ps2)){.mode=0x30,.output=3,.rate=100,.resolution=2};
}
static void win_ps2_mode(void){
 win_ps2_out(0x64,0x60);
 win_ps2_out(0x60,win_ps2.mode&0x74);
}
static uint8_t win_ps2_status(void){
 if(win_ps2.reply_status)return win_ps2.reply_status|4;
 if(win_ps2.aux_count)return 0x25;
 return win_ps2_in(0x64);
}
static void win_ps2_reply(uint8_t data,bool aux){
 win_ps2.reply=data;win_ps2.reply_status=aux?0x21:1;
}
/* A boot-protocol USB mouse supplies three buttons and signed relative X/Y.
 * Present a standard three-byte PS/2 mouse on the existing AUX IRQ. */
static void win_aux_byte(uint8_t byte){
 if(win_ps2.aux_count<sizeof win_ps2.aux)win_ps2.aux[win_ps2.aux_count++]=byte;
}
static void win_aux_packet(const uint8_t r[3]){
 int x=(int8_t)r[1],y=-(int8_t)r[2];
 win_ps2.buttons=r[0]&7;
 win_aux_byte(8|win_ps2.buttons|(x<0?16:0)|(y<0?32:0));
 win_aux_byte(x);win_aux_byte(y);
}
static void win_aux_command(uint8_t command){
 win_ps2.aux_at=win_ps2.aux_count=0;
 win_aux_byte(0xfa);
 if(win_ps2.parameter){
  if(win_ps2.parameter==0xe8)win_ps2.resolution=command&3;
  else win_ps2.rate=command;
  win_ps2.parameter=0;
  return;
 }
 switch(command){
 case 0xff: case 0xf6:
  win_ps2.streaming=win_ps2.remote=win_ps2.scaled=false;
  win_ps2.rate=100;win_ps2.resolution=2;
  if(command==0xff){win_aux_byte(0xaa);win_aux_byte(0);}
  break;
 case 0xf5: win_ps2.streaming=false;break;
 case 0xf4: win_ps2.streaming=true;break;
 case 0xf3: case 0xe8: win_ps2.parameter=command;break;
 case 0xf2: win_aux_byte(0);break;
 case 0xf0: win_ps2.remote=true;break;
 case 0xea: win_ps2.remote=false;break;
 case 0xeb:{uint8_t r[3]={win_ps2.buttons,0,0};(void)syle_xhci_mouse_read(r);win_aux_packet(r);break;}
 case 0xe6: case 0xe7: win_ps2.scaled=command==0xe7;break;
 case 0xe9:
  win_aux_byte((win_ps2.remote?64:0)|(win_ps2.streaming?32:0)|(win_ps2.scaled?16:0)|
               ((win_ps2.buttons&1)<<2)|((win_ps2.buttons&6)>>1));
  win_aux_byte(win_ps2.resolution);win_aux_byte(win_ps2.rate);break;
 default: win_ps2.aux[0]=0xfe;break;
 }
}
static bool win_ps2_poll(void){
 if(!win_ps2.initialized||!(win_ps2.mode&3)||
    active_apic.reference-win_ps2.last_poll<10000)return true;
 win_ps2.last_poll=active_apic.reference;
 if(!win_ps2.aux_count&&!win_ps2.reply_status&&win_ps2.streaming&&!win_ps2.remote&&
    !(win_ps2.mode&0x20)&&syle_xhci_mouse_present()){
  uint8_t r[3];
  if(syle_xhci_mouse_read(r))win_aux_packet(r);
 }
 uint8_t status=win_ps2_status();
#ifdef SYLE_BOOT_PERF
 bool key_pending=!win_ps2.reply_status&&(status&0x21)==1;
 if(key_pending&&!win_ps2.key_pending)win_ps2.key_ready++;
 win_ps2.key_pending=key_pending;
#endif
 for(unsigned device=0;device<2;device++){
  unsigned pin=device?12:1;
  bool ready=(status&0x21)==(device?0x21:1)&&(win_ps2.mode&(1u<<device))&&
             !(windows_irq.io.pins[pin].low&0x10000);
  if(!win_irq_line(pin,ready))return false;
 }
 return true;
}
static bool win_ps2_io(uint64_t *g,uint64_t ip,uint64_t q,unsigned len){
 unsigned port=q>>16;uint8_t value=g[0];
 if((port!=0x60&&port!=0x64)||(q&0xffb7)||!len||len>3||ip>UINT64_MAX-len)return false;
 if(!win_ps2.initialized){
  win_ps2_mode();
  for(unsigned i=0;i<64&&(win_ps2_in(0x64)&1);i++)(void)win_ps2_in(0x60);
  win_ps2.initialized=true;
 }
 if(q&8){
  if(port==0x64)value=win_ps2_status();
  else{
   if(win_ps2.reply_status){value=win_ps2.reply;win_ps2.reply_status=0;}
   else if(win_ps2.aux_count){
    value=win_ps2.aux[win_ps2.aux_at++];
    if(!--win_ps2.aux_count)win_ps2.aux_at=0;
   }else{
#ifdef SYLE_BOOT_PERF
    if((win_ps2_in(0x64)&0x21)==1){
     win_ps2.key_reads++;
     win_ps2.last_key_ref=active_apic.reference;
     win_ps2.key_pending=false;
    }
#endif
    value=win_ps2_in(0x60);
   }
   if(windows_irq.active&&(!win_irq_line(1,false)||!win_irq_line(12,false)))return false;
   win_ps2.last_poll=0;
  }
  g[0]=(g[0]&~UINT64_C(255))|value;
 }else if(port==0x64){
  win_ps2.pending=0;
  switch(value){
  case 0x20:win_ps2_reply(win_ps2.mode,false);break;
  case 0x60:case 0xd1:case 0xd2:case 0xd3:case 0xd4:win_ps2.pending=value;break;
  case 0xaa:win_ps2.mode|=4;win_ps2_reply(0x55,false);break;
  case 0xa9:case 0xab:win_ps2_reply(0,false);break;
  case 0xad:win_ps2.mode|=0x10;win_ps2_mode();break;
  case 0xae:win_ps2.mode&=~0x10;win_ps2_mode();break;
  case 0xa7:win_ps2.mode|=0x20;win_ps2_mode();break;
  case 0xa8:win_ps2.mode&=~0x20;win_ps2_mode();break;
  case 0xd0:win_ps2_reply(win_ps2.output,false);break;
  default:break;
  }
 }else{
  switch(win_ps2.pending){
  case 0x60:win_ps2.mode=value;win_ps2_mode();break;
  case 0xd1:win_ps2.output=value|1;break;
  case 0xd2:case 0xd3:win_ps2_reply(value,win_ps2.pending==0xd3);break;
  default:
   if(win_ps2.pending==0xd4 && syle_xhci_mouse_present()){win_aux_command(value);break;}
   if(win_ps2.pending==0xd4)win_ps2_out(0x64,0xd4);
   win_ps2_out(0x60,value);break;
  }
  win_ps2.pending=0;
 }
 return wr(0x681e,ip+len);
}
