#include "kernel_debugger.h"
#include "../../include/syle/host_debug.h"
#include "../arch/x86_64/exceptions.h"
#include "../../include/syle/host_console.h"
#include <stdint.h>

extern const unsigned char kernel_startup_stack[], kernel_startup_stack_top[];
extern const unsigned char __kernel_start[], __text_end[];
extern const unsigned char kernel_debug_break_return[];
extern void kernel_debug_break(void);
extern void exception_stop(void) __attribute__((noreturn));
extern int host_console_recv(void);

struct stack_bounds {
    uintptr_t low, high;
};
static struct stack_bounds stacks[2];
#ifdef SYLE_WINDOWS_GUEST
static bool pf_armed;
bool host_debug_pf_armed(void) { return pf_armed; }
void host_debug_pf_hit(void) { pf_armed = false; }
#endif
static const char *stop_reason;
static void (*inspect_stop)(void);
static bool (*read_guest_entry)(uint64_t,uint64_t *);
#ifdef SYLE_KERNEL_DEBUG_NESTED
static enum { BREAK_NONE, BREAK_ANY, BREAK_MSR } break_nested;
static bool trace_nested_cr0;
bool host_debug_trace_cr0(void) {
    return trace_nested_cr0;
}
bool host_debug_take_nested_break(unsigned reason) {
    if (break_nested == BREAK_NONE) return false;
    if (break_nested == BREAK_MSR && reason != 31 && reason != 32) return false;
    break_nested = BREAK_NONE;
    return true;
}
#endif

void kernel_debug_register_stacks(const void *kernel, size_t kernel_size,
                                  const void *syscall, size_t syscall_size) {
    stacks[0] = (struct stack_bounds){(uintptr_t)kernel, (uintptr_t)kernel + kernel_size};
    stacks[1] = (struct stack_bounds){(uintptr_t)syscall, (uintptr_t)syscall + syscall_size};
}

static bool contains(struct stack_bounds stack, uintptr_t ptr, size_t bytes) {
    return ptr >= stack.low && ptr <= stack.high && bytes <= stack.high - ptr;
}

static struct stack_bounds find_stack(uintptr_t sp) {
    struct stack_bounds startup = {(uintptr_t)kernel_startup_stack,
                                   (uintptr_t)kernel_startup_stack_top};
    if (contains(startup, sp, 8)) return startup;
    for (unsigned i = 0; i < 2; ++i)
        if (contains(stacks[i], sp, 8) && stacks[i].high) return stacks[i];
    return (struct stack_bounds){0};
}

static void field(const char *name, uint64_t value) {
    log_text(name);
    log_hex(value);
}
#define REG(name) field(#name "=", f->name)
static void registers(const struct frame *f) {
    REG(rip); REG(rsp); REG(rflags); REG(cs); REG(ss);
    REG(rax); REG(rbx); REG(rcx); REG(rdx); REG(rsi); REG(rdi); REG(rbp);
    REG(r8); REG(r9); REG(r10); REG(r11); REG(r12); REG(r13); REG(r14); REG(r15);
}
#undef REG

static void show_stack(const struct frame *f, bool unwind) {
    struct stack_bounds stack = find_stack(f->rsp);
    if (unwind) field("RIP ", f->rip);
    if (!stack.high || (f->rsp & 7)) {
        log_text("Saved RSP is outside registered kernel stacks.\n");
        return;
    }
    uintptr_t addr = unwind ? f->rbp : f->rsp;
    for (unsigned i = 0; i < 16; ++i) {
        if (addr < f->rsp || (addr & 7) || !contains(stack, addr, unwind ? 16 : 8)) break;
        const uintptr_t *words = (const uintptr_t *)addr;
        if (unwind) {
            uintptr_t next = words[0], ret = words[1];
            if (ret < (uintptr_t)__kernel_start || ret >= (uintptr_t)__text_end) break;
            field("return ", ret);
            if (next <= addr) break;
            addr = next;
        } else {
            field("stack ", addr);
            field("value ", words[0]);
            addr += 8;
        }
    }
}

static bool equal(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static bool starts_with(const char *text, const char *prefix) {
    while (*prefix) if (*text++ != *prefix++) return false;
    return true;
}

static bool hex_arg(const char **cursor, uint64_t *value) {
    const char *p = *cursor;
    if (*p != ' ') return false;
    while (*p == ' ') ++p;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    const char *first = p;
    uint64_t result = 0;
    for (; *p && *p != ' '; ++p) {
        unsigned digit;
        if (*p >= '0' && *p <= '9') digit = *p - '0';
        else if (*p >= 'a' && *p <= 'f') digit = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') digit = *p - 'A' + 10;
        else return false;
        if (result > (UINT64_MAX >> 4)) return false;
        result = (result << 4) | digit;
    }
    if (first == p) return false;
    *value = result;
    *cursor = p;
    return true;
}

/* Four-level structural walk. All table addresses belong to L1 RAM. */
static void page_walk(const char *args, bool ept) {
    const uint64_t frame_mask = UINT64_C(0x000ffffffffff000);
    uint64_t table, address;
    if (!hex_arg(&args, &table) || !hex_arg(&args, &address) || *args ||
        (table & ~frame_mask)) {
        log_text("Expected aligned root GPA and address in hex.\n");
        return;
    }
    if (ept ? address >> 48 != 0 :
        address >> 47 != 0 && address >> 47 != 0x1ffff) {
        log_text("Address outside four-level range.\n");
        return;
    }
    for (unsigned level = 4; level; --level) {
        unsigned shift = 12 + 9 * (level - 1);
        uint64_t offset_mask = (UINT64_C(1) << shift) - 1;
        uint64_t slot = table + ((address >> shift) & 511) * 8;
        uint64_t entry;
        field("level=", level);
        field("entry GPA=", slot);
        if (!read_guest_entry || !read_guest_entry(slot, &entry)) {
            log_text("Table entry outside readable guest RAM.\n");
            return;
        }
        field("raw=", entry);
        if (!(entry & (ept ? 7 : 1))) {
            log_text("Entry absent.\n");
            return;
        }
        table = entry & frame_mask;
        if (level == 1 || (entry & 0x80)) {
            /* Bit 12 in a large ordinary PTE is PAT, not an address bit. */
            if (level == 4 || (table & offset_mask & ~(ept ? 0ULL : 0x1000ULL))) {
                log_text("Invalid large-page entry.\n");
                return;
            }
            field("leaf bytes=", offset_mask + 1);
            field("L1 GPA=", (table & ~offset_mask) | (address & offset_mask));
            return;
        }
    }
}

static bool read_command(char *line, size_t capacity) {
    size_t size = 0;
    bool overflow = false;
    log_text("syle-kdb> ");
    for (;;) {
        int c = host_console_recv();
        if (c == SYLE_HOST_CONSOLE_UNAVAILABLE) return false;
        if (c < 0) {
            __asm__ volatile("pause");
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (!size && !overflow) continue;
            log_text("\n");
            line[overflow ? 0 : size] = '\0';
            return true;
        }
        if (c == 8 || c == 127) {
            if (!overflow && size) {
                --size;
                log_text("\b \b");
            }
        } else if (c >= 32 && c <= 126) {
            if (size + 1 == capacity) overflow = true;
            if (!overflow) {
                char echo[] = {(char)c, '\0'};
                line[size++] = (char)c;
                log_text(echo);
            }
        }
    }
}

static void session(const struct frame *f, bool resumable, uint64_t cr2) {
    unsigned output = kernel_debug_serial_begin();
    log_text("KDB.STOP ");
    log_text(resumable ? stop_reason : "fatal kernel exception");
    log_text("\n");
    field("rip=", f->rip);
    if (!resumable) {
        field("vector=", f->vector);
        field("error=", f->error);
        if (f->vector == 14) field("cr2=", cr2);
    }
    char command[80];
    while (read_command(command, sizeof command)) {
        if (equal(command, "help")) {
            log_text("pt <root GPA> <L1 VA>  |  ept <root GPA> <L2 GPA>  (hex)\n");
            #ifdef SYLE_WINDOWS_GUEST
            log_text("break l1 pf read 0  Stop on a Windows kernel read fault at zero\n");
#endif
            log_text("help  regs  bt  stack  vm  continue  halt\n");
#ifdef SYLE_KERNEL_DEBUG_NESTED
            log_text("break nested      Stop after the next L2 VM exit\n");
            log_text("break nested msr  Stop after the next L2 MSR exit\n");
            log_text("trace nested cr0  Toggle tracing of CR0, VMX fixed bits and exceptions\n");
#endif
        }
#ifdef SYLE_WINDOWS_GUEST
        else if (equal(command, "break l1 pf read 0")) {
            pf_armed = true;
            log_text("L1 kernel page-fault breakpoint armed.\n");
        }
#endif
        else if (equal(command, "regs")) registers(f);
        else if (equal(command, "bt")) show_stack(f, true);
        else if (equal(command, "stack")) show_stack(f, false);
        else if (starts_with(command, "pt ") ||
                 starts_with(command, "ept ")) {
            bool ept = command[0] == 'e';
            if (resumable && inspect_stop) page_walk(command + (ept ? 3 : 2), ept);
            else log_text("No managed guest at this stop.\n");
        } else if (equal(command, "vm")) {
            if (resumable && inspect_stop) inspect_stop();
            else log_text("No VM exit snapshot at this stop.\n");
        } else if (equal(command, "continue")) {
            if (resumable) break;
            log_text("Fatal exception. Use halt to leave the CPU stopped.\n");
        } else if (equal(command, "halt")) exception_stop();
#ifdef SYLE_KERNEL_DEBUG_NESTED
        else if (equal(command, "break nested")) {
            break_nested = BREAK_ANY;
            log_text("Next L2 VM exit breakpoint armed.\n");
        } else if (equal(command, "break nested msr")) {
            break_nested = BREAK_MSR;
            log_text("Next L2 MSR exit breakpoint armed.\n");
        } else if (equal(command, "trace nested cr0")) {
            trace_nested_cr0 = !trace_nested_cr0;
            log_text(trace_nested_cr0 ? "Nested CR0 trace enabled.\n" : "Nested CR0 trace disabled.\n");
        }
#endif
        else log_text("Unknown or oversized command. Type help.\n");
    }
    log_output_mode(output);
}

bool kernel_debug_trap(const struct frame *f) {
    if (f->vector != 3 || (f->cs & 3) || !stop_reason ||
        f->rip != (uintptr_t)kernel_debug_break_return) return false;
    session(f, true, 0);
    return true;
}

void kernel_debug_fault(const struct frame *f, unsigned long long cr2) {
    session(f, false, cr2);
}

void host_debug_stop(const char *reason, void (*inspect)(void),
                     bool (*read)(uint64_t,uint64_t *)) {
    stop_reason = reason;
    inspect_stop = inspect;
    read_guest_entry = read;
    kernel_debug_break();
    read_guest_entry = 0;
    inspect_stop = 0;
    stop_reason = 0;
}

void kernel_debug_stop(const char *reason, void (*inspect)(void)) {
    host_debug_stop(reason, inspect, 0);
}
