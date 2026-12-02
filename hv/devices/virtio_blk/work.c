#include "work.h"

bool firmware_block_work_busy(const struct firmware_block_work *work,const struct vrwt *disk){
    return work->active||work->checkpoint_pending||work->shutdown_barrier||
           (disk->deferred&&disk->pending);
}
bool firmware_block_work_service(struct firmware_block_work *work,struct vrwt *disk,
                                struct host_block_binding *binding,void (*job)(void*),void *context){
    if(disk->deferred&&firmware_block_work_busy(work,disk)){
        enum host_block_progress progress=host_block_service(binding,work->active?0:job,work->active?0:context);
        if(progress==HOST_BLOCK_REJECTED)return false;
        work->active=progress==HOST_BLOCK_PENDING;
    }
    return !disk->failed;
}
void firmware_block_work_run(struct firmware_block_work *work,struct vrwt *disk,
                            const struct vrw_store *store,const struct firmware_block_work_ops *ops){
    if(work->checkpoint_pending){
        work->checkpoint_pending=false;
        work->checkpoint_failed=!ops->checkpoint(ops->context);
    }else if(work->shutdown_barrier&&!disk->pending){
        work->shutdown_barrier=false;
        if(!store->flush(store->ctx)){work->failure="shutdown_flush";disk->failed=true;}
        else{
            ops->shutdown_flushed(ops->context);
            work->checkpoint_pending=true;
        }
    }else{
        uint64_t start=ops->clock(ops->context);
        if(vrwt_service_one(disk)<0){
            work->failure="virtqueue";disk->failed=true;
        }else if(!ops->irq(ops->context,vrwt_irq(disk))){
            work->failure="completion_irq";disk->failed=true;
        }
        uint64_t ticks=ops->clock(ops->context)-start;
        work->ticks+=ticks;
        if(ticks>work->max_ticks)work->max_ticks=ticks;
    }
}
