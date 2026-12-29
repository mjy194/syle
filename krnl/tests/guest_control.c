#include "../../hvpp/vm/guest_control.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#define E(x) (-(int64_t)SYLE_GUEST_##x)

struct fake {
    int fail_prepare, fail_start, fail_stop, fail_release;
    unsigned allocated, running, calls;
    char trace[256];
    bool reenter;
    uint64_t active_handle;
};

static void event(struct fake *f, char v) {
    assert(f->calls + 1 < sizeof f->trace);
    f->trace[f->calls++] = v;
    f->trace[f->calls] = 0;
}

static void reset_trace(struct fake *f) {
    f->calls = 0;
    f->trace[0] = 0;
}

static int prepare(void *ctx, uint64_t profile) {
    struct fake *f = ctx;
    event(f, 'p');
    assert(profile == SYLE_GUEST_BOOT_PROFILE);
    assert(!f->allocated);
    f->allocated = 1;
    if (f->reenter)
        assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EBUSY));
    return f->fail_prepare;
}

static int start(void *ctx) {
    struct fake *f = ctx;
    event(f, 's');
    assert(f->allocated);
    f->running = f->fail_start != SYLE_GUEST_POWERED_OFF;
    return f->fail_start;
}

static int stop(void *ctx) {
    struct fake *f = ctx;
    event(f, 't');
    if (f->fail_stop)
        return 1;
    f->running = 0;
    return 0;
}

static int release(void *ctx) {
    struct fake *f = ctx;
    event(f, 'r');
    assert(!f->running);
    if (f->fail_release)
        return 1;
    f->allocated = 0;
    return 0;
}

static int space_value = 16;
static int space_calls = 0;
static int space(void *p) {
    struct fake *f = p;
    space_calls++;
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, f->active_handle, 0) == E(EBUSY));
    return space_value;
}

static int queued = -1;
static int send_byte(void *ctx, uint8_t byte) {
    (void)ctx;
    if (queued != -1)
        return (int)E(EBUSY);
    queued = byte;
    return 0;
}

static int recv_byte(void *ctx) {
    (void)ctx;
    if (queued == -1)
        return (int)E(EBUSY);
    int b = queued;
    queued = -1;
    return b;
}

static int run_no_console_mode(void) {
    struct fake f;
    memset(&f, 0, sizeof f);
    const struct guest_backend ops = {
        .prepare = prepare,
        .start = start,
        .stop = stop,
        .release = release,
    };
    assert(hv_management_bind(&ops, &f));
    int64_t h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h == 1);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SEND, (uint64_t)h, 256) == E(EINVAL));
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SEND, (uint64_t)h, 65) == E(ENOTSUP));
    assert(hv_management_call(SYLE_GUEST_CONSOLE_RECV, (uint64_t)h, 0) == E(ENOTSUP));
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == E(ESTATE));
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == E(ENOTSUP));
    assert(hv_management_exit() == 0);
    assert(!f.allocated);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "no-console") == 0)
        return run_no_console_mode();

    /* 1. CREATE 参数校验契约（生产 vmm.cpp 实现）。 */
    const uint64_t max_arg =
        ((uint64_t)SYLE_GUEST_MAX_VCPUS << SYLE_GUEST_CREATE_VCPU_SHIFT) | SYLE_GUEST_BOOT_PROFILE;
    assert(guest_control_create_arg_valid(0, max_arg));
    assert(!guest_control_create_arg_valid(0, max_arg + (1u << SYLE_GUEST_CREATE_VCPU_SHIFT)));
    assert(!guest_control_create_arg_valid(0, max_arg + 1)); /* Nested disabled */
    assert(!guest_control_create_arg_valid(1, max_arg));

    /* 2. 生产 vmm::mgr 注册守卫。 */
    struct fake f;
    memset(&f, 0, sizeof f);
    const struct guest_backend ops = {
        .prepare = prepare,
        .start = start,
        .stop = stop,
        .release = release,
        .console_send = send_byte,
        .console_recv = recv_byte,
        .console_space = space,
    };
    struct guest_backend broken = ops;
    broken.release = 0;
    assert(!hv_management_bind(0, &f));
    assert(!hv_management_bind(&broken, &f));
    assert(hv_management_bind(&ops, &f));
    assert(!hv_management_bind(&ops, &f));

    /* 3. 参数、句柄、重入、基础状态转换与控制台回调。 */
    assert(hv_management_call(999, 0, 0) == E(EINVAL));
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, 2) == E(EINVAL));
    assert(hv_management_call(SYLE_GUEST_CREATE, 1, SYLE_GUEST_BOOT_PROFILE) == E(EINVAL));

    f.reenter = true;
    int64_t h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h == 1);
    f.reenter = false;
    f.active_handle = (uint64_t)h;
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EBUSY));
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == E(ESTATE));
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == E(ESTATE));
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 1) == E(EINVAL));
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h + 1, 0) == E(ENOENT));
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_READY);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == E(ESTATE));

    assert(hv_management_call(SYLE_GUEST_CONSOLE_RECV, (uint64_t)h, 0) == E(EBUSY));
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SEND, (uint64_t)h, 255) == 0);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SEND, (uint64_t)h, 1) == E(EBUSY));
    assert(hv_management_call(SYLE_GUEST_CONSOLE_RECV, (uint64_t)h, 0) == 255);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_RECV, (uint64_t)h, 1) == E(EINVAL));

    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == E(ESTATE));
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h + 1, 0) == E(ENOENT));
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 1) == E(EINVAL));
    assert(!space_calls);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == 16);
    space_value = 0;
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == 0);
    space_value = 17;
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == E(EBACKEND));
    space_value = (int)E(EBUSY);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == E(EBUSY));

    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == 0);
    assert(strcmp(f.trace, "psststr") == 0);
    assert(!f.allocated);
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == E(ENOENT));

    /* 4. POWERED_OFF 语义与重启。 */
    reset_trace(&f);
    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h == 2);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    f.fail_start = SYLE_GUEST_POWERED_OFF;
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == SYLE_GUEST_POWERED_OFF);
    assert(hv_management_powered_off());
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_POWERED_OFF);
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == E(ESTATE));
    assert(f.allocated && !f.running);
    f.fail_start = 0;
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0 && f.running);
    assert(!hv_management_powered_off());
    f.fail_start = SYLE_GUEST_POWERED_OFF;
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == SYLE_GUEST_POWERED_OFF);
    f.fail_start = 0;
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == 0 && !f.allocated);

    /* 5. QUARANTINED 态下 STOP 失败重试恢复（生产 vmm::mgr stop_retry 路径）。 */
    reset_trace(&f);
    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h == 3);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    f.fail_stop = 1;
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_QUARANTINED);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == E(EQUARANTINED));
    /* 修复后端停止故障后，QUARANTINED 下的 STOP 重试应恢复到 STOPPED，且允许重新 START。 */
    f.fail_stop = 0;
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_STOPPED);
    assert(!f.running && f.allocated);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0 && f.running);
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == 0 && !f.allocated);

    /* 6. prepare 失败回滚与隔离滞留：无法释放时阻塞新 CREATE，直至 REAP 成功。 */
    reset_trace(&f);
    f.fail_prepare = 1;
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EBACKEND));
    assert(strcmp(f.trace, "ptr") == 0 && !f.allocated);
    f.fail_stop = 1;
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EQUARANTINED));
    assert(f.allocated);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EBUSY));
    assert(hv_management_call(SYLE_GUEST_REAP, 1, 0) == E(EINVAL));
    assert(hv_management_call(SYLE_GUEST_REAP, 0, 0) == E(EQUARANTINED));
    f.fail_stop = 0;
    f.fail_prepare = 0;
    assert(hv_management_call(SYLE_GUEST_REAP, 0, 0) == 0 && !f.allocated);
    assert(hv_management_call(SYLE_GUEST_REAP, 0, 0) == 0);

    /* 7. start 失败进入 terminal 隔离：拒绝 STOP 重试，仅允许通过 DESTROY/REAP 按序停止与释放。 */
    reset_trace(&f);
    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h > 0);
    f.fail_start = 1;
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == E(EBACKEND));
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_QUARANTINED);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == E(EQUARANTINED));
    f.fail_start = 0;
    f.fail_stop = 1;
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(f.allocated && f.running);
    f.fail_stop = 0;
    f.fail_release = 1;
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(f.allocated && !f.running);
    f.fail_release = 0;
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == 0 && !f.allocated);

    /* 8. hv_disable / hv_enable 与 hv_management_exit 隔离重试与关闭后 EPERM。 */
    assert(hv_disable() == 0);
    assert(hv_enable() == 0);
    assert(!hv_management_bind(&ops, &f));
    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h > 0);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    f.fail_stop = 1;
    assert(hv_disable() == E(EQUARANTINED) && f.allocated);
    assert(hv_enable() == E(EQUARANTINED));
    f.fail_stop = 0;
    assert(hv_disable() == 0 && !f.allocated);
    assert(hv_enable() == 0);

    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h > 0);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    f.fail_stop = 1;
    assert(hv_management_exit() == E(EQUARANTINED) && f.allocated);
    f.fail_stop = 0;
    assert(hv_management_exit() == 0 && !f.allocated);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EPERM));
    assert(hv_management_exit() == E(EPERM));

    puts("guest_control: production vmm::mgr C-ABI lifecycle/quarantine/stop-retry/exit tests PASS");
    return 0;
}
