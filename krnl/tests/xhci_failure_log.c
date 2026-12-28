#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../devices/virtio_blk/xhci_bot.c"
#include "../devices/host_block.c"

/* The task-only binding owns no overlay pages. Any PMM release is a test failure. */
int krnl_dev_free_page(uint64_t address) {
    (void)address;
    abort();
}

static unsigned progress;
static unsigned closes;
static bool close_binding(void){closes++;return true;}
static void pending_transfer(void *context) {
    unsigned *count=context;assert(count);
    assert(!xhci_finish_task(UINT64_MAX)); /* No recursive stack switch. */
    for (unsigned i=0; i<8; i++) {
        assert(usb_work_context==context);
        (*count)++;
        usb_yield();
    }
    (*count)++;
}
int main(void) {
    assert(xhci_finish_task(0));
    assert(!syle_xhci_service(pending_transfer,&progress));
    assert(progress==1 && usb_work==pending_transfer && !usb_running);
    unsigned other=0;
    assert(!syle_xhci_service(pending_transfer,&other));
    assert(!syle_xhci_service(0,&other));
    assert(usb_work_context==&progress&&!other);
    assert(!xhci_finish_task(0));
    assert(progress==1 && usb_work==pending_transfer); /* Timeout preserves task. */
    assert(xhci_finish_task(UINT64_MAX));
    assert(progress==9 && !usb_work && !usb_running);
    /* The worker stack is reusable after a drain. */
    assert(!syle_xhci_service(pending_transfer,&progress));
    assert(xhci_finish_task(UINT64_MAX));
    assert(progress==18 && !usb_work);
    /* The public binding retains ownership when a failure-side drain finishes
     * its real cooperative task before the coordinator next polls it. */
    struct host_block_binding binding={.close=close_binding,.service=syle_xhci_service};
    assert(host_block_service(&binding,pending_transfer,&progress)==HOST_BLOCK_PENDING);
    assert(binding.pending&&!host_block_close(&binding)&&!closes);
    assert(xhci_finish_task(UINT64_MAX));
    assert(progress==27&&!usb_work&&binding.pending);
    assert(!host_block_close(&binding)&&!closes);
    assert(host_block_service(&binding,0,0)==HOST_BLOCK_DONE);
    assert(host_block_close(&binding)&&closes==1);
    assert(!usb_work_context);
    assert(!syle_xhci_service(pending_transfer,&other));
    assert(other==1&&usb_work_context==&other);
    assert(xhci_finish_task(UINT64_MAX));
    assert(other==9&&progress==27&&!usb_work_context);
    puts("xhci task drain: context retained across yields/rejected replacement, cleared on completion and reused PASS");
}
