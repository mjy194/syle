/* Execute the real manager with a scripted int 0x80 replacement. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#define SYLE_MULTI_VM
#define SYLE_NESTED_VMX
#include "../guest.h"
#include "../../../include/syle/host_console.h"

static char serial[8192];
static size_t length;
static const char *keys;
static jmp_buf done;
static uint64_t current[2], next_handle;
static unsigned state[2], rounds, steps[2], reads[2], destroyed[2], sent;
static int round_error;
static int fail_create = 1;
static int fail_send, fail_destroy;

static int64_t dispatch(uint64_t op, uint64_t h, uint64_t arg) {
    if (op == 1) {
        assert(arg <= 256 && length + arg < sizeof serial);
        memcpy(serial + length, (const void *)(uintptr_t)h, arg);
        length += arg;
        return (int64_t)arg;
    }
    if (op == 3) {
        assert(!h && !arg && !current[0] && !current[1]);
        longjmp(done, 1);
    }
    if (op == SYLE_HOST_CONSOLE_RECV) {
        assert(*keys);
        return *keys++;
    }
    if (op == SYLE_GUEST_CREATE || op == SYLE_GUEST_CREATE_SECONDARY) {
        unsigned id = op == SYLE_GUEST_CREATE_SECONDARY;
        assert(!h && !current[id] && arg == (!id && !next_handle ? 2u : 1u));
        if (id && fail_create) {
            fail_create = 0;
            state[id] = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        assert(state[id] != SYLE_GUEST_QUARANTINED);
        state[id] = SYLE_GUEST_READY;
        current[id] = ++next_handle;
        return (int64_t)current[id];
    }
    if (op == SYLE_GUEST_REAP_SECONDARY) {
        assert(!arg && !h && state[1] == SYLE_GUEST_QUARANTINED);
        state[1] = SYLE_GUEST_EMPTY;
        return 0;
    }
    assert(h && (h == current[0] || h == current[1]));
    unsigned id = h == current[1];
    switch (op) {
    case SYLE_GUEST_START:
        assert(state[id] == SYLE_GUEST_READY || state[id] == SYLE_GUEST_STOPPED || state[id] == SYLE_GUEST_POWERED_OFF);
        state[id] = SYLE_GUEST_RUNNING;
        return 0;
    case SYLE_GUEST_STOP:
        assert(state[id] == SYLE_GUEST_RUNNING);
        state[id] = SYLE_GUEST_STOPPED;
        return 0;
    case SYLE_GUEST_ROUND:
        assert(!id && arg == current[1] && state[0] == SYLE_GUEST_RUNNING && state[1] == SYLE_GUEST_RUNNING);
        ++rounds;
        if (round_error) {
            int result = round_error;
            round_error = 0;
            state[0] = result < 0 ? SYLE_GUEST_QUARANTINED : SYLE_GUEST_POWERED_OFF;
            return result;
        }
        return 0;
    case SYLE_GUEST_STATUS: return state[id];
    case SYLE_GUEST_STEP:
        assert(state[id] == SYLE_GUEST_RUNNING && state[!id] != SYLE_GUEST_RUNNING);
        ++steps[id];
        return 0;
    case SYLE_GUEST_CONSOLE_RECV:
        if (reads[id]++ == 0) return id ? 255 : 0;
        return -SYLE_GUEST_EBUSY;
    case SYLE_GUEST_CONSOLE_SPACE: return 1;
    case SYLE_GUEST_CONSOLE_SEND:
        assert(id && arg == 'q');
        ++sent;
        if (fail_send) return -SYLE_GUEST_EBACKEND;
        return 0;
    case SYLE_GUEST_DESTROY:
        if (fail_destroy) {
            fail_destroy = 0;
            state[id] = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        state[id] = SYLE_GUEST_EMPTY;
        current[id] = 0;
        ++destroyed[id];
        return 0;
    default: assert(0); return -1;
    }
}

#define syle_guest_call dispatch
#include "../firmware_manual.c"

int main(void) {
    keys = "nsbcrcsapbiq\035asbdcsq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(rounds && steps[0] && steps[1] && sent == 1 && destroyed[0] == 1 && destroyed[1] == 2);
    assert(strstr(serial, "GUEST.A 00\n") && strstr(serial, "GUEST.B ff\n"));
    assert(strstr(serial, "M5 B reaped") && strstr(serial, "M5 closed"));
    round_error = SYLE_GUEST_POWERED_OFF;
    keys = "csbcsasq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(strstr(serial, "M5 A powered off"));
    round_error = -SYLE_GUEST_EBACKEND;
    keys = "csbcsadq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(strstr(serial, "M5 execution failed") && strstr(serial, "M5 A failed"));
    fail_send = fail_destroy = 1;
    keys = "bcsiqqd\035ddq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(!*keys && sent == 2 && !fail_destroy && strstr(serial, "M5 B console failed"));
    puts("M5 Ring3: paired execution, independent lifecycle, console framing and quarantine retry PASS");
    return 0;
}
