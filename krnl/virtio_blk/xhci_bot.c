#include "xhci_bot.h"
#include "write_window.h"
#include "usb_task.h"
static uint64_t usb_deadline, usb_yield_ticks;
static bool writing_checkpoint;
enum write_origin { WRITE_REQUEST, FLUSH_DRAIN, READ_DRAIN };
static enum write_origin write_origin;
static struct usb_bot_cost bot_cost[USB_BOT_OPERATIONS];

void syle_xhci_take_cost(enum usb_bot_operation op, struct usb_bot_cost *out) {
    *out = bot_cost[op];
    bot_cost[op] = (struct usb_bot_cost){0};
}
#include "../memory.h"
#include "../paging.h"
#include <stddef.h>
#include <stdint.h>

extern bool fwb_kvm_environment(void);
extern void log_text(const char *);
extern void log_hex(uint64_t);
extern uint64_t krnl_log_base(void);
extern const char *krnl_log_buffer(size_t *len_out);

#define LOW_4G UINT64_C(0x100000000)
#define XHCI_DATA_PAGES ((VRW_BATCH_SECTORS * 512u + 4095u) / 4096u)

/* TRB types */
#define TRB_CHAIN         (1u << 4)
#define TRB_NORMAL        1u
#define TRB_SETUP         2u
#define TRB_DATA          3u
#define TRB_STATUS        4u
#define TRB_LINK          6u
#define TRB_ENABLE_SLOT   9u
#define TRB_DISABLE_SLOT 10u
#define TRB_ADDR_DEV     11u
#define TRB_CFG_EP       12u
#define TRB_EVAL_CTX     13u
#define TRB_XFER_EVT     32u
#define TRB_CMD_EVT      33u

/* Completion codes */
#define CC_SUCCESS       1u
#define CC_SHORT_PKT    13u

struct xhci_trb {
    uint32_t p0;
    uint32_t p1;
    uint32_t status;
    uint32_t control;
};

struct xhci_erst_entry {
    uint64_t base;
    uint32_t size;
    uint32_t rsvd;
};

struct xhci_ring {
    struct xhci_trb *virt;
    uint64_t phys;
    uint32_t idx;
    uint8_t cycle;
};

static struct vrw_batch xhci_batch;

static struct {
    bool ready;
    bool failed;
    uint8_t bus, dev, fn;
    volatile uint8_t *cap;
    volatile uint8_t *op;
    volatile uint8_t *rt;
    volatile uint32_t *db;
    uint32_t max_slots;
    uint32_t max_ports;
    uint32_t ctx_size;

    uint64_t dcbaa_pa;
    uint64_t *dcbaa;
    struct xhci_ring cmd;
    struct xhci_trb *evt_virt;
    uint64_t evt_pa;
    uint32_t evt_idx;
    uint8_t evt_cycle;
    uint64_t erst_pa;

    uint32_t slot_id;
    struct {
        unsigned slot, dci, packet;
        struct xhci_ring ring;
        uint64_t dma;
        uint8_t *report;
        bool completed;
    } mouse;
    struct xhci_ring bulk_in;
    struct xhci_ring bulk_out;
    uint32_t dci_in;
    uint32_t dci_out;

    uint64_t scratch_pa;
    uint8_t *scratch;
    uint64_t data_pa[XHCI_DATA_PAGES];
    uint8_t *data_va[XHCI_DATA_PAGES];

    uint32_t tag;
    uint64_t base_lba;
    uint64_t sectors;
    uint64_t log_lba;
    uint32_t log_seq;
} xh;

static inline uint32_t rd32(volatile uint8_t *base, uint32_t off) {
    return *(volatile uint32_t *)(base + off);
}
static inline void wr32(volatile uint8_t *base, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(base + off) = v;
}
static inline void wr64(volatile uint8_t *base, uint32_t off, uint64_t v) {
    wr32(base, off, (uint32_t)v);
    wr32(base, off + 4u, (uint32_t)(v >> 32));
}
static inline void io_pause(void) {
    __asm__ volatile("pause" ::: "memory");
}
static inline void mb(void) {
    __asm__ volatile("mfence" ::: "memory");
}
static uint64_t xhci_rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}
static uint64_t xhci_tsc_per_ms(void) {
    static uint64_t per_ms;
    if (per_ms) return per_ms;
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
    uint32_t max_basic = a;
    uint64_t hz = 0;
    if (max_basic >= 0x15u) {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x15u), "c"(0u));
        if (a && b && c) hz = ((uint64_t)c * (uint64_t)b) / a;
    }
    if (!hz && max_basic >= 0x16u) {
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x16u), "c"(0u));
        if (a & 0xffffu) hz = (uint64_t)(a & 0xffffu) * UINT64_C(1000000);
    }
    per_ms = (hz >= UINT64_C(10000000)) ? (hz / UINT64_C(1000)) : UINT64_C(3000000);
    return per_ms;
}
bool syle_xhci_service(void (*work)(void*),void *context) {
    if (usb_running || (usb_work && work) || (!work && context)) return false;
    if (work) { usb_work = work; usb_work_context = context; }
    if (usb_work) {
        usb_deadline = xhci_rdtsc() + xhci_tsc_per_ms()/8;
        usb_resume();
    }
    return !usb_work;
}
/* Failure handling runs on the coordinator, where a BOT transaction may be
 * suspended. Finish that transaction before borrowing its rings and buffers
 * for the final log. Never discard or replace the suspended task. */
static bool xhci_finish_task(uint64_t budget) {
    if (usb_running) return false;
    uint64_t start = xhci_rdtsc();
    while (usb_work) {
        if (xhci_rdtsc() - start >= budget) return false;
        syle_xhci_service(0,0);
    }
    return true;
}

bool syle_xhci_dump_failure_log(void) {
    if (!xh.ready || xh.failed || !xh.log_lba) return false;
    if (!xhci_finish_task(UINT64_C(10000) * xhci_tsc_per_ms())) return false;
    return syle_xhci_dump_log();
}
static void delay_ms(unsigned ms) {
    uint64_t wait = (uint64_t)ms * xhci_tsc_per_ms();
    uint64_t start = xhci_rdtsc();
    while (xhci_rdtsc() - start < wait) io_pause();
}

static uint32_t pci_cfg_addr(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    return 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
           ((uint32_t)fn << 8) | (off & 0xfcu);
}
static uint32_t pci_r32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off) {
    uint32_t v, a = pci_cfg_addr(bus, dev, fn, off);
    __asm__ volatile("outl %0,%1" :: "a"(a), "Nd"((uint16_t)0xcf8) : "memory");
    __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"((uint16_t)0xcfc) : "memory");
    return v;
}
static void pci_w32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t v) {
    uint32_t a = pci_cfg_addr(bus, dev, fn, off);
    __asm__ volatile("outl %0,%1" :: "a"(a), "Nd"((uint16_t)0xcf8) : "memory");
    __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"((uint16_t)0xcfc) : "memory");
}

static void zero_mem(void *p, size_t n) {
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0; i < n; i++) b[i] = 0;
}
static void copy_mem(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static bool alloc_dma_page(uint64_t *pa_out, void **va_out) {
    uint64_t pa = pmm_alloc_page_below(LOW_4G);
    if (!pa) pa = pmm_alloc_page();
    if (!pa) return false;
    void *va = paging_phys_to_virt(pa);
    if (!va) { (void)pmm_free_page(pa); return false; }
    zero_mem(va, 4096);
    *pa_out = pa;
    *va_out = va;
    return true;
}
#define alloc_low_page alloc_dma_page

static bool ring_init(struct xhci_ring *r) {
    void *va = 0;
    if (!alloc_low_page(&r->phys, &va)) return false;
    r->virt = (struct xhci_trb *)va;
    r->idx = 0;
    r->cycle = 1;
    /* Link TRB at index 255 wraps back to base and toggles cycle. */
    r->virt[255].p0 = (uint32_t)r->phys;
    r->virt[255].p1 = (uint32_t)(r->phys >> 32);
    r->virt[255].status = 0;
    r->virt[255].control = (TRB_LINK << 10) | (1u << 1); /* TC=1 */
    return true;
}

static void ring_push(struct xhci_ring *r, uint32_t p0, uint32_t p1,
                      uint32_t status, uint32_t control) {
    struct xhci_trb *t = &r->virt[r->idx];
    t->p0 = p0;
    t->p1 = p1;
    t->status = status;
    mb();
    t->control = (control & ~1u) | r->cycle;
    mb();
    r->idx++;
    if (r->idx == 255u) {
        struct xhci_trb *link = &r->virt[255];
        /* A transfer descriptor may continue at slot zero. */
        uint32_t chain = r == &xh.cmd ? 0 : control & TRB_CHAIN;
        link->control = (TRB_LINK << 10) | (1u << 1) | chain | r->cycle;
        mb();
        r->cycle ^= 1u;
        r->idx = 0;
    }
}

static bool pop_event(struct xhci_trb *event) {
    struct xhci_trb *e = &xh.evt_virt[xh.evt_idx];
    uint32_t ctrl = __atomic_load_n(&e->control, __ATOMIC_ACQUIRE);
    if ((ctrl & 1u) != xh.evt_cycle) {
        return false;
    }
    *event = *e;

    xh.evt_idx++;
    if (xh.evt_idx == 256u) {
        xh.evt_idx = 0;
        xh.evt_cycle ^= 1u;
    }
    uint64_t erdp = xh.evt_pa + (uint64_t)xh.evt_idx * 16u;
    wr64(xh.rt, 0x38u, erdp | (1u << 3)); /* EHB=1 */

    return true;
}

static void mouse_submit(void) {
    ring_push(&xh.mouse.ring, (uint32_t)xh.mouse.dma, xh.mouse.dma >> 32,
              xh.mouse.packet, (TRB_NORMAL << 10) | (1u << 5) | (1u << 2));
    xh.db[xh.mouse.slot] = xh.mouse.dci;
    mb();
}

static bool mouse_completion(const struct xhci_trb *event) {
    if (!xh.mouse.slot || (event->control >> 24) != xh.mouse.slot ||
        ((event->control >> 16) & 31) != xh.mouse.dci ||
        ((event->control >> 10) & 63) != TRB_XFER_EVT) return false;
    unsigned cc = event->status >> 24, left = event->status & 0xffffff;
    if (cc != CC_SUCCESS && cc != CC_SHORT_PKT) {
        log_text("XHCI.MOUSE stopped completion="); log_hex(cc);
        xh.mouse.slot = 0;
    } else if (left <= xh.mouse.packet - 3) {
        xh.mouse.completed = true;
    } else {
        mouse_submit();
    }
    return true;
}

bool syle_xhci_mouse_present(void) { return xh.ready && xh.mouse.slot; }

bool syle_xhci_mouse_read(uint8_t report[3]) {
    if (!syle_xhci_mouse_present()) return false;
    /* Synchronous BOT commands have consumed their completions before the
     * coordinator polls input. Only port changes and HID reports remain. */
    struct xhci_trb event;
    while (!usb_work && !xh.mouse.completed && pop_event(&event)) mouse_completion(&event);
    if (!xh.mouse.completed) return false;
    copy_mem(report, xh.mouse.report, 3);
    xh.mouse.completed = false;
    mouse_submit();
    return true;
}

/* Both timestamps belong to one BOT WRITE data TD. A zero means the
 * observation did not occur (e.g. the first poll already found the event). */
struct data_event_trace {
    uint64_t trb_pa, empty_tsc, seen_tsc;
};

static bool wait_event(uint32_t want_type, uint32_t *out_cc,
                       uint32_t *out_slot, uint32_t *out_rem,
                       struct data_event_trace *trace) {
    /* Allow up to 10 seconds per transfer for slow USB flash writeback. */
    uint64_t timeout = UINT64_C(10000) * xhci_tsc_per_ms();
    uint64_t start = xhci_rdtsc();
    for (;;) {
        if (usb_running && xhci_rdtsc() >= usb_deadline) {
            uint64_t start_yield = xhci_rdtsc();
            usb_yield();
            usb_yield_ticks += xhci_rdtsc() - start_yield;
        }
        /* Consume an already completed command before testing the timeout:
         * guest execution may have delayed the next coordinator slice. */

        struct xhci_trb event;
        /* Timestamp before the empty check so that seen - empty is a
         * conservative upper bound even if the CPU stalls around the load. */
        uint64_t poll_tsc = 0;
        if (trace) {
            poll_tsc = xhci_rdtsc();
            __asm__ volatile("lfence" ::: "memory");
        }
        if (!pop_event(&event)) {
            if (trace) trace->empty_tsc = poll_tsc;
            if (xhci_rdtsc() - start >= timeout) return false;
            io_pause();
            continue;
        }
        if (mouse_completion(&event)) continue;
        unsigned type = (event.control >> 10) & 63;
        unsigned cc = event.status >> 24, slot = event.control >> 24;
        unsigned rem = event.status & 0xffffff;
        if (type == want_type) {
            if (trace && slot == xh.slot_id &&
                ((event.control >> 16) & 31u) == xh.dci_out &&
                !(event.control & (1u << 2)) &&
                (((uint64_t)event.p1 << 32) | event.p0) == trace->trb_pa)
                trace->seen_tsc = xhci_rdtsc();
            if (out_cc) *out_cc = cc;
            if (out_slot) *out_slot = slot;
            if (out_rem) *out_rem = rem;
            return true;
        }
    }
    return false;
}

/* Coordinator owns command and EP0 submission. Zero denotes no matching event. */
static uint32_t probe_cc;
static bool send_cmd(uint32_t p0, uint32_t p1, uint32_t status, uint32_t ctrl,
                     uint32_t *out_slot) {
    ring_push(&xh.cmd, p0, p1, status, ctrl);
    xh.db[0] = 0;
    mb();
    uint32_t cc = 0, slot = 0;
    probe_cc=0;
    if (!wait_event(TRB_CMD_EVT, &cc, &slot, 0, 0)) return false;
    probe_cc=cc;
    if (out_slot) *out_slot = slot;
    return cc == CC_SUCCESS;
}

static bool ep0_control(struct xhci_ring *ep0, unsigned slot, uint8_t bmReq, uint8_t bReq, uint16_t wVal,
                        uint16_t wIdx, uint16_t wLen, void *buf, bool dir_in) {
    uint32_t setup0 = (uint32_t)bmReq | ((uint32_t)bReq << 8) | ((uint32_t)wVal << 16);
    uint32_t setup1 = (uint32_t)wIdx | ((uint32_t)wLen << 16);
    uint32_t trt = (wLen == 0) ? 0u : (dir_in ? 3u : 2u);
    /* Setup Stage: IDT=1 (bit 6) */
    ring_push(ep0, setup0, setup1, 8u,
              (TRB_SETUP << 10) | (trt << 16) | (1u << 6));
    if (wLen > 0) {
        if (!dir_in && buf) copy_mem(xh.scratch + 256, buf, wLen);
        uint64_t data_pa = xh.scratch_pa + 256u;
        ring_push(ep0, (uint32_t)data_pa, (uint32_t)(data_pa >> 32),
                  wLen, (TRB_DATA << 10) | (dir_in ? (1u << 16) : 0u));
    }
    /* Status Stage: DIR is opposite of Data (or IN when no data), IOC=1 */
    uint32_t status_dir = (wLen > 0 && dir_in) ? 0u : (1u << 16);
    ring_push(ep0, 0, 0, 0, (TRB_STATUS << 10) | status_dir | (1u << 5));
    xh.db[slot] = 1u;
    mb();
    uint32_t cc = 0;
    probe_cc=0;
    if (!wait_event(TRB_XFER_EVT, &cc, 0, 0, 0)) return false;
    probe_cc=cc;
    if (cc != CC_SUCCESS && cc != CC_SHORT_PKT) return false;
    if (wLen > 0 && dir_in && buf) copy_mem(buf, xh.scratch + 256, wLen);
    return true;
}

static bool bulk_xfer_single(struct xhci_ring *r, uint32_t dci,
                             uint64_t pa, uint32_t len) {
    ring_push(r, (uint32_t)pa, (uint32_t)(pa >> 32), len,
              (TRB_NORMAL << 10) | (1u << 5)); /* IOC=1 */
    xh.db[xh.slot_id] = dci;
    mb();
    uint32_t cc = 0;
    if (!wait_event(TRB_XFER_EVT, &cc, 0, 0, 0)) return false;
    return cc == CC_SUCCESS || cc == CC_SHORT_PKT;
}

static bool bulk_xfer_data(bool write, uint32_t total_len, struct data_event_trace *trace) {
    struct xhci_ring *r = write ? &xh.bulk_out : &xh.bulk_in;
    uint32_t dci = write ? xh.dci_out : xh.dci_in;
    uint32_t off = 0;
    unsigned p = 0;
    while (off < total_len) {
        if (p >= XHCI_DATA_PAGES) return false;
        uint32_t chunk = total_len - off;
        if (chunk > 4096u) chunk = 4096u;
        bool last = (off + chunk >= total_len);
        /* TD Size (bits 21:17) = remaining packets estimate, 0 on last TRB */
        uint32_t rem_pkts = last ? 0u : ((total_len - off - chunk + 511u) / 512u);
        if (rem_pkts > 31u) rem_pkts = 31u;
        uint32_t status = chunk | (rem_pkts << 17);
        uint32_t ctrl = (TRB_NORMAL << 10) | (last ? (1u << 5) : TRB_CHAIN); /* IOC vs CH */
        if (last && trace) trace->trb_pa = r->phys + r->idx * sizeof(struct xhci_trb);
        ring_push(r, (uint32_t)xh.data_pa[p], (uint32_t)(xh.data_pa[p] >> 32),
                  status, ctrl);
        off += chunk;
        p++;
    }
    xh.db[xh.slot_id] = dci;
    mb();
    uint32_t cc = 0;
    if (!wait_event(TRB_XFER_EVT, &cc, 0, 0, trace)) return false;
    return cc == CC_SUCCESS || cc == CC_SHORT_PKT;
}

static struct {
    const char *phase;
    unsigned opcode, tag;
} bot_failure;

void syle_xhci_report_failure(void) {
    if (!xh.failed || !bot_failure.phase) return;
    log_text("USB.BOT_FAILED phase="); log_text(bot_failure.phase);
    log_text(" opcode="); log_hex(bot_failure.opcode);
    log_text(" tag="); log_hex(bot_failure.tag);
}

static bool scsi_bot_cmd(const uint8_t *cdb, uint8_t cdb_len,
                         bool data_in, uint32_t data_len, uint8_t *csw_status) {
    uint8_t *cbw = xh.scratch;
    uint8_t *csw = xh.scratch + 64u;
    zero_mem(cbw, 32);
    zero_mem(csw, 16);
    uint32_t tag = ++xh.tag;
    cbw[0] = 0x55; cbw[1] = 0x53; cbw[2] = 0x42; cbw[3] = 0x43; /* USBC */
    cbw[4] = (uint8_t)tag; cbw[5] = (uint8_t)(tag >> 8);
    cbw[6] = (uint8_t)(tag >> 16); cbw[7] = (uint8_t)(tag >> 24);
    cbw[8] = (uint8_t)data_len; cbw[9] = (uint8_t)(data_len >> 8);
    cbw[10] = (uint8_t)(data_len >> 16); cbw[11] = (uint8_t)(data_len >> 24);
    cbw[12] = data_in ? 0x80u : 0x00u;
    cbw[13] = 0; /* LUN 0 */
    cbw[14] = cdb_len;
    copy_mem(cbw + 15, cdb, cdb_len);

    struct data_event_trace data_trace = {0};
    bool measured = cdb[0] == 0x2a || cdb[0] == 0x35;
    uint64_t yielded = usb_yield_ticks;
    uint64_t start = measured ? xhci_rdtsc() : 0;
    const char *phase = "CBW";
    bool ok = bulk_xfer_single(&xh.bulk_out, xh.dci_out, xh.scratch_pa, 31u);
    uint64_t after_cbw = measured ? xhci_rdtsc() : 0;
    if (ok && data_len) {
        phase = "DATA";
        ok = bulk_xfer_data(!data_in, data_len, cdb[0] == 0x2a ? &data_trace : 0);
    }
    uint64_t after_data = measured && data_len ? xhci_rdtsc() : after_cbw;
    if (ok) {
        phase = "CSW";
        ok = bulk_xfer_single(&xh.bulk_in, xh.dci_in, xh.scratch_pa + 64u, 13u);
    }
    if (ok) {
        phase = "CSW_HEADER";
        ok = csw[0] == 0x55 && csw[1] == 0x53 && csw[2] == 0x42 && csw[3] == 0x53 &&
             ((uint32_t)csw[4] | ((uint32_t)csw[5] << 8) |
              ((uint32_t)csw[6] << 16) | ((uint32_t)csw[7] << 24)) == tag;
        if (ok && csw_status) *csw_status = csw[12];
        if (ok) { phase = "CSW_STATUS"; ok = csw[12] == 0; }
    }
    if (!ok && xh.ready && !writing_checkpoint && !bot_failure.phase) {
        bot_failure.phase = phase;
        bot_failure.opcode = cdb[0];
        bot_failure.tag = tag;
    }
    if (measured) {
        uint64_t end = xhci_rdtsc();
        enum usb_bot_operation op = cdb[0] == 0x35 ?
            (writing_checkpoint ? USB_LOG_SYNC : USB_SYNC) :
            (writing_checkpoint ? USB_LOG_WRITE : USB_WRITE);
        struct usb_bot_cost *cost = &bot_cost[op];
        cost->commands++;
        cost->bytes += data_len;
        cost->failures += !ok;
        cost->cbw += after_cbw - start;
        cost->data += after_data - after_cbw;
        cost->csw += end - after_data;
        cost->yielded += usb_yield_ticks - yielded;
        if (op == USB_WRITE && write_origin == FLUSH_DRAIN) cost->barrier_write_ticks += end-start;
        if (op == USB_WRITE && write_origin == READ_DRAIN) cost->read_drain_ticks += end-start;
        if (end-start > cost->longest) {
            cost->longest = end-start;
            cost->slow_cbw = after_cbw-start;
            cost->slow_data = after_data-after_cbw;
            cost->slow_empty_tsc = data_trace.empty_tsc;
            cost->slow_seen_tsc = data_trace.seen_tsc;
            cost->slow_tag = tag;
            cost->slow_bytes = data_len;
        }
    }
    return ok;
}

static bool scsi_rw10(bool write, uint64_t abs_lba, uint32_t count, uint8_t *buf) {
    if (!count || count > VRW_BATCH_SECTORS || abs_lba > 0xffffffffULL) return false;
    uint32_t bytes = count * 512u;
    if (write) {
        for (uint32_t off = 0, p = 0; off < bytes; off += 4096u, p++) {
            uint32_t n = (bytes - off > 4096u) ? 4096u : (bytes - off);
            copy_mem(xh.data_va[p], buf + off, n);
        }
    }
    uint8_t cdb[10] = {
        write ? 0x2au : 0x28u, 0,
        (uint8_t)(abs_lba >> 24), (uint8_t)(abs_lba >> 16),
        (uint8_t)(abs_lba >> 8), (uint8_t)abs_lba,
        0,
        (uint8_t)(count >> 8), (uint8_t)count, 0
    };
    uint8_t st = 0;
    if (!scsi_bot_cmd(cdb, 10, !write, bytes, &st)) return false;
    if (!write) {
        for (uint32_t off = 0, p = 0; off < bytes; off += 4096u, p++) {
            uint32_t n = (bytes - off > 4096u) ? 4096u : (bytes - off);
            copy_mem(buf + off, xh.data_va[p], n);
        }
    }
    return true;
}

static struct write_window pending_writes;
static uint64_t guest_write_commands;
uint64_t syle_xhci_write_commands(void) { return guest_write_commands; }

static bool submit_guest_write(uint64_t lba, unsigned count, uint8_t *data) {
    guest_write_commands++;
    return scsi_rw10(true, xh.base_lba + lba, count, data);
}

static bool drain_guest_writes(enum write_origin origin) {
    write_origin = origin;
    bool ok = window_drain(&pending_writes, submit_guest_write);
    write_origin = WRITE_REQUEST;
    return ok;
}

static bool xhci_transfer(void *ctx, bool write, uint64_t lba, unsigned count, uint8_t *data) {
    (void)ctx;
    if (!xh.ready || xh.failed || !data || !count || count > VRW_BATCH_SECTORS ||
        lba >= xh.sectors || count > xh.sectors - lba) {
        xh.failed = true;
        return false;
    }
    bool ok;
    if (write) {
        ok = window_write(&pending_writes, submit_guest_write, lba, count, data);
    } else {
        bool intersects = pending_writes.count && lba < pending_writes.first + pending_writes.count &&
                          pending_writes.first < lba + count;
        ok = (!intersects || drain_guest_writes(READ_DRAIN)) &&
             scsi_rw10(false, xh.base_lba + lba, count, data);
    }
    if (!ok) {
        xh.failed = true;
        return false;
    }
    return true;
}

static bool xhci_read_sector(void *ctx, uint64_t lba, uint8_t buf[512]) {
    return xhci_transfer(ctx, false, lba, 1u, buf);
}
static bool xhci_write_sector(void *ctx, uint64_t lba, const uint8_t buf[512]) {
    return xhci_transfer(ctx, true, lba, 1u, (uint8_t *)buf);
}
static bool sync_device_cache(void) {
    const uint8_t cdb[10] = {0x35u}; /* SYNCHRONIZE CACHE (10) */
    return scsi_bot_cmd(cdb, 10, false, 0, NULL);
}
static bool xhci_flush(void *ctx) {
    (void)ctx;
    if (!xh.ready || xh.failed) return false;
    /* A failed cache barrier cannot acknowledge stable storage. */
    if (!drain_guest_writes(FLUSH_DRAIN) || !sync_device_cache()) {
        xh.failed = true;
        return false;
    }
    return true;
}

static uint16_t le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint64_t le64(const uint8_t *p) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8; i++) v |= (uint64_t)p[i] << (i * 8);
    return v;
}
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static bool gpt_match_label(const uint8_t *name_utf16, const char *ascii) {
    for (unsigned i = 0; i < 36; i++) {
        uint16_t ch = (uint16_t)name_utf16[i * 2] | ((uint16_t)name_utf16[i * 2 + 1] << 8);
        uint16_t want = (uint8_t)ascii[i];
        if (ch != want) return false;
        if (want == 0) return true;
    }
    return true;
}

static bool match_83(const uint8_t *ent, const char *name11) {
    for (unsigned i = 0; i < 11u; i++)
        if (ent[i] != (uint8_t)name11[i]) return false;
    return true;
}

/* Locate preallocated contiguous SYLE/BOOT.LOG inside the FAT32 ESP partition
 * so bare-metal logs can be read without root privileges on Linux. */
struct log_fat {
    uint64_t fat, data;
    uint32_t last_cluster;
    unsigned spc;
};

static bool fat_cluster_valid(const struct log_fat *fs,uint32_t cluster) {
    return cluster>=2 && cluster<=fs->last_cluster;
}

static uint32_t fat_next(const struct log_fat *fs,uint32_t cluster) {
    uint8_t sector[512];
    if (!fat_cluster_valid(fs,cluster) ||
        !scsi_rw10(false,fs->fat+cluster/128,1,sector)) return 0;
    return le32(sector+4*(cluster%128)) & 0x0fffffff;
}

static uint32_t fat_find(const struct log_fat *fs,uint32_t dir,const char *name,bool directory) {
    uint8_t sec[512];
    /* Bound the walk if a damaged directory links back to itself. */
    for (unsigned hop=0;hop<256 && fat_cluster_valid(fs,dir);hop++,dir=fat_next(fs,dir)) {
        uint64_t lba=fs->data+(uint64_t)(dir-2)*fs->spc;
        for (unsigned i=0;i<fs->spc;i++) {
            if (!scsi_rw10(false,lba+i,1,sec)) return 0;
            for (unsigned off=0;off<512;off+=32) {
                const uint8_t *e=sec+off;
                if (!e[0]) return 0;
                if (e[0]==0xe5 || (e[11]&8) || !!(e[11]&16)!=directory ||
                    !match_83(e,name) || (!directory && le32(e+28)<262144)) continue;
                return ((uint32_t)le16(e+20)<<16)|le16(e+26);
            }
        }
    }
    return 0;
}

static uint64_t probe_esp_boot_log(uint64_t base,uint64_t sectors) {
    uint8_t sec[512];
    if (!base || !scsi_rw10(false,base,1,sec)) return 0;
    unsigned spc=sec[13],fats=sec[16],reserved=le16(sec+14);
    uint32_t fatsz=le32(sec+36),total=le32(sec+32),root=le32(sec+44);
    uint64_t first=reserved+(uint64_t)fats*fatsz;
    if (le16(sec+11)!=512 || !spc || (spc&(spc-1)) || !reserved || !fats ||
        !fatsz || first>=total || total>sectors || le16(sec+22)) return 0;
    unsigned flags=le16(sec+40),active=(flags&128)?flags&15:0;
    if (active>=fats) return 0;
    struct log_fat fs={base+reserved+(uint64_t)active*fatsz,base+first,
                       (uint32_t)((total-first)/spc)+1,spc};
    if (fs.last_cluster>=0x0ffffff0 || fs.last_cluster/128>=fatsz) return 0;
    uint32_t dir=fat_find(&fs,root,"SYLE       ",true);
    uint32_t file=fat_find(&fs,dir,"BOOT    LOG",false);
    if (!fat_cluster_valid(&fs,file)) return 0;
    /* Raw checkpoint writes require the complete 256 KiB to be contiguous. */
    unsigned clusters=(512+spc-1)/spc;
    if (clusters-1>fs.last_cluster-file) return 0;
    for (unsigned i=1;i<clusters;i++)
        if (fat_next(&fs,file+i-1)!=file+i) return 0;
    uint32_t next=fat_next(&fs,file+clusters-1);
    if (!fat_cluster_valid(&fs,next) && next<0x0ffffff8) return 0;
    return fs.data+(uint64_t)(file-2)*spc;
}

static bool probe_gpt_partition(uint64_t disk_sectors, uint64_t *out_base, uint64_t *out_count, uint64_t *out_esp_base,uint64_t *out_esp_sectors) {
    static uint8_t sec[512];
    if (out_esp_base) *out_esp_base = 0;
    if (disk_sectors < 64u || !scsi_rw10(false, 1u, 1u, sec)) return false;
    if (le64(sec) != UINT64_C(0x5452415020494645)) return false; /* "EFI PART" */
    uint64_t entry_lba = le64(sec + 72);
    uint32_t num_entries = le32(sec + 80);
    uint32_t entry_size = le32(sec + 84);
    if (entry_size < 128u || entry_size > 512u || (512u % entry_size) != 0) return false;
    if (num_entries > 128u) num_entries = 128u;
    uint32_t per_sec = 512u / entry_size;
    bool found_win = false;
    for (uint32_t i = 0; i < num_entries; i++) {
        if ((i % per_sec) == 0) {
            uint64_t lba = entry_lba + (i / per_sec);
            if (lba >= disk_sectors || !scsi_rw10(false, lba, 1u, sec)) return false;
        }
        const uint8_t *e = sec + (i % per_sec) * entry_size;
        uint64_t type_lo = le64(e), type_hi = le64(e + 8);
        if (!type_lo && !type_hi) continue;
        uint64_t first = le64(e + 32), last = le64(e + 40);
        if (first == 0 || last < first || last >= disk_sectors) continue;
        /* EFI System Partition type GUID, independent of its display name. */
        if (!*out_esp_base && ((type_lo==UINT64_C(0x11d2f81fc12a7328) &&
                                 type_hi==UINT64_C(0x3bc93ec9a0004bba)) ||
                                gpt_match_label(e+56,"SYLE-ESP"))) {
            *out_esp_base = first;
            *out_esp_sectors = last-first+1;
        }
        if (gpt_match_label(e + 56, "SYLE-WIN11")) {
            *out_base = first;
            *out_count = last - first + 1u;
            found_win = true;
        }
    }
    return found_win;
}

/* Supported Protocol identifies USB3 ports even when CCS and speed are zero. */
static struct {
    bool superspeed;
    uint8_t slot_type;
} port_protocol[256];

static void read_port_protocols(volatile uint8_t *cap,unsigned offset,unsigned size,unsigned ports) {
    zero_mem(port_protocol,sizeof(port_protocol));
    while (offset && offset<=size-4) {
        uint32_t header=rd32(cap,offset);
        if ((header&255)==2 && offset<=size-16 && rd32(cap,offset+4)==0x20425355u) {
            uint32_t range=rd32(cap,offset+8);
            unsigned first=range&255,count=(range>>8)&255;
            if (first && first<=ports && count<=ports-first+1) {
                for (unsigned i=first;i<first+count;i++) {
                    port_protocol[i].superspeed=(header>>24)>=3;
                    port_protocol[i].slot_type=rd32(cap,offset+12)&31;
                }
            }
        }
        unsigned next=((header>>8)&255)*4;
        if (!next) break;
        offset+=next;
    }
}

enum { PORT_CONNECT=1, PORT_ENABLE=2, PORT_RESET=16, PORT_WRC=1u<<19,
       PORT_PRC=1u<<21, PORT_WARM_RESET=1u<<31, PORT_PRESERVE=0x0e000200u };
enum ss_action { SS_READY, SS_WAIT, SS_HOT, SS_WARM, SS_EMPTY };

static enum ss_action ss_action(uint32_t ps) {
    unsigned link=(ps>>5)&15;
    if (link==6 || link==10) return SS_WARM; /* Inactive or Compliance, even with CCS clear */
    if (link==7 || link==8 || link==9 || (ps&PORT_RESET)) return SS_WAIT;
    if (!(ps&PORT_CONNECT)) return SS_EMPTY;
    if (link==0 && (ps&PORT_ENABLE)) return SS_READY;
    return SS_HOT;
}

/* Clear only the completion bit for this request. For a warm reset WPR is
 * write-only; wait for WRC, rather than treating a read of zero as success. */
static bool ss_reset(unsigned off,uint32_t *status,bool warm) {
    uint32_t done=warm?PORT_WRC:PORT_PRC;
    wr32(xh.op,off,(*status&PORT_PRESERVE)|done|(warm?PORT_WARM_RESET:PORT_RESET));
    for (unsigned i=0;i<100;i++) {
        delay_ms(10);
        *status=rd32(xh.op,off);
        if ((*status&done) && !(*status&PORT_RESET)) return true;
    }
    return false;
}

static bool ss_prepare(unsigned off,uint32_t *status,bool retry) {
    uint32_t ps=*status;
    unsigned warm=0,hot=0;
    for (unsigned i=0;i<160;i++) {
        enum ss_action action=ss_action(ps);
        if (action==SS_READY && (!retry || hot || warm)) break;
        /* Allow a short RxDetect interval for a bridge to reconnect after HCRST. */
        if (action==SS_EMPTY && (((ps>>5)&15)!=5 || i>=20)) break;
        if (action==SS_WARM) {
            if (warm==2) break;
            warm++;
            if (!ss_reset(off,&ps,true)) { *status=ps; return false; }
        } else if (action==SS_HOT || action==SS_READY) {
            if (hot) break;
            hot++;
            if (!ss_reset(off,&ps,false) && ss_action(ps)!=SS_WARM) { *status=ps; return false; }
        } else {
            delay_ms(10);
            ps=rd32(xh.op,off);
        }
    }
    *status=ps;
    return ss_action(ps)==SS_READY;
}

static bool setup_port(uint32_t port, bool mouse_only,unsigned pass) {
    uint32_t portsc_off = 0x400u + (port - 1u) * 0x10u;
    uint32_t ps = rd32(xh.op, portsc_off);
    bool ss=port_protocol[port].superspeed || ((ps>>10)&15)>=4;
    if (ss) {
        /* The mouse path below supports low/full/high speed only. */
        if (mouse_only) return false;
        uint32_t before=ps;
        bool ready=ss_prepare(portsc_off,&ps,pass!=0);
        log_text("XHCI.SS port="); log_hex(port);
        log_text(" pass="); log_hex(pass+1);
        log_text(" before="); log_hex(before);
        log_text(" after="); log_hex(ps);
        if (!ready) return false;
    } else if (!(ps & 1u)) return false;

    /* Disable Slot does not return a USB device to address zero. Reset a
     * previously enumerated candidate before assigning a new address. */
    if (!ss && (mouse_only || !(ps & 2u))) {
        uint32_t w = (ps & 0x0e000200u) | (1u << 4); /* preserve PP, set PR */
        wr32(xh.op, portsc_off, w);
        uint64_t t0 = xhci_rdtsc();
        uint64_t lim = UINT64_C(300) * xhci_tsc_per_ms();
        while (xhci_rdtsc() - t0 < lim) {
            ps = rd32(xh.op, portsc_off);
            if (!(ps & (1u << 4)) && (ps & 2u)) break;
            io_pause();
        }
        if ((ps & (1u << 4)) || !(ps & 2u)) return false;
        delay_ms(20u);
    }
    /* Clear RW1C change bits */
    wr32(xh.op, portsc_off, (ps & 0x0e000200u) | 0x00fe0000u);
    ps = rd32(xh.op, portsc_off);
    uint32_t speed = (ps >> 10) & 0xfu;
    uint32_t ep0_mps = (speed >= 4u) ? 512u : (speed == 3u ? 64u : 8u);

    const char *probe_step="allocate";
    uint32_t port_stage = 0;
    uint32_t slot_id = 0;
    if (!send_cmd(0, 0, 0, (TRB_ENABLE_SLOT << 10) | ((uint32_t)port_protocol[port].slot_type<<16), &slot_id) || !slot_id || slot_id > xh.max_slots) {
        log_text("XHCI.P_ESLOT_FAIL port="); log_hex(port);
        return false;
    }
    uint64_t dev_ctx_pa = 0, in_ctx_pa = 0;
    struct xhci_ring ep0 = {0}, mouse_ring = {0};
    uint64_t mouse_dma = 0;
    port_stage = 1;

    void *dev_va = 0, *in_va = 0;
    if (!alloc_low_page(&dev_ctx_pa, &dev_va) ||
        !alloc_low_page(&in_ctx_pa, &in_va) ||
        !ring_init(&ep0))
        goto fail_slot;

    xh.dcbaa[slot_id] = dev_ctx_pa;
    mb();

    /* Input Control Context + Slot Context + EP0 Context */
    uint8_t *ic = (uint8_t *)in_va;
    uint32_t *icc = (uint32_t *)ic;
    uint32_t *sc = (uint32_t *)(ic + xh.ctx_size);
    uint32_t *ep0c = (uint32_t *)(ic + 2u * xh.ctx_size);
    icc[1] = 0x3u; /* Add Slot + EP0 */
    sc[0] = (1u << 27) | (speed << 20); /* Context Entries = 1 */
    sc[1] = (port << 16); /* Root Hub Port Number */
    ep0c[1] = (ep0_mps << 16) | (4u << 3) | (3u << 1); /* Control, CErr=3 */
    ep0c[2] = (uint32_t)ep0.phys | 1u; /* DCS=1 */
    ep0c[3] = (uint32_t)(ep0.phys >> 32);
    ep0c[4] = 8u; /* Average TRB Length */
    mb();

    probe_step="address";
    if (!send_cmd((uint32_t)in_ctx_pa, (uint32_t)(in_ctx_pa >> 32), 0,
                  (TRB_ADDR_DEV << 10) | (slot_id << 24), 0))
        goto fail_slot;
    port_stage = 2;

    probe_step="device8";
    /* GET_DESCRIPTOR(Device, 8) to learn real EP0 MPS on FS devices */
    uint8_t dev_desc[18];
    zero_mem(dev_desc, sizeof(dev_desc));
    if (!ep0_control(&ep0, slot_id, 0x80, 6, 0x0100, 0, 8, dev_desc, true))
        goto fail_slot;
    if (speed >= 4u && dev_desc[7] != 9u) goto fail_slot;
    uint32_t real_mps = (speed >= 4u) ? 512u : dev_desc[7];
    if (real_mps >= 8u && real_mps != ep0_mps) {
        zero_mem(ic, 4096);
        icc[1] = 0x2u; /* Evaluate EP0 */
        ep0c[1] = (real_mps << 16) | (4u << 3) | (3u << 1);
        mb();
        (void)send_cmd((uint32_t)in_ctx_pa, (uint32_t)(in_ctx_pa >> 32), 0,
                       (TRB_EVAL_CTX << 10) | (slot_id << 24), 0);
    }
    probe_step="device18";
    if (!ep0_control(&ep0, slot_id, 0x80, 6, 0x0100, 0, 18, dev_desc, true))
        goto fail_slot;

    if (ss) {
        log_text("XHCI.SS device="); log_hex(((uint32_t)le16(dev_desc+8)<<16)|le16(dev_desc+10));
    }
    probe_step="config9";
    /* GET_DESCRIPTOR(Configuration) */
    uint8_t cfg_hdr[9];
    if (!ep0_control(&ep0, slot_id, 0x80, 6, 0x0200, 0, 9, cfg_hdr, true))
        goto fail_slot;
    uint16_t cfg_len = (uint16_t)cfg_hdr[2] | ((uint16_t)cfg_hdr[3] << 8);
    if (cfg_len < 9u || cfg_len > 1024u) cfg_len = 1024u;
    static uint8_t cfg[1024];
    probe_step="config_full";
    zero_mem(cfg, sizeof(cfg));
    if (!ep0_control(&ep0, slot_id, 0x80, 6, 0x0200, 0, cfg_len, cfg, true))
        goto fail_slot;

    uint8_t cfg_val = cfg[5];
    bool in_bot_if = false, in_mouse_if = false;
    unsigned mouse_ep = 0, mouse_if = 0, mouse_mps = 0, interval = 0;
    unsigned iface = 0;
    uint8_t ep_in = 0, ep_out = 0;
    uint16_t mps_in = 512, mps_out = 512;
    for (uint32_t off = 0; off + 2u <= cfg_len; ) {
        uint8_t dlen = cfg[off];
        uint8_t dtype = cfg[off + 1u];
        if (dlen < 2u || off + dlen > cfg_len) break;
        if (dtype == 4u && dlen >= 9u) { /* Interface */
            iface = cfg[off+2];
            in_mouse_if = cfg[off+3] == 0 && cfg[off+5] == 3 &&
                          cfg[off+6] == 1 && cfg[off+7] == 2;
            in_bot_if = (cfg[off + 5u] == 0x08u && cfg[off + 6u] == 0x06u && cfg[off + 7u] == 0x50u);
        } else if (dtype == 5 && dlen >= 7 && in_mouse_if && !mouse_ep &&
                   (cfg[off+2] & 0x80) && (cfg[off+3] & 3) == 3) {
            mouse_ep = cfg[off+2] & 15;
            mouse_if = iface;
            mouse_mps = le16(cfg+off+4) & 0x7ff;
            interval = cfg[off+6];
        } else if (dtype == 5u && dlen >= 7u && in_bot_if) { /* Endpoint */
            uint8_t addr = cfg[off + 2u];
            uint8_t attr = cfg[off + 3u] & 3u;
            uint16_t mps = (uint16_t)cfg[off + 4u] | ((uint16_t)cfg[off + 5u] << 8);
            if (attr == 2u) { /* Bulk */
                if ((addr & 0x80u) && !ep_in) { ep_in = addr & 0x0fu; mps_in = mps & 0x7ffu; }
                else if (!(addr & 0x80u) && !ep_out) { ep_out = addr & 0x0fu; mps_out = mps & 0x7ffu; }
            }
        }
        off += dlen;
    }
    if (mouse_only && mouse_ep &&
        mouse_mps >= 3 && mouse_mps <= 1024 && interval && speed <= 3) {
        unsigned dci = 2 * mouse_ep + 1;
        if (speed == 3 && interval > 16) goto fail_slot;
        unsigned period = speed == 3 ? interval - 1 : 34u - (unsigned)__builtin_clz(interval);
        if (!ep0_control(&ep0,slot_id,0,9,cfg_val,0,0,0,false) ||
            !ep0_control(&ep0,slot_id,0x21,11,0,mouse_if,0,0,false)) goto fail_slot;
        void *report;
        if (!ring_init(&mouse_ring) || !alloc_dma_page(&mouse_dma,&report)) goto fail_slot;
        zero_mem(ic,4096);
        icc[1] = 1u | (1u << dci);
        copy_mem(sc,dev_va,xh.ctx_size);
        sc[0] = (sc[0] & ~(31u << 27)) | (dci << 27);
        uint32_t *ep = (uint32_t *)(ic + (1+dci)*xh.ctx_size);
        ep[0] = period << 16;
        ep[1] = (mouse_mps << 16) | (7u << 3) | (3u << 1);
        ep[2] = (uint32_t)mouse_ring.phys | 1;
        ep[3] = mouse_ring.phys >> 32;
        ep[4] = mouse_mps | (mouse_mps << 16);
        mb();
        if (!send_cmd((uint32_t)in_ctx_pa,in_ctx_pa>>32,0,
                      (TRB_CFG_EP<<10)|(slot_id<<24),0)) goto fail_slot;
        xh.mouse.ring = mouse_ring;
        xh.mouse.dma = mouse_dma;
        xh.mouse.report = report;
        xh.mouse.slot = slot_id;
        xh.mouse.dci = dci;
        xh.mouse.packet = mouse_mps;
        log_text("XHCI.MOUSE boot HID port="); log_hex(port);
        log_text(" interface="); log_hex(mouse_if); log_text("\n");
        (void)pmm_free_page(in_ctx_pa);
        return true;
    }
    probe_step="endpoints";
    if (mouse_only || !ep_in || !ep_out) { port_stage = 99; goto fail_slot; }
    if (ss) { log_text("XHCI.SS bulk_in="); log_hex(ep_in); log_text(" bulk_out="); log_hex(ep_out); }
    xh.slot_id = slot_id;
    port_stage = 3;

    if (!ep0_control(&ep0, slot_id, 0x00, 9, cfg_val, 0, 0, 0, false))
        goto fail_slot;

    if (!ring_init(&xh.bulk_in) || !ring_init(&xh.bulk_out))
        goto fail_slot;

    xh.dci_in = (uint32_t)ep_in * 2u + 1u;
    xh.dci_out = (uint32_t)ep_out * 2u;
    uint32_t max_dci = xh.dci_in > xh.dci_out ? xh.dci_in : xh.dci_out;

    zero_mem(ic, 4096);
    icc[1] = 1u | (1u << xh.dci_in) | (1u << xh.dci_out);
    /* Copy current Slot Context from Device Context and update Context Entries */
    copy_mem(sc, dev_va, xh.ctx_size);
    sc[0] = (sc[0] & ~(0x1fu << 27)) | (max_dci << 27);

    uint32_t *ein = (uint32_t *)(ic + (xh.dci_in + 1u) * xh.ctx_size);
    ein[1] = ((uint32_t)mps_in << 16) | (6u << 3) | (3u << 1); /* Bulk-IN, CErr=3 */
    ein[2] = (uint32_t)xh.bulk_in.phys | 1u;
    ein[3] = (uint32_t)(xh.bulk_in.phys >> 32);
    ein[4] = 3072u;

    uint32_t *eout = (uint32_t *)(ic + (xh.dci_out + 1u) * xh.ctx_size);
    eout[1] = ((uint32_t)mps_out << 16) | (2u << 3) | (3u << 1); /* Bulk-OUT, CErr=3 */
    eout[2] = (uint32_t)xh.bulk_out.phys | 1u;
    eout[3] = (uint32_t)(xh.bulk_out.phys >> 32);
    eout[4] = 3072u;
    mb();

    if (!send_cmd((uint32_t)in_ctx_pa, (uint32_t)(in_ctx_pa >> 32), 0,
                  (TRB_CFG_EP << 10) | (slot_id << 24), 0))
        goto fail_slot;
    port_stage = 4;

    /* SCSI INQUIRY + TEST UNIT READY (with Unit Attention retry) */
    uint8_t inq[6] = {0x12u, 0, 0, 0, 36u, 0};
    (void)scsi_bot_cmd(inq, 6, true, 36u, 0);

    bool tur_ok = false;
    for (unsigned attempt = 0; attempt < 15u; attempt++) {
        uint8_t tur[6] = {0, 0, 0, 0, 0, 0};
        if (scsi_bot_cmd(tur, 6, false, 0, 0)) { tur_ok = true; break; }
        uint8_t rs[6] = {0x03u, 0, 0, 0, 18u, 0};
        (void)scsi_bot_cmd(rs, 6, true, 18u, 0);
        delay_ms(100u);
    }
    if (!tur_ok) goto fail_slot;

    /* SCSI READ CAPACITY (10) */
    uint8_t rc10[10] = {0x25u, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (!scsi_bot_cmd(rc10, 10, true, 8u, 0)) goto fail_slot;
    uint32_t last_lba32 = be32(xh.data_va[0]);
    uint32_t blk_sz = be32(xh.data_va[0] + 4u);
    if (blk_sz != 512u || last_lba32 == 0 || last_lba32 == 0xffffffffu)
        goto fail_slot;
    uint64_t disk_sectors = (uint64_t)last_lba32 + 1u;

    uint64_t part_base = 0, part_sectors = 0, esp_base = 0, esp_sectors = 0;
    if (probe_gpt_partition(disk_sectors, &part_base, &part_sectors, &esp_base, &esp_sectors)) {
        xh.base_lba = part_base;
        xh.sectors = part_sectors;
        xh.log_lba = probe_esp_boot_log(esp_base, esp_sectors);
        if (!xh.log_lba && part_sectors > (UINT64_C(55) * 1024u * 1024u * 2u + 1024u)) {
            xh.log_lba = part_base + part_sectors - 512u;
            xh.sectors = part_sectors - 512u;
        }
        log_text("XHCI.BOT gpt=SYLE-WIN11 port="); log_hex(port);
        log_text(" base_lba="); log_hex(part_base);
        log_text(" sectors="); log_hex(xh.sectors);
        if (xh.log_lba) { log_text(" log_lba="); log_hex(xh.log_lba); }
        return true;
    }
    if (fwb_kvm_environment()) {
        xh.base_lba = 0;
        xh.sectors = disk_sectors;
        log_text("XHCI.BOT kvm_whole_disk port="); log_hex(port);
        log_text(" sectors="); log_hex(disk_sectors);
        return true;
    }
    log_text("XHCI.BOT no SYLE-WIN11 GPT on port="); log_hex(port);

fail_slot:
    if (port_stage != 99 || ss) {
        log_text("XHCI.P_FAIL port="); log_hex(port);
        log_text(" stage="); log_hex(port_stage);
        if (ss && port_stage<=2) {
            log_text(" step="); log_text(probe_step);
            log_text(" last_cc="); log_hex(probe_cc);
        }
    }
    if (send_cmd(0, 0, 0, (TRB_DISABLE_SLOT << 10) | (slot_id << 24), 0)) {
        xh.dcbaa[slot_id] = 0;
        if (ep0.phys) (void)pmm_free_page(ep0.phys);
        if (dev_ctx_pa) (void)pmm_free_page(dev_ctx_pa);
        if (in_ctx_pa) (void)pmm_free_page(in_ctx_pa);
        if (mouse_ring.phys) (void)pmm_free_page(mouse_ring.phys);
        if (mouse_dma) (void)pmm_free_page(mouse_dma);
    }
    if (xh.slot_id == slot_id) xh.slot_id = 0;
    return false;
}

static void bios_handoff(volatile uint8_t *cap, uint32_t hccparams1, size_t bar_size) {
    uint32_t xecp = (hccparams1 >> 16) * 4u;
    for (unsigned hop = 0; hop < 32u && xecp && xecp + 8u <= bar_size; hop++) {
        uint32_t val = rd32(cap, xecp);
        uint32_t cap_id = val & 0xffu;
        if (cap_id == 1u) { /* USBLEGSUP */
            wr32(cap, xecp, val | (1u << 24)); /* OS Owned */
            for (unsigned i = 0; i < 5000000u; i++) {
                if (!(rd32(cap, xecp) & (1u << 16))) break;
                io_pause();
            }
            /* Disable legacy SMIs */
            uint32_t ctl = rd32(cap, xecp + 4u);
            ctl &= ~0x0000e01fu;
            ctl |= 0xe0000000u;
            wr32(cap, xecp + 4u, ctl);
            return;
        }
        uint32_t next = ((val >> 8) & 0xffu) * 4u;
        if (!next) break;
        xecp += next;
    }
}

static bool probe_controller(uint8_t bus, uint8_t dev, uint8_t fn) {
    uint32_t bar0 = pci_r32(bus, dev, fn, 0x10u);
    if ((bar0 & 1u) != 0) return false; /* must be MMIO */
    bool is64 = ((bar0 >> 1) & 3u) == 2u;
    uint32_t bar1 = is64 ? pci_r32(bus, dev, fn, 0x14u) : 0u;
    uint64_t bar_pa = ((uint64_t)bar1 << 32) | (bar0 & ~0xfu);
    if (!bar_pa) return false;

    /* Enable Memory Space + Bus Master, disable legacy INTx */
    uint32_t cmd = pci_r32(bus, dev, fn, 0x04u);
    pci_w32(bus, dev, fn, 0x04u, (cmd & 0xffffu) | 0x0406u);

    size_t bar_size = 65536u;
    volatile uint8_t *base = (volatile uint8_t *)paging_map_mmio(bar_pa, bar_size);
    if (!base) { log_text("XHCI.MAP_FAIL bar="); log_hex(bar_pa); return false; }

    uint8_t caplen = base[0];
    uint32_t hcsparams1 = rd32(base, 0x04u);
    uint32_t hcsparams2 = rd32(base, 0x08u);
    uint32_t hccparams1 = rd32(base, 0x10u);
    uint32_t dboff = rd32(base, 0x14u) & ~3u;
    uint32_t rtsoff = rd32(base, 0x18u) & ~0x1fu;
    log_text("XHCI.PROBE bar="); log_hex(bar_pa);
    if (caplen < 0x20u || dboff >= bar_size || rtsoff + 0x40u > bar_size) return false;

    bios_handoff(base, hccparams1, bar_size);

    xh.mouse = (__typeof__(xh.mouse)){0};
    xh.cap = base;
    xh.op = base + caplen;
    xh.rt = base + rtsoff;
    xh.db = (volatile uint32_t *)(base + dboff);
    xh.max_slots = hcsparams1 & 0xffu;
    if (xh.max_slots > 32u) xh.max_slots = 32u;
    xh.max_ports = (hcsparams1 >> 24) & 0xffu;
    read_port_protocols(base,(hccparams1>>16)*4u,bar_size,xh.max_ports);
    xh.ctx_size = (hccparams1 & 4u) ? 64u : 32u;

    /* Stop controller */
    wr32(xh.op, 0x00u, rd32(xh.op, 0x00u) & ~1u);
    for (unsigned i = 0; i < 2000000u; i++) {
        if (rd32(xh.op, 0x04u) & 1u) break;
        io_pause();
    }
    /* HCRST */
    wr32(xh.op, 0x00u, rd32(xh.op, 0x00u) | 2u);
    for (unsigned i = 0; i < 5000000u; i++) {
        if (!(rd32(xh.op, 0x00u) & 2u) && !(rd32(xh.op, 0x04u) & (1u << 11))) break;
        io_pause();
    }
    if ((rd32(xh.op, 0x00u) & 2u) || (rd32(xh.op, 0x04u) & (1u << 11))) return false;

    void *dcbaa_va = 0, *evt_va = 0, *erst_va = 0;
    if (!alloc_low_page(&xh.dcbaa_pa, &dcbaa_va) ||
        !ring_init(&xh.cmd) ||
        !alloc_low_page(&xh.evt_pa, &evt_va) ||
        !alloc_low_page(&xh.erst_pa, &erst_va))
        return false;
    xh.dcbaa = (uint64_t *)dcbaa_va;
    xh.evt_virt = (struct xhci_trb *)evt_va;
    xh.evt_idx = 0;
    xh.evt_cycle = 1;

    /* Allocate Scratchpad Buffers if required by controller (Intel Meteor Lake requires this). */
    uint32_t sp_hi = (hcsparams2 >> 21) & 0x1fu;
    uint32_t sp_lo = (hcsparams2 >> 27) & 0x1fu;
    uint32_t sp_cnt = (sp_hi << 5) | sp_lo;
    if (sp_cnt > 0) {
        if (sp_cnt > 512u) return false;
        uint64_t arr_pa = 0;
        void *arr_va = 0;
        if (!alloc_low_page(&arr_pa, &arr_va)) return false;
        uint64_t *arr = (uint64_t *)arr_va;
        for (uint32_t i = 0; i < sp_cnt; i++) {
            uint64_t p_pa = 0;
            void *p_va = 0;
            if (!alloc_low_page(&p_pa, &p_va)) return false;
            arr[i] = p_pa;
        }
        xh.dcbaa[0] = arr_pa;
    }

    struct xhci_erst_entry *erst = (struct xhci_erst_entry *)erst_va;
    erst[0].base = xh.evt_pa;
    erst[0].size = 256u;
    erst[0].rsvd = 0;
    mb();

    wr32(xh.op, 0x38u, xh.max_slots); /* CONFIG */
    wr64(xh.op, 0x30u, xh.dcbaa_pa);  /* DCBAAP */
    wr64(xh.op, 0x18u, xh.cmd.phys | 1u); /* CRCR, RCS=1 */

    wr32(xh.rt, 0x20u, 0u);           /* IMAN: polling, no interrupts */
    wr32(xh.rt, 0x28u, 1u);           /* ERSTSZ */
    wr64(xh.rt, 0x38u, xh.evt_pa);    /* ERDP */
    wr64(xh.rt, 0x30u, xh.erst_pa);   /* ERSTBA */
    mb();

    /* Start controller (RS=1) */
    wr32(xh.op, 0x00u, 1u);
    for (unsigned i = 0; i < 2000000u; i++) {
        if (!(rd32(xh.op, 0x04u) & 1u)) break;
        io_pause();
    }
    if (rd32(xh.op, 0x04u) & 1u) return false;

    /* Wait for USB 2.0/3.0 root hub ports to finish link training after HCRST.
     * Real Intel Meteor Lake SuperSpeed ports need ~150-500 ms to reach U0. */
    for (unsigned pass = 0; pass < 2u; pass++) {
        delay_ms(pass == 0 ? 250u : 500u);
        for (uint32_t port = 1u; port <= xh.max_ports; port++) {
            if (setup_port(port, false,pass)) {
                for (unsigned next = 1; !xh.mouse.slot && next <= xh.max_ports; next++)
                    if (next != port && setup_port(next, true,pass)) break;
                if (xh.mouse.slot) mouse_submit();
                log_text("XHCI.CTRL bound bus="); log_hex(bus);
                log_text(" dev="); log_hex(dev);
                log_text(" fn="); log_hex(fn);
                return true;
            }
        }
    }

    /* No matching USB BOT disk on this controller: halt it before trying next. */
    wr32(xh.op, 0x00u, 0u);
    return false;
}

/* Complete all shared DMA buffers before any controller can use them.
 * A failed allocation retains its prefix; the next bind fills only holes. */
static bool xhci_prepare_buffers(void) {
    if (!xh.scratch) {
        void *sva = 0;
        if (!alloc_low_page(&xh.scratch_pa, &sva)) return false;
        xh.scratch = (uint8_t *)sva;
    }
    for (unsigned i = 0; i < XHCI_DATA_PAGES; i++) {
        if (xh.data_va[i]) continue;
        void *dva = 0;
        if (!alloc_low_page(&xh.data_pa[i], &dva)) return false;
        xh.data_va[i] = (uint8_t *)dva;
    }
    return true;
}

bool syle_xhci_bind(struct vrw_store *out) {
    if (!out || xh.ready || xh.failed) return false;

    if (!xhci_prepare_buffers()) return false;

    for (uint32_t bus = 0; bus < 256u; bus++) {
        for (uint8_t dev = 0; dev < 32u; dev++) {
            uint32_t id0 = pci_r32((uint8_t)bus, dev, 0, 0);
            if ((id0 & 0xffffu) == 0xffffu) continue;
            uint32_t hdr = pci_r32((uint8_t)bus, dev, 0, 0x0cu);
            uint8_t max_fn = ((hdr >> 16) & 0x80u) ? 8u : 1u;
            for (uint8_t fn = 0; fn < max_fn; fn++) {
                uint32_t id = pci_r32((uint8_t)bus, dev, fn, 0);
                if ((id & 0xffffu) == 0xffffu) continue;
                uint32_t cls = pci_r32((uint8_t)bus, dev, fn, 0x08u);
                if ((cls >> 8) == 0x0c0330u) {
                    if (probe_controller((uint8_t)bus, dev, fn)) {
                        xh.ready = true;
                        xh.bus = (uint8_t)bus;
                        xh.dev = dev;
                        xh.fn = fn;
                        xhci_batch.sectors = VRW_BATCH_SECTORS;
                        xhci_batch.transfer = xhci_transfer;
                        *out = (struct vrw_store){
                            .ctx = 0,
                            .sectors = xh.sectors,
                            .read = xhci_read_sector,
                            .write = xhci_write_sector,
                            .flush = xhci_flush,
                            .batch = &xhci_batch,
                        };
                        if (xh.log_lba) {
                            log_text("USB.LOG session_tsc="); log_hex(xhci_rdtsc());
                            syle_xhci_dump_log();
                        } else log_text("USB.LOG unavailable: no log extent\n");
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

bool syle_xhci_bound_bdf(uint8_t *bus, uint8_t *dev, uint8_t *fn) {
    if (!xh.ready) return false;
    if (bus) *bus = xh.bus;
    if (dev) *dev = xh.dev;
    if (fn) *fn = xh.fn;
    return true;
}

/* The header is the commit record. Publish it only after the new payload
 * sectors are stable. A log barrier must not drain the guest write window. */
bool syle_xhci_dump_log(void) {
    static size_t committed;
    static uint64_t committed_base;
    static bool warned;
    if (!xh.ready || xh.failed || !xh.log_lba || (usb_work && !usb_running)) return false;
    size_t len = 0;
    const char *buf = krnl_log_buffer(&len);
    uint64_t base = krnl_log_base();
    if (!buf || !len || len > 262144u - 16u) return false;
    /* Serial output may append or roll while the BOT checkpoint is waiting. */
    static char snapshot[262144u-16u];
    if (usb_running) { copy_mem(snapshot,buf,len); buf=snapshot; }
    writing_checkpoint = true;
    uint32_t seq = xh.log_seq + 1u;
    uint32_t first = 1;
    if (xh.log_seq && base == committed_base && committed <= len) {
        first = (16u + committed) / 512u;
        if (!first) first = 1;
    }
    uint32_t end = (16u + len + 511u) / 512u;
    static uint8_t chunk[512u * VRW_BATCH_SECTORS];
    for (uint32_t sector = first; sector < end;) {
        unsigned count = end-sector;
        if (count > VRW_BATCH_SECTORS) count = VRW_BATCH_SECTORS;
        size_t offset = sector*512u-16u, bytes = count*512u;
        size_t used = len-offset < bytes ? len-offset : bytes;
        copy_mem(chunk, buf+offset, used);
        zero_mem(chunk+used, bytes-used);
        if (!scsi_rw10(true, xh.log_lba+sector, count, chunk)) goto failed;
        sector += count;
    }
    if (first < end && !sync_device_cache()) goto failed;
    uint8_t header[512] = "SYLELOG1";
    uint32_t size = (uint32_t)len;
    copy_mem(header+8, &size, 4);
    copy_mem(header+12, &seq, 4);
    copy_mem(header+16, buf, len < 496u ? len : 496u);
    if (!scsi_rw10(true, xh.log_lba, 1, header) || !sync_device_cache()) goto failed;
    if (!scsi_rw10(false, xh.log_lba, 1, chunk)) goto failed;
    for (unsigned i=0; i<512; i++) if (chunk[i]!=header[i]) goto failed;
    xh.log_seq=seq;
    committed=len;
    committed_base=base;
    warned=false;
    writing_checkpoint=false;
    return true;
failed:
    writing_checkpoint=false;
    if (!warned) log_text("USB.LOG checkpoint failed; retry pending\n");
    warned=true;
    return false;
}

bool syle_xhci_close(void) {
    if (xh.failed) return false;
    if (!xh.ready) return true;
    syle_xhci_dump_log();
    if (!xhci_flush(0)) return false;
    if (xh.op) wr32(xh.op, 0x00u, 0u);
    xh.ready = false;
    xh.sectors = 0;
    xh.base_lba = 0;
    xh.log_lba = 0;
    return true;
}
