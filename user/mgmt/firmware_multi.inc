/* The VMM owns all state transitions. Keep handles even after a failed destroy. */
struct slot {
    uint64_t handle;
    bool running, retained;
    unsigned vcpus;
};

static void report(bool pool, unsigned id, const char *message) {
    char prefix[] = "\nM5 A ";
    if (pool) prefix[2] = '6';
    prefix[4] = (char)('A' + id);
    print(prefix);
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
    unsigned op = slot->handle ? SYLE_GUEST_DESTROY : SYLE_GUEST_REAP_SLOT;
    if (syle_guest_call(op, slot->handle ? slot->handle : id, 0)) return false;
    *slot = (struct slot){0};
    return true;
}

static void refresh(struct slot *slot, unsigned id, bool pool) {
    int64_t status = syle_guest_call(SYLE_GUEST_STATUS, slot->handle, 0);
    if (status == -SYLE_GUEST_EBUSY) return;
    slot->running = status == SYLE_GUEST_RUNNING;
    if (!slot->running)
        report(pool, id, status == SYLE_GUEST_POWERED_OFF ? "powered off" : "failed");
}

static void command(struct slot *slot, unsigned id, int key, bool pool) {
    if (!slot->handle && !slot->retained && key >= '0' && key <= '4') {
        slot->vcpus = (unsigned)(key - '0');
        char message[] = "vCPUs 0";
        message[6] = (char)key;
        report(pool, id, slot->vcpus ? message : "vCPUs auto");
        return;
    }
    if (!slot->handle && !slot->retained && (key == 'c'
#ifdef SYLE_NESTED_VMX
        || ((id == 0 || id == 2) && key == 'n')
#endif
        )) {
        uint64_t profile = key == 'n' ? SYLE_GUEST_NESTED_BOOT_PROFILE : SYLE_GUEST_BOOT_PROFILE;
        int64_t result = syle_guest_call(SYLE_GUEST_CREATE_SLOT, id,
                                         profile | ((uint64_t)slot->vcpus << SYLE_GUEST_CREATE_VCPU_SHIFT));
        if (result > 0) {
            slot->handle = (uint64_t)result;
            report(pool, id, "ready");
            return;
        }
        if (result == -SYLE_GUEST_EINVAL) {
            report(pool, id, "invalid vCPU count");
            return;
        }
        slot->retained = result == -SYLE_GUEST_EQUARANTINED;
    } else if (slot->handle && !slot->running && key == 's') {
        int64_t rc = syle_guest_call(SYLE_GUEST_START, slot->handle, 0);
        if (!rc || rc == SYLE_GUEST_POWERED_OFF) {
            slot->running = !rc;
            report(pool, id, rc ? "powered off" : "running");
            return;
        }
    } else if (slot->running && key == 'p') {
        if (!syle_guest_call(SYLE_GUEST_STOP, slot->handle, 0)) {
            slot->running = false;
            report(pool, id, "paused");
            return;
        }
    } else if ((key == 'd' && slot->handle) || (key == 'r' && slot->retained)) {
        if (release(slot, id)) {
            report(pool, id, key == 'd' ? "destroyed" : "reaped");
            return;
        }
    } else {
        report(pool, id, "unavailable");
        return;
    }
    report(pool, id, "failed");
    if (slot->handle) refresh(slot, id, pool);
}

static void firmware_multi(bool pool, unsigned count) {
    struct slot guests[3] = {0};
    unsigned id = 0, previous = 0;
    bool attached = false, discard = false, failed = false;
    print(pool ? "\nM6 [a/b/t] select " : "\nM5 [a/b] select ");
    if (pool && count == 2) print("(C disabled) ");
    print("[c]reate [0-4]vCPUs ");
#ifdef SYLE_NESTED_VMX
    print(count == 3 ? "[n]ested A/C " : "[n]ested A ");
#endif
    print("[s]tart [p]ause [i]nput (Ctrl-] back) [d]estroy [r]eap [q]uit\n");
    for (;;) {
        struct slot *slot = &guests[id];
        unsigned mask = 0, last = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (!guests[i].running) continue;
            mask |= 1u << i;
            last = i;
        }
        if (mask) {
            bool single = mask == (1u << last);
            int64_t rc;
            if (single) rc = syle_guest_call(SYLE_GUEST_STEP, guests[last].handle, 0);
            else if (pool) rc = syle_guest_call(SYLE_GUEST_ROUND_POOL, 0, mask);
            else rc = syle_guest_call(SYLE_GUEST_ROUND, guests[0].handle, guests[1].handle);
            if (rc && rc != SYLE_GUEST_POWERED_OFF && rc != -SYLE_GUEST_EBUSY)
                print(pool ? "\nM6 execution failed\n" : "\nM5 execution failed\n");
            if (!rc && mask != previous) {
                if (pool) {
                    char line[] = "\nM6 mask 0\n";
                    line[9] = (char)('0' + mask);
                    print(line);
                } else print(single ? (last ? "\nM5 step B\n" : "\nM5 step A\n") : "\nM5 round\n");
                previous = mask;
            }
            for (unsigned i = 0; i < count; ++i) {
                if (!guests[i].running) continue;
                if (rc) refresh(&guests[i], i, pool);
                if ((!rc || rc == SYLE_GUEST_POWERED_OFF) && !drain(i, guests[i].handle)) {
                    report(pool, i, "console failed");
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
            if (space < 0) { discard = true; report(pool, id, "console failed"); }
        }
        int64_t key = syle_guest_call(SYLE_HOST_CONSOLE_RECV, 0, 0);
        if (key == SYLE_HOST_CONSOLE_EMPTY) continue;
        if (key < 0 || key > 255) { failed = true; break; }
        if (attached) {
            if (key == 29) { attached = discard = false; report(pool, id, "detached"); }
            else if (!discard && syle_guest_call(SYLE_GUEST_CONSOLE_SEND, slot->handle, key)) {
                discard = true;
                report(pool, id, "console failed");
            }
        } else if (key == 'q') break;
        else if (pool && key == 't' && count < 3) report(pool, 2, "unavailable");
        else if (key == 'a' || key == 'b' || (count == 3 && key == 't')) {
            id = key == 't' ? 2u : (unsigned)(key - 'a');
            report(pool, id, "selected");
        } else if (key == 'i' && slot->running) {
            attached = true;
            report(pool, id, "attached");
        } else if (key != '\r' && key != '\n') command(slot, id, (int)key, pool);
    }
    for (unsigned i = count; i > 0; --i)
        if (!release(&guests[i - 1], i - 1)) failed = true;
    print(pool ? "\nM6 " : "\nM5 ");
    print(failed ? "failed\n" : "closed\n");
    syle_guest_call(3, failed, 0);
    __builtin_trap();
}
