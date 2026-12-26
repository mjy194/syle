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
static uint64_t current[3], next_handle;
static unsigned state[3], rounds, steps[3], reads[3], destroyed[3], sent;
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
        assert(!h && !arg && !current[0] && !current[1] && !current[2]);
        longjmp(done, 1);
    }
    if (op == SYLE_HOST_CONSOLE_RECV) {
        assert(*keys);
        return *keys++;
    }
    unsigned mask = 0;
    for (unsigned i = 0; i < 3; ++i)
        if (state[i] == SYLE_GUEST_RUNNING) mask |= 1u << i;
    unsigned target = 0;
#ifdef SYLE_VM_POOL
    if (op == SYLE_GUEST_CREATE_TERTIARY || op == SYLE_GUEST_REAP_TERTIARY) {
        target = 2;
        op = op == SYLE_GUEST_CREATE_TERTIARY ? SYLE_GUEST_CREATE : SYLE_GUEST_REAP;
    }
    if (op == SYLE_GUEST_ROUND_POOL) {
        assert(!h && arg == mask && (mask & (mask - 1)));
#else
    if (op == SYLE_GUEST_ROUND) {
        assert(mask == 3 && h == current[0] && arg == current[1]);
#endif
        ++rounds;
        if (round_error) {
            int result = round_error;
            round_error = 0;
            state[0] = result < 0 ? SYLE_GUEST_QUARANTINED : SYLE_GUEST_POWERED_OFF;
            return result;
        }
        return 0;
    }
    if (op == SYLE_GUEST_CREATE_SECONDARY || op == SYLE_GUEST_REAP_SECONDARY) target = 1;
    if (op == SYLE_GUEST_CREATE || op == SYLE_GUEST_CREATE_SECONDARY) {
        unsigned id = target;
        assert(!h && !current[id] && arg == ((!id && !next_handle) || (id == 2 && !destroyed[2]) ? 2u : 1u));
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
    if (target) {
        assert(!arg && !h && state[target] == SYLE_GUEST_QUARANTINED);
        state[target] = SYLE_GUEST_EMPTY;
        return 0;
    }
    unsigned id = h == current[2] ? 2 : h == current[1];
    assert(h && h == current[id]);
    switch (op) {
    case SYLE_GUEST_START:
        assert(state[id] == SYLE_GUEST_READY || state[id] == SYLE_GUEST_STOPPED || state[id] == SYLE_GUEST_POWERED_OFF);
        state[id] = SYLE_GUEST_RUNNING;
        return 0;
    case SYLE_GUEST_STOP:
        assert(state[id] == SYLE_GUEST_RUNNING);
        state[id] = SYLE_GUEST_STOPPED;
        return 0;
    case SYLE_GUEST_STATUS: return state[id];
    case SYLE_GUEST_STEP:
        assert(mask == (1u << id) && !arg);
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
    assert(strstr(serial, MENU "B reaped") && strstr(serial, MENU "closed"));
    round_error = SYLE_GUEST_POWERED_OFF;
    keys = "csbcsasq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(strstr(serial, MENU "A powered off"));
    round_error = -SYLE_GUEST_EBACKEND;
    keys = "csbcsadq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(strstr(serial, MENU "execution failed") && strstr(serial, MENU "A failed"));
    fail_send = fail_destroy = 1;
    keys = "bcsiqqd\035ddq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(!*keys && sent == 2 && !fail_destroy && strstr(serial, MENU "B console failed"));
#ifdef TERTIARY_DISABLED
    keys = "tcsq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(!*keys && strstr(serial, "M6 C unavailable") && !destroyed[2]);
#elif defined(SYLE_VM_POOL)
    length = 0;
    memset(serial, 0, sizeof serial);
    fail_create = fail_destroy = 1;
    keys = "tnrnsiq\035acsbcspapbstddcsq";
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(!*keys && sent == 3 && steps[2] && destroyed[2] == 2);
    assert(strstr(serial, "M6 C reaped") && strstr(serial, "GUEST.C ff\n"));
    assert(strstr(serial, "M6 mask 5\n") && strstr(serial, "M6 mask 6\n") && strstr(serial, "M6 mask 7\n"));
    assert(strstr(serial, "M6 C failed") && strstr(serial, "M6 closed"));
#endif
    puts(MENU "Ring3: independent lifecycle, console framing and quarantine retry PASS");
    return 0;
}
