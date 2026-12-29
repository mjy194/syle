#include "../../hvpp/vm/guest_control.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#define E(x) (-(int64_t)SYLE_GUEST_##x)

struct fake {
    int fail_prepare;
    int fail_start;
    int fail_stop;
    int fail_release;
    unsigned allocated;
    unsigned running;
    unsigned calls;
    unsigned stops;
    unsigned releases;
    char trace[256];
    bool reenter;
    int space_value;
    int space_calls;
    uint64_t active_handle;
    int queued;
};

static void event(struct fake *f, char v) {
    assert(f->calls + 1 < sizeof(f->trace));
    f->trace[f->calls++] = v;
    f->trace[f->calls] = '\0';
}

static void reset_trace(struct fake *f) {
    f->calls = 0;
    f->trace[0] = '\0';
}

static int prepare(void *ctx, uint64_t profile) {
    struct fake *f = (struct fake *)ctx;
    event(f, 'p');
    assert(profile == SYLE_GUEST_BOOT_PROFILE);
    assert(!f->allocated);
    f->allocated = 1;
    if (f->reenter)
        assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EBUSY));
    return f->fail_prepare;
}

static int start(void *ctx) {
    struct fake *f = (struct fake *)ctx;
    event(f, 's');
    assert(f->allocated);
    f->running = (f->fail_start != SYLE_GUEST_POWERED_OFF) ? 1u : 0u;
    return f->fail_start;
}

static int stop(void *ctx) {
    struct fake *f = (struct fake *)ctx;
    event(f, 't');
    ++f->stops;
    if (f->fail_stop)
        return 1;
    f->running = 0;
    return 0;
}

static int release(void *ctx) {
    struct fake *f = (struct fake *)ctx;
    event(f, 'r');
    ++f->releases;
    assert(!f->running);
    if (f->fail_release)
        return 1;
    f->allocated = 0;
    return 0;
}

static int space(void *ctx) {
    struct fake *f = (struct fake *)ctx;
    ++f->space_calls;
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, f->active_handle, 0) == E(EBUSY));
    return f->space_value;
}

static int send_byte(void *ctx, uint8_t byte) {
    struct fake *f = (struct fake *)ctx;
    if (f->queued != -1)
        return (int)E(EBUSY);
    f->queued = byte;
    return 0;
}

static int recv_byte(void *ctx) {
    struct fake *f = (struct fake *)ctx;
    if (f->queued == -1)
        return (int)E(EBUSY);
    int b = f->queued;
    f->queued = -1;
    return b;
}

int main(void) {
    const uint64_t max_arg =
        ((uint64_t)SYLE_GUEST_MAX_VCPUS << SYLE_GUEST_CREATE_VCPU_SHIFT) | SYLE_GUEST_BOOT_PROFILE;
    assert(guest_control_create_arg_valid(0, max_arg));
    assert(!guest_control_create_arg_valid(0, max_arg + (1u << SYLE_GUEST_CREATE_VCPU_SHIFT)));
    assert(!guest_control_create_arg_valid(0, max_arg + 1)); /* Nested disabled */
    assert(!guest_control_create_arg_valid(1, max_arg));

    struct fake f;
    memset(&f, 0, sizeof(f));
    f.space_value = 16;
    f.queued = -1;

    const struct guest_backend ops = {
        .prepare = prepare,
        .start = start,
        .stop = stop,
        .release = release,
        .console_send = send_byte,
        .console_recv = recv_byte,
        .console_space = space,
    };

    /* 未注册前启用与调用必须被拒绝，且缺回调后端不可绑定。 */
    assert(hv_enable() == E(ENOTSUP));
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(ENOTSUP));
    assert(!hv_management_bind(NULL, &f));
    struct guest_backend broken = ops;
    broken.release = NULL;
    assert(!hv_management_bind(&broken, &f));

    /* 绑定生产 vmm::mgr 单例并验证重复绑定被拒绝。 */
    assert(hv_management_bind(&ops, &f));
    assert(!hv_management_bind(&ops, &f));

    /* 参数合法性检查。 */
    assert(hv_management_call(999, 0, 0) == E(EINVAL));
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, 2) == E(EINVAL));
    assert(hv_management_call(SYLE_GUEST_CREATE, 1, SYLE_GUEST_BOOT_PROFILE) == E(EINVAL));
    assert(f.calls == 0);

    /* CREATE 重入守卫、控制台边界检查、正常启停与销毁。 */
    f.reenter = true;
    int64_t h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h == 1);
    f.active_handle = (uint64_t)h;
    f.reenter = false;
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EBUSY));
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == E(ESTATE));
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 1) == E(EINVAL));
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h + 1, 0) == E(ENOENT));
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_READY);
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == E(ESTATE));
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SEND, (uint64_t)h, 256) == E(EINVAL));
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
    assert(f.space_calls == 0);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == 16);
    f.space_value = 0;
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == 0);
    f.space_value = 17;
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == E(EBACKEND));
    f.space_value = (int)E(EBUSY);
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SPACE, (uint64_t)h, 0) == E(EBUSY));
    f.space_value = 16;

    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == 0);
    assert(strcmp(f.trace, "psststr") == 0);
    assert(!f.allocated);
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == E(ENOENT));

    /* POWERED_OFF 转换、状态查询与重新启动。 */
    reset_trace(&f);
    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h == 2);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    f.fail_start = SYLE_GUEST_POWERED_OFF;
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == SYLE_GUEST_POWERED_OFF);
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_POWERED_OFF);
    assert(hv_management_powered_off());
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == E(ESTATE));
    assert(f.allocated && !f.running);
    f.fail_start = 0;
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0 && f.running);
    assert(!hv_management_powered_off());
    f.fail_start = SYLE_GUEST_POWERED_OFF;
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == SYLE_GUEST_POWERED_OFF);
    f.fail_start = 0;
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == 0 && !f.allocated);

    /* 生产 vmm::mgr 隔离态 STOP 重试契约（quarantine_stage::stop_retry -> STOPPED -> START）。 */
    reset_trace(&f);
    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h == 3);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    f.fail_stop = 1;
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_QUARANTINED);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(hv_management_call(SYLE_GUEST_STEP, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(hv_management_call(SYLE_GUEST_CONSOLE_SEND, (uint64_t)h, 65) == E(EQUARANTINED));
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == E(EQUARANTINED));
    f.fail_stop = 0;
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == 0);
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_STOPPED);
    assert(!f.running && f.allocated);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0 && f.running);
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == 0 && !f.allocated);

    /* prepare 失败回滚；若回滚失败则保持隔离并阻塞重建，待 REAP 重试释放。 */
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

    /* start 失败进入 terminal 隔离态：STOP 不可恢复，必须通过 DESTROY 先 stop 再 release。 */
    reset_trace(&f);
    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h > 0);
    f.fail_start = 1;
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == E(EBACKEND));
    f.fail_start = 0;
    assert(hv_management_call(SYLE_GUEST_STATUS, (uint64_t)h, 0) == SYLE_GUEST_QUARANTINED);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(hv_management_call(SYLE_GUEST_STOP, (uint64_t)h, 0) == E(EQUARANTINED));
    f.fail_stop = 1;
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(f.allocated && f.running);
    f.fail_stop = 0;
    f.fail_release = 1;
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == E(EQUARANTINED));
    assert(f.allocated && !f.running);
    const unsigned stops_before_release_retry = f.stops;
    f.fail_release = 0;
    assert(hv_management_call(SYLE_GUEST_DESTROY, (uint64_t)h, 0) == 0);
    assert(!f.allocated && f.stops == stops_before_release_retry);

    /* hv_disable / hv_enable 派生状态转换与 hv_management_exit 隔离重试。 */
    assert(hv_disable() == 0);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(ENOTSUP));
    assert(hv_enable() == 0);
    assert(!hv_management_bind(&ops, &f));
    h = hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE);
    assert(h > 0);
    assert(hv_management_call(SYLE_GUEST_START, (uint64_t)h, 0) == 0);
    f.fail_stop = 1;
    assert(hv_management_exit() == E(EQUARANTINED));
    assert(f.allocated);
    f.fail_stop = 0;
    assert(hv_management_exit() == 0);
    assert(!f.allocated);
    assert(hv_management_call(SYLE_GUEST_CREATE, 0, SYLE_GUEST_BOOT_PROFILE) == E(EPERM));
    assert(hv_management_exit() == E(EPERM));

    puts("guest_control: production vmm::mgr C-ABI lifecycle, QUARANTINED STOP retry, rollback & exit PASS");
    return 0;
}
