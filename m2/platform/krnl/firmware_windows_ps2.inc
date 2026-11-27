/* The Q35 test machine dedicates its PS/2 devices to the Windows guest.
 * Keep controller commands local: never expose the host reset/A20 outputs
 * or let a guest enable physical keyboard interrupts on a VMX owner. */
static struct {
 uint8_t mode,pending,reply,reply_status,output;
 bool initialized;
 uint64_t last_poll;
} win_ps2;
static void win_ps2_reset(void){
 win_ps2=(__typeof__(win_ps2)){.mode=0x30,.output=3};
}
static void win_ps2_mode(void){
 win_ps2_out(0x64,0x60);
 win_ps2_out(0x60,win_ps2.mode&0x74);
}
static uint8_t win_ps2_status(void){
 return win_ps2.reply_status?win_ps2.reply_status|4:win_ps2_in(0x64);
}
static void win_ps2_reply(uint8_t data,bool aux){
 win_ps2.reply=data;win_ps2.reply_status=aux?0x21:1;
}
static bool win_ps2_poll(void){
 if(!win_ps2.initialized||!(win_ps2.mode&3)||
    active_apic.reference-win_ps2.last_poll<10000)return true;
 win_ps2.last_poll=active_apic.reference;
 uint8_t status=win_ps2_status();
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
   else value=win_ps2_in(0x60);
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
   if(win_ps2.pending==0xd4)win_ps2_out(0x64,0xd4);
   win_ps2_out(0x60,value);break;
  }
  win_ps2.pending=0;
 }
 return wr(0x681e,ip+len);
}
