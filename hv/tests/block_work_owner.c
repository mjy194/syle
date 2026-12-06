#include "../../hvpp/vm/persistent_runtime.h"
#include "firmware_vm_fixture.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct vm_device_state a_devices,b_devices;
VM_TEST_FIXTURE(a,0); VM_TEST_FIXTURE(b,0);
static uint64_t fmp_tsc(void){static uint64_t ticks;return ++ticks;}
static bool checkpoint_ok=true,irq_ok=true,queue_ok=true;
static unsigned irq_calls;
static bool host_log_checkpoint(void){return checkpoint_ok;}
static void log_text(const char *text){(void)text;}
static bool persistent_irq(struct firmware_vm *vm,bool level){assert(vm==&a||vm==&b);(void)level;irq_calls++;return irq_ok;}
int vrwt_service_one(struct vrwt *disk){disk->pending=false;return queue_ok?1:-1;}
bool vrwt_irq(const struct vrwt *disk){(void)disk;return false;}
struct task {void (*work)(void*);void *context;unsigned calls,flushes;bool reject,fail_flush;};
static struct task tasks[2];
static struct task *task_for(struct host_block_binding *binding){
 assert(binding==&a.devices->backing||binding==&b.devices->backing);
 return &tasks[binding==&b.devices->backing];
}
enum host_block_progress host_block_service(struct host_block_binding *binding,
 void (*work)(void*),void *context){
 struct task *task=task_for(binding);task->calls++;
 if(task->reject)return HOST_BLOCK_REJECTED;
 if(work){
  assert(!task->work&&!binding->pending);
  assert(context==(binding==&a.devices->backing?&a:&b));
  task->work=work;task->context=context;binding->pending=true;
  return HOST_BLOCK_PENDING;
 }
 assert(task->work&&binding->pending&&!context);
 task->work(task->context);task->work=0;task->context=0;binding->pending=false;
 return HOST_BLOCK_DONE;
}
static bool flush(void *context){
 struct task *task=context;task->flushes++;return !task->fail_flush;
}
static bool persistent_checkpoint(void *context){(void)context;return host_log_checkpoint();}
static bool persistent_job_irq(void *context,bool level){return persistent_irq(context,level);}
static uint64_t persistent_job_clock(void *context){(void)context;return fmp_tsc();}
static void persistent_shutdown_flushed(void *context){(void)context;log_text("FMG.S5_DISK_FLUSHED\n");}
static void persistent_job(void *context){
 const struct firmware_block_work_ops ops={
  .context=context,.checkpoint=persistent_checkpoint,.irq=persistent_job_irq,
  .clock=persistent_job_clock,.shutdown_flushed=persistent_shutdown_flushed,
 };
 syle_persistent_job(context,&ops);
}

static bool persistent_busy(const struct firmware_vm *vm){
 const struct syle_persistent_work_ops ops={.busy=firmware_block_work_busy};
 return syle_persistent_busy(&vm->devices->backing,vm->devices->state?&vm->devices->state->block_work:0,vm->devices->disk,&ops);
}
static bool persistent_service(struct firmware_vm *vm){
 const struct syle_persistent_work_ops ops={.service=firmware_block_work_service};
 return syle_persistent_service(&vm->devices->backing,vm->devices->state?&vm->devices->state->block_work:0,
                                vm->devices->disk,persistent_job,vm,&ops);
}
static bool persistent_drain(struct firmware_vm *vm){
 const struct syle_persistent_work_ops ops={firmware_block_work_busy,firmware_block_work_service};
 return syle_persistent_drain(&vm->devices->backing,vm->devices->state?&vm->devices->state->block_work:0,
                              vm->devices->disk,persistent_job,vm,&ops);
}
int main(void){
 /* Retained host storage can outlive the retired VM bank between warm starts. */
 assert(persistent_drain(&a));
 a.devices->backing.pending=true;
 assert(!persistent_drain(&a));
 a.devices->backing.pending=false;
 firmware_vm_bind_devices(&a,&a_devices);firmware_vm_bind_devices(&b,&b_devices);
 a.devices->disk->deferred=b.devices->disk->deferred=true;
 a.devices->backing.store.ctx=&tasks[0];a.devices->backing.store.flush=flush;
 b.devices->backing.store.ctx=&tasks[1];b.devices->backing.store.flush=flush;
 a.devices->state->block_work.checkpoint_pending=true;
 b.devices->state->block_work.shutdown_barrier=true;
 assert(persistent_service(&a)&&a.devices->state->block_work.active);
 assert(persistent_service(&b)&&b.devices->state->block_work.active);
 unsigned calls=tasks[1].calls;
 assert(persistent_drain(&a)&&!persistent_busy(&a));
 assert(tasks[1].calls==calls&&b.devices->state->block_work.active&&b.devices->state->block_work.shutdown_barrier);
 tasks[1].reject=true;
 assert(!persistent_drain(&b)&&b.devices->state->block_work.active&&b.devices->backing.pending);
 assert(tasks[1].context==&b);
 tasks[1].reject=false;
 assert(persistent_drain(&b)&&!persistent_busy(&b));
 assert(tasks[1].flushes==1&&!tasks[0].flushes);
 assert(!b.devices->state->block_work.checkpoint_pending);
 a.devices->state->block_work.shutdown_barrier=true;tasks[0].fail_flush=true;
 assert(!persistent_drain(&a));
 assert(a.devices->disk->failed&&!a.devices->state->block_work.active);
 assert(!strcmp(a.devices->state->block_work.failure,"shutdown_flush"));
 assert(!b.devices->disk->failed&&!b.devices->state->block_work.failure);
 b.devices->disk->pending=true;
 assert(persistent_drain(&b)&&!b.devices->disk->pending);
 assert(b.devices->state->block_work.ticks==1&&b.devices->state->block_work.max_ticks==1);
 assert(!a.devices->state->block_work.ticks&&!a.devices->state->block_work.max_ticks);
 b.devices->disk->pending=true;assert(persistent_drain(&b));
 assert(b.devices->state->block_work.ticks==2&&b.devices->state->block_work.max_ticks==1);
 /* A stopped VM may rebuild its work state without resetting its peer. */
 a.devices->state->block_work=(struct firmware_block_work){0};
 assert(b.devices->state->block_work.ticks==2&&b.devices->state->block_work.max_ticks==1);
 a.devices->disk->failed=false;a.devices->state->block_work.checkpoint_pending=true;checkpoint_ok=false;
 assert(persistent_drain(&a)&&a.devices->state->block_work.checkpoint_failed&&!a.devices->disk->failed);
 assert(!b.devices->state->block_work.checkpoint_failed);checkpoint_ok=true;
 queue_ok=false;a.devices->disk->pending=true;unsigned before_irq=irq_calls;
 assert(!persistent_drain(&a)&&a.devices->disk->failed&&irq_calls==before_irq);
 assert(!strcmp(a.devices->state->block_work.failure,"virtqueue")&&!b.devices->disk->failed);
 queue_ok=true;irq_ok=false;b.devices->disk->pending=true;
 assert(!persistent_drain(&b)&&b.devices->disk->failed&&irq_calls==before_irq+1);
 assert(!strcmp(b.devices->state->block_work.failure,"completion_irq"));
 puts("block work: VM context, independent tasks, retained pending on rejection, drain/checkpoint/flush isolation PASS");
}
