#ifndef SYLE_SUPPORT_DIAG_TYPES_H
#define SYLE_SUPPORT_DIAG_TYPES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Synchronous, serialized coordinator callbacks. No VM or device types. */
struct syle_diag_sink {
    void (*text)(const char *);
    void (*hex)(uint64_t);
    void (*drain_mode)(void);
};
enum syle_diag_irq_kind { SYLE_DIAG_IRQ_EVENT, SYLE_DIAG_IRQ_QUEUE, SYLE_DIAG_IRQ_PRIORITY,
                          SYLE_DIAG_IRQ_HALT, SYLE_DIAG_IRQ_WAKE };
enum syle_diag_first { SYLE_DIAG_FIRST_CPUID, SYLE_DIAG_FIRST_PAUSE, SYLE_DIAG_FIRST_STEP };
struct syle_diag_receipt { bool failed; uint64_t dropped,encoded; };
struct syle_diag_perf_ops {
    uint64_t (*tsc)(void), (*generation)(void), (*wait_ticks)(void), (*log_base)(void);
    const char *(*log_buffer)(size_t *);
    bool (*sample)(uint64_t *);
    bool (*read)(uint32_t,uint64_t *);
    size_t (*fetch)(uint64_t,uint8_t *);
    bool (*nested_rip)(uint64_t *);
    void (*trace_stall)(uint64_t);
    void (*usb_report)(void);
    bool (*usb_writes)(uint64_t *);
    bool (*display_read)(uint64_t root,uint64_t va,void *,unsigned);
    bool (*display_translate)(uint64_t root,uint64_t va,uint64_t *);
};
struct syle_diag_display {
    uint64_t frames, source_gpa, source_generation, hash, present_ticks;
    uint32_t lit, pixels;
};
struct syle_diag_poll_view {
    struct syle_diag_display display;
    uint64_t ref,exits,reason,lstar,bsp_guest_ticks;
    uint64_t ramfb_gpa,ramfb_generation,key_reads,last_key_ref,read_ticks,write_ticks,flush_ticks;
    uint64_t disk_reads,disk_writes,disk_writeback,disk_flushes,disk_ticks,max_notify_ticks;
    unsigned vcpus,e1_sequence;
    bool irq_active,key_ready,checkpoint_failed,trace_display,e1_enabled,e1_active;
};
struct syle_diag_watch_view {
    uint32_t irr[8],isr[8],svr,timer_lvt;
    unsigned vector,tpr,ppr,pic_irr,pic_imr;
    bool halted,has_parked,parked,has_nested,nested_halted,nested_if;
    bool eligible,nmi,timer_armed,pic_window;
};
typedef void (*syle_diag_watch_snapshot)(struct syle_diag_watch_view *);
#endif
