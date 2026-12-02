/* Tagged userspace benchmark windows. All values use the 100 ns reference
 * and are aggregated in memory, so reporting stays off the measured path. */
#define L1_LATENCY_CPUID UINT32_C(0x4f53594c)
static struct l1_latency {
 uint64_t begin,end,last_slot_end,wait,wait_max,slots,pauses;
 uint64_t irq_pending,poll_delay_max,inject_delay_max,irqs,last_irq;
 uint64_t timer_periodic,timer_oneshot;
 uint64_t blocked_age,blocked_rip,blocked_exit,blocked_operand,blocked_gate;
 bool active,runnable;
} l1_latency[FW_CPU_CAPACITY];

static void l1_latency_slot(unsigned id,bool entering,bool runnable,uint64_t now){
 struct l1_latency *t=&l1_latency[id];
 if(!t->active)return;
 if(entering){
  if(t->runnable&&now>=t->last_slot_end){
   uint64_t delay=now-t->last_slot_end;
   t->wait+=delay;
   if(delay>t->wait_max)t->wait_max=delay;
  }
  t->slots++;
 }else{
  t->last_slot_end=now;
  t->runnable=runnable;
 }
}

static bool l1_latency_cpuid(unsigned id,uint32_t leaf,uint32_t sub,struct fcp_result *r){
 if(leaf!=L1_LATENCY_CPUID||(sub!=1&&sub!=2)||!firmware_vm.smp.handoff)return false;
 struct lhc_sample sample;
 if(!clock_source.sample(clock_source.ctx,&sample))return false;
 struct l1_latency *t=&l1_latency[id];
 if(sub==1)*t=(struct l1_latency){.begin=sample.tsc,.active=true};
 else if(t->active){t->end=sample.tsc;t->active=false;}
 *r=(struct fcp_result){.a=L1_LATENCY_CPUID,.b=(uint32_t)sample.tsc,.c=sample.tsc>>32,.d=id};
 return true;
}
