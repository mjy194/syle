/* Execute the real manager with a scripted int 0x80 replacement. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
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
static int64_t info;
static unsigned menu, slots, widths[3], queries;

static int64_t dispatch(uint64_t op, uint64_t h, uint64_t arg) {
    if (op == SYLE_GUEST_RUNTIME_INFO) {
        assert(!h && !arg);
        ++queries;
        return info;
    }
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
    if (op == SYLE_GUEST_ROUND_POOL || op == SYLE_GUEST_ROUND) {
        if (menu == 3) assert(op == SYLE_GUEST_ROUND_POOL && !h && arg == mask && (mask & (mask - 1)));
        else assert(menu == 2 && op == SYLE_GUEST_ROUND && mask == 3 && h == current[0] && arg == current[1]);
        ++rounds;
        if (round_error) {
            int result = round_error;
            round_error = 0;
            state[0] = result < 0 ? SYLE_GUEST_QUARANTINED : SYLE_GUEST_POWERED_OFF;
            return result;
        }
        return 0;
    }
    if (op == SYLE_GUEST_CREATE_SLOT || op == SYLE_GUEST_CREATE) {
        assert(h < slots && op == (menu >= 2 ? SYLE_GUEST_CREATE_SLOT : SYLE_GUEST_CREATE));
        unsigned id = (unsigned)h;
        if (menu == 3 && slots == 2 && arg == ((4u << 8) | SYLE_GUEST_BOOT_PROFILE) && widths[id] == 1) {
            assert(!current[id] && state[id] == SYLE_GUEST_EMPTY);
            return -SYLE_GUEST_EINVAL;
        }
        unsigned profile = menu >= 2 && ((!id && !next_handle) || (id == 2 && !destroyed[2])) ? 2u : 1u;
        assert(!current[id] && arg == (profile | ((uint64_t)widths[id] << SYLE_GUEST_CREATE_VCPU_SHIFT)));
        if (fail_create && id == (unsigned)fail_create) {
            fail_create = 0;
            state[id] = SYLE_GUEST_QUARANTINED;
            return -SYLE_GUEST_EQUARANTINED;
        }
        assert(state[id] != SYLE_GUEST_QUARANTINED);
        state[id] = SYLE_GUEST_READY;
        current[id] = ++next_handle;
        return (int64_t)current[id];
    }
    if (op == SYLE_GUEST_REAP_SLOT) {
        assert(h < slots && !arg && state[h] == SYLE_GUEST_QUARANTINED);
        state[h] = SYLE_GUEST_EMPTY;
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
        if (menu >= 2 && reads[id]++ == 0) return id ? 255 : 0;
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

static void run(void) {
    unsigned before = queries;
    length = 0;
    memset(serial, 0, sizeof serial);
    if (!setjmp(done)) firmware_lifecycle_main();
    assert(!*keys && queries == before + 1);
}

int main(int argc, char **argv) {
    assert(argc == 2 && strlen(argv[1]) == 2);
    menu = argv[1][0] - '0';
    slots = argv[1][1] - '0';
    info = (1LL << 40) | (slots << 8) | menu;
    if (menu < 2) {
        // First byte is consumed by the single-VM UART availability probe.
        keys = menu ? "?v129\nv128\ncsdq" : "?vcsdq";
        widths[0] = menu ? 128 : 0;
        run();
        assert(strstr(serial, "M2 [c]reate ") && strstr(serial, "M2 closed\n"));
        assert(!!strstr(serial, "[v]CPU count ") == !!menu);
        if (menu) assert(strstr(serial, "invalid vCPU count") && strstr(serial, "vCPU count set"));
        info = -SYLE_GUEST_ENOTSUP;
        keys = "?csdq";
        widths[0] = 0;
        run();
        assert(!strstr(serial, "[v]CPU count ") && strstr(serial, "M2 closed\n"));
        puts("M2 Ring3: runtime menu, count and unsupported fallback PASS");
        return 0;
    }
#ifndef SYLE_NESTED_VMX
    keys = "nbntnq";
    run();
    assert(!next_handle && !strstr(serial, "[n]ested"));
    assert(strstr(serial, "M6 A unavailable") && strstr(serial, "M6 B unavailable") &&
           strstr(serial, "M6 C unavailable"));
    puts("M6 Ring3: nested creation disabled PASS");
    return 0;
#endif
    keys = "nsbcrcsapbiq\035asbdcsq";
    run();
    assert(rounds && steps[0] && steps[1] && sent == 1 && destroyed[0] == 1 && destroyed[1] == 2);
    assert(strstr(serial, "GUEST.A 00\n") && strstr(serial, "GUEST.B ff\n"));
    assert(strstr(serial, menu == 3 ? "M6 B reaped" : "M5 B reaped"));
    assert(strstr(serial, menu == 3 ? "M6 closed" : "M5 closed"));
    round_error = SYLE_GUEST_POWERED_OFF;
    keys = "csbcsasq";
    run();
    assert(strstr(serial, menu == 3 ? "M6 A powered off" : "M5 A powered off"));
    round_error = -SYLE_GUEST_EBACKEND;
    keys = "csbcsadq";
    run();
    assert(strstr(serial, menu == 3 ? "M6 execution failed" : "M5 execution failed"));
    assert(strstr(serial, menu == 3 ? "M6 A failed" : "M5 A failed"));
    fail_send = fail_destroy = 1;
    keys = "bcsiqqd\035ddq";
    run();
    assert(sent == 2 && !fail_destroy && strstr(serial, menu == 3 ? "M6 B console failed" : "M5 B console failed"));
    if (menu == 3 && slots == 2) {
        keys = "tcsq";
        run();
        assert(strstr(serial, "M6 C unavailable") && !destroyed[2]);
        unsigned before = destroyed[0];
        widths[0] = 1;
        keys = "4cr1cq";
        run();
        assert(strstr(serial, "M6 A invalid vCPU count") && strstr(serial, "M6 A unavailable"));
        assert(strstr(serial, "M6 A ready") && strstr(serial, "M6 closed") && destroyed[0] == before + 1);
        keys = "4c1cd1cq";
        run();
        assert(strstr(serial, "M6 A destroyed") && strstr(serial, "M6 closed") && destroyed[0] == before + 3);
    } else if (slots == 3) {
        fail_create = 2;
        fail_destroy = 1;
        keys = "tnrnsiq\035acsbcspapbstddcsq";
        run();
        assert(sent == 3 && steps[2] && destroyed[2] == 2);
        assert(strstr(serial, "M6 C reaped") && strstr(serial, "GUEST.C ff\n"));
        assert(strstr(serial, "M6 mask 5\n") && strstr(serial, "M6 mask 6\n") && strstr(serial, "M6 mask 7\n"));
        assert(strstr(serial, "M6 C failed") && strstr(serial, "M6 closed"));
    }
    widths[0] = 4;
    widths[1] = 2;
    widths[2] = 3;
    keys = slots == 3 ? "4b2t3ac1bctcq" : "4b2ac1bcq";
    run();
    assert(strstr(serial, "A vCPUs 4") && strstr(serial, "B vCPUs 2") && strstr(serial, "A unavailable"));
    if (slots == 3) assert(strstr(serial, "C vCPUs 3"));
    widths[0] = 0;
    keys = "10cq";
    run();
    assert(strstr(serial, "A vCPUs auto"));
    printf("M%u Ring3: %u slots, vCPU selection, console framing and quarantine retry PASS\n", menu + 3, slots);
    return 0;
}
