/* Included by the manual Ring3 profile only for SYLE_MULTI_VM. The VMM
 * owns all state transitions. Keep handles even after a failed destroy. */
struct slot {
    uint64_t handle;
    bool running, retained;
};

static void report(unsigned id, const char *message) {
    print(id ? "\nM5 B " : "\nM5 A ");
    print(message);
    print("\n");
}

/* A single write is limited to 256 bytes. Encode arbitrary guest bytes so
 * guest control characters and split UART lines cannot issue host markers. */
static bool drain(unsigned id, uint64_t handle) {
    const char *hex = "0123456789abcdef";
    char line[256] = "GUEST.A ";
    line[6] = (char)('A' + id);
    unsigned n = 8;
    while (n + 2 < sizeof line) {
        int64_t byte = syle_guest_call(SYLE_GUEST_CONSOLE_RECV, handle, 0);
        if (byte == -SYLE_GUEST_EBUSY) break;
        if (byte < 0 || byte > 255) return false;
        line[n++] = hex[byte >> 4];
        line[n++] = hex[byte & 15];
    }
    if (n == 8) return true;
    line[n++] = '\n';
    return syle_guest_call(1, (uintptr_t)line, n) == n;
}

static bool release(struct slot *slot, unsigned id) {
    if (!slot->handle && !slot->retained) return true;
    unsigned op = slot->handle ? SYLE_GUEST_DESTROY :
                  (id ? SYLE_GUEST_REAP_SECONDARY : SYLE_GUEST_REAP);
    if (syle_guest_call(op, slot->handle, 0)) return false;
    *slot = (struct slot){0};
    return true;
}

static void refresh(struct slot *slot, unsigned id) {
    int64_t status = syle_guest_call(SYLE_GUEST_STATUS, slot->handle, 0);
    if (status == -SYLE_GUEST_EBUSY) return;
    slot->running = status == SYLE_GUEST_RUNNING;
    if (!slot->running)
        report(id, status == SYLE_GUEST_POWERED_OFF ? "powered off" : "failed");
}

static void command(struct slot *slot, unsigned id, int key) {
    if (!slot->handle && !slot->retained && (key == 'c'
#ifdef SYLE_NESTED_VMX
        || (!id && key == 'n')
#endif
        )) {
        int64_t result = syle_guest_call(id ? SYLE_GUEST_CREATE_SECONDARY : SYLE_GUEST_CREATE,
                                         0, key == 'n' ? SYLE_GUEST_NESTED_BOOT_PROFILE : SYLE_GUEST_BOOT_PROFILE);
        if (result > 0) {
            slot->handle = (uint64_t)result;
            report(id, "ready");
            return;
        }
        slot->retained = result == -SYLE_GUEST_EQUARANTINED;
    } else if (slot->handle && !slot->running && key == 's') {
        int64_t rc = syle_guest_call(SYLE_GUEST_START, slot->handle, 0);
        if (!rc || rc == SYLE_GUEST_POWERED_OFF) {
            slot->running = !rc;
            report(id, rc ? "powered off" : "running");
            return;
        }
    } else if (slot->running && key == 'p') {
        if (!syle_guest_call(SYLE_GUEST_STOP, slot->handle, 0)) {
            slot->running = false;
            report(id, "paused");
            return;
        }
    } else if ((key == 'd' && slot->handle) || (key == 'r' && slot->retained)) {
        if (release(slot, id)) {
            report(id, key == 'd' ? "destroyed" : "reaped");
            return;
        }
    } else {
        report(id, "unavailable");
        return;
    }
    report(id, "failed");
    if (slot->handle) refresh(slot, id);
}

void firmware_lifecycle_main(void) {
    struct slot guests[2] = {0};
    unsigned id = 0, previous = 0;
    bool attached = false, discard = false, failed = false;
    print("\nM5 [a/b] select [c]reate "
#ifdef SYLE_NESTED_VMX
          "[n]ested A "
#endif
          "[s]tart/resume [p]ause [i]nput (Ctrl-] back) [d]estroy [r]eap [q]uit\n");
    for (;;) {
        struct slot *slot = &guests[id];
        unsigned mask = guests[0].running | (guests[1].running << 1);
        if (mask) {
            int64_t rc = mask == 3 ? syle_guest_call(SYLE_GUEST_ROUND, guests[0].handle, guests[1].handle)
                                   : syle_guest_call(SYLE_GUEST_STEP, guests[mask == 2].handle, 0);
            if (rc && rc != SYLE_GUEST_POWERED_OFF && rc != -SYLE_GUEST_EBUSY)
                print("\nM5 execution failed\n");
            if (!rc && mask != previous) {
                print(mask == 3 ? "\nM5 round\n" : mask == 1 ? "\nM5 step A\n" : "\nM5 step B\n");
                previous = mask;
            }
            for (unsigned i = 0; i < 2; ++i) {
                if (!guests[i].running) continue;
                if (rc) refresh(&guests[i], i);
                if ((!rc || rc == SYLE_GUEST_POWERED_OFF) && !drain(i, guests[i].handle)) {
                    report(i, "console failed");
                    guests[i].running = false;
                }
            }
            // After a fault the remaining bytes may still be guest keystrokes.
            // Never reinterpret them as management commands before Ctrl-].
            if (attached && !slot->running) discard = true;
        } else previous = 0;
        if (attached && !discard) {
            int64_t space = syle_guest_call(SYLE_GUEST_CONSOLE_SPACE, slot->handle, 0);
            if (!space) continue;
            if (space < 0) { discard = true; report(id, "console failed"); }
        }
        int64_t key = syle_guest_call(SYLE_HOST_CONSOLE_RECV, 0, 0);
        if (key == SYLE_HOST_CONSOLE_EMPTY) continue;
        if (key < 0 || key > 255) { failed = true; break; }
        if (attached) {
            if (key == 29) { attached = discard = false; report(id, "detached"); }
            else if (!discard && syle_guest_call(SYLE_GUEST_CONSOLE_SEND, slot->handle, key)) {
                discard = true;
                report(id, "console failed");
            }
        } else if (key == 'q') break;
        else if (key == 'a' || key == 'b') {
            id = (unsigned)(key - 'a');
            report(id, "selected");
        } else if (key == 'i' && slot->running) {
            attached = true;
            report(id, "attached");
        } else if (key != '\r' && key != '\n') command(slot, id, (int)key);
    }
    for (unsigned i = 2; i > 0; --i)
        if (!release(&guests[i - 1], i - 1)) failed = true;
    print(failed ? "\nM5 failed\n" : "\nM5 closed\n");
    syle_guest_call(3, failed, 0);
    __builtin_trap();
}
