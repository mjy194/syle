// Local APIC interrupt state.
extern "C" {
    #include "../../../hv/lapic.h"
}

#define APIC_BASE_XAPIC UINT64_C(0xfee00900)
#define APIC_BASE_X2APIC UINT64_C(0xfee00d00)

static int highest(const uint32_t bitmap[8]) {
    for (int vector = 255; vector >= 0; --vector)
        if (bitmap[(unsigned)vector / 32] & (UINT32_C(1) << (vector % 32)))
            return vector;
    return -1;
}
static bool enabled(const struct lapic *a) {
    return a->base == APIC_BASE_X2APIC && (a->svr & 0x100) != 0;
}
void lapic_init(struct lapic *a) {
    *a = {};
    a->base = APIC_BASE_XAPIC;
    a->svr = 0xff;
}
bool lapic_enqueue_fixed(struct lapic *a, unsigned vector) {
    if(!a || !enabled(a) || vector<16 || vector>255) return false;
    a->irr[vector/32] |= UINT32_C(1) << (vector%32);
    return true;
}
bool lapic_enqueue_external(struct lapic *a, unsigned vector) {
    return vector>=32 && lapic_enqueue_fixed(a,vector);
}
bool lapic_eoi_vector(struct lapic *a, uint8_t *vector) {
    if(!a || !vector || a->base!=APIC_BASE_X2APIC) return false;
    int retired=highest(a->isr);
    if(retired<0) return false;
    a->isr[(unsigned)retired/32] &= ~(UINT32_C(1) << (retired%32));
    *vector=(uint8_t)retired;
    return true;
}
uint8_t lapic_ppr(const struct lapic *a) {
    int in_service = highest(a->isr);
    unsigned isr_class = in_service < 0 ? 0 : (unsigned)in_service & 0xf0u;
    /* Equal priority class selects the entire TPR, including its low nibble.
     * If ISR wins, PPR's low nibble is zero. */
    return (a->tpr & 0xf0u) >= isr_class ? a->tpr : (uint8_t)isr_class;
}
bool lapic_read(const struct lapic *a, uint32_t msr, uint64_t *value) {
    uint64_t result;
    if (msr == 0x1b) {
        *value = a->base;
        return true;
    }
    if (a->base != APIC_BASE_X2APIC) return false;
    if (msr >= 0x810 && msr <= 0x817) result = a->isr[msr - 0x810];
    else if (msr >= 0x820 && msr <= 0x827) result = a->irr[msr - 0x820];
    else switch (msr) {
    case 0x802: result = 0; break; /* fixed single-vCPU APIC ID */
    case 0x803: result = 0x14; break; /* diagnostic version, not LVT support */
    case 0x808: result = a->tpr; break;
    case 0x80a: result = lapic_ppr(a); break;
    case 0x80f: result = a->svr; break;
    default: return false; /* EOI and self-IPI are write-only */
    }
    *value = result;
    return true;
}
bool lapic_write(struct lapic *a, uint32_t msr, uint64_t value) {
    if (msr == 0x1b) {
        /* Fixed base and BSP identity. Allow idempotence and only the one
         * supported mode transition; disable/back-transition are rejected. */
        if (value != a->base &&
            !(a->base == APIC_BASE_XAPIC && value == APIC_BASE_X2APIC))
            return false;
        a->base = value;
        return true;
    }
    if (a->base != APIC_BASE_X2APIC) return false;
    switch (msr) {
    case 0x808:
        if (value > 0xff) return false;
        a->tpr = (uint8_t)value;
        return true;
    case 0x80f:
        /* Only vector and software-enable supported. Suppression/focus and
         * reserved fields are not silently accepted. */
        if ((value & ~UINT64_C(0x1ff)) || (value & 0xff) < 32) return false;
        a->svr = (uint16_t)value;
        return true;
    case 0x80b: {
        if (value != 0) return false;
        uint8_t vector;
        (void)lapic_eoi_vector(a,&vector);
        return true; /* EOI with no in-service vector is a no-op */
    }
    case 0x83f:
        if (!enabled(a) || value < 32 || value > 255) return false;
        a->irr[value / 32] |= UINT32_C(1) << (value % 32);
        return true; /* repeated pending same vector coalesces */
    default:
        return false;
    }
}
bool lapic_select(const struct lapic *a, uint8_t *vector) {
    if (!enabled(a)) return false;
    int pending = highest(a->irr);
    if (pending < 0 || ((unsigned)pending & 0xf0u) <= (lapic_ppr(a) & 0xf0u))
        return false;
    *vector = (uint8_t)pending;
    return true;
}
bool lapic_accept(struct lapic *a, uint8_t vector) {
    uint8_t selected;
    if (!lapic_select(a, &selected) || selected != vector) return false;
    uint32_t bit = UINT32_C(1) << (vector % 32);
    a->irr[vector / 32] &= ~bit;
    a->isr[vector / 32] |= bit;
    return true;
}

bool lapic_window_caps(uint64_t caps) {
    return !(caps & 4) && ((caps >> 32) & 4);
}
bool lapic_window_arm(const struct lapic *a, bool armed, bool injected,
    uint64_t pending, uint64_t activity) {
    uint8_t vector;
    return !armed && !injected && !(pending & (1ULL<<31)) &&
           activity==0 && lapic_select(a,&vector);
}
bool lapic_window_ready(const struct lapic *a, uint64_t reason, uint64_t flags,
    uint64_t blocking, uint64_t activity, uint64_t pending, uint64_t vectoring,
    uint8_t *vector) {
    return reason==7 && (flags & (1u<<9)) && !blocking && !activity &&
           !(pending & (1ULL<<31)) && !(vectoring & (1ULL<<31)) &&
           lapic_select(a,vector);
}

/* Intel SDM Vol3C 326019-084US §§27.3.1,27.7.1:
 * type3 exception may vector with guest MOVSS blocking; vectoring consumes
 * shadow architecturally. Never relax external-interrupt window policy. */
bool lapic_collision_ud_ready(const struct lapic *a, uint64_t reason,
    uint64_t info,uint64_t blocking,uint64_t flags,uint64_t activity,
    uint64_t pending,uint64_t vectoring,bool already_injected) {
    uint8_t selected;
    return !already_injected && reason==0 && info==UINT64_C(0x80000306) &&
           blocking==2 && (flags&(1u<<9)) && !(flags&(1u<<8)) && !activity &&
           !(pending&(1ULL<<31)) && !(vectoring&(1ULL<<31)) &&
           lapic_select(a,&selected) && selected==0x40;
}

bool lapic_irq_ack_valid(uint64_t reason, uint64_t rip, uint64_t first_handler_rip,
                         uint64_t vectoring) {
    return reason==31 && rip==first_handler_rip && !(vectoring&(UINT64_C(1)<<31));
}

// Programmable LAPIC timer.
extern "C" {
    #include "../../../hv/lapic_timer.h"
}

static unsigned divisor(uint32_t config) {
    /* Encoding bits [3,1,0]; bit2 is reserved. */
    static const unsigned values[8] = {2,4,8,16,32,64,128,1};
    return values[(config & 3) | ((config >> 1) & 4)];
}
static bool periodic(const struct lapic_timer *t) {
    return t->periodic_supported && (t->lvt&(1u<<17));
}
/* Called only at/after deadline. Calculate without changing the timer so
 * overflow cannot partly consume pending expiry or advance last_now. */
static bool next_phase(const struct lapic_timer *t, uint64_t now,
                        uint64_t *next, uint64_t *expirations) {
    if(!t->period || now<t->deadline) return false;
    uint64_t elapsed=(now-t->deadline)/t->period;
    if(elapsed==UINT64_MAX) return false;
    uint64_t count=elapsed+1;
    if(count>(UINT64_MAX-t->deadline)/t->period) return false;
    *next=t->deadline+count*t->period;
    *expirations=count;
    return true;
}
void lapic_timer_init_mode(struct lapic_timer *t, uint64_t now,
                           bool periodic_supported) {
    *t = {};
    t->lvt = 1u << 16;
    t->last_now = now;
    t->periodic_supported = periodic_supported;
}
void lapic_timer_init(struct lapic_timer *t, uint64_t now) {
    lapic_timer_init_mode(t,now,false);
}
void lapic_timer_init_guest(struct lapic_timer *t, uint64_t now) {
    lapic_timer_init_mode(t,now,true);
    t->guest_profile=true;
}
bool lapic_timer_mmio(struct lapic_timer *t,uint64_t offset,unsigned width,
                      bool write,uint32_t *value,uint64_t now) {
    if(!t || !value || width!=4) return false;
    uint32_t msr;
    switch(offset) {
    case 0x320: msr=0x832;break;
    case 0x380: msr=0x838;break;
    case 0x390: msr=0x839;break;
    case 0x3e0: msr=0x83e;break;
    default: return false;
    }
    if(write) return lapic_timer_write(t,msr,*value,now);
    uint64_t result;
    if(!lapic_timer_read(t,msr,now,&result)) return false;
    *value=(uint32_t)result;
    return true;
}
bool lapic_timer_read(struct lapic_timer *t,uint32_t msr,
                      uint64_t now,uint64_t *value) {
    if(now<t->last_now) return false;
    uint64_t result;
    switch(msr) {
    case 0x832: result=t->lvt;break;
    case 0x838: result=t->initial;break;
    case 0x83e: result=t->divide;break;
    case 0x839:
        result=0;
        if(t->armed) {
            uint64_t deadline=t->deadline;
            if(now>=deadline && periodic(t)) {
                uint64_t ignored;
                if(!next_phase(t,now,&deadline,&ignored)) return false;
            }
            if(now<deadline) {
                uint64_t remaining=deadline-now;
                uint64_t quantum=LAPIC_TIMER_BASE_TICKS*divisor(t->divide);
                result=remaining/quantum+(remaining%quantum!=0);
            }
        }
        break;
    default: return false;
    }
    t->last_now=now;*value=result;return true;
}
bool lapic_timer_write(struct lapic_timer *t,uint32_t msr,
                       uint64_t value,uint64_t now) {
    if(now<t->last_now) return false;
    switch(msr) {
    case 0x832:
        /* Fixed delivery; optional periodic only. Deadline mode and
         * reserved/status fields remain rejected in both profiles. */
        if((t->armed && (!t->guest_profile || now>=t->deadline)) ||
           (value&~UINT64_C(0x300ff)) ||
           ((value&0xff)<32 && !(t->guest_profile && (value&(1u<<16)))) ||
           ((value&(1u<<17)) && !t->periodic_supported))
            return false;
        t->lvt=(uint32_t)value;
        break;
    case 0x83e:
        if(t->armed || (value&~UINT64_C(0xb))) return false;
        t->divide=(uint32_t)value;
        break;
    case 0x838: {
        if(value>UINT32_MAX) return false;
        uint64_t delta=value*LAPIC_TIMER_BASE_TICKS*divisor(t->divide);
        if(value && (((t->lvt&0xff)<32 && !(t->guest_profile && (t->lvt&(1u<<16)))) || delta>UINT64_MAX-now)) return false;
        t->initial=(uint32_t)value;
        t->armed=value!=0;
        t->deadline=value?now+delta:0;
        t->period=delta;
        t->last_expirations=0;
        break;
    }
    default: return false; /* includes read-only current-count register */
    }
    t->last_now=now;
    return true;
}
enum lapic_timer_event lapic_timer_poll(struct lapic_timer *t,
                                       uint64_t now,uint8_t *vector) {
    if(now<t->last_now) return LAPIC_TIMER_INVALID;
    if(!t->armed || now<t->deadline) {
        t->last_now=now;t->last_expirations=0;
        return LAPIC_TIMER_NONE;
    }
    uint64_t next=0,count=1;
    if(periodic(t) && !next_phase(t,now,&next,&count)) return LAPIC_TIMER_INVALID;
    t->last_now=now;t->last_expirations=count;
    if(periodic(t)) t->deadline=next;
    else t->armed=false; /* consume one-shot expiry even if masked */
    if(t->lvt&(1u<<16)) return LAPIC_TIMER_MASKED;
    *vector=(uint8_t)t->lvt;
    return LAPIC_TIMER_IRQ;
}
bool lapic_timer_reload(const struct lapic_timer *t,uint64_t now,
                         unsigned shift,uint32_t *ticks) {
    if(now<t->last_now || shift>31) return false;
    uint64_t result=0;
    if(t->armed && now<t->deadline) {
        uint64_t delta=t->deadline-now;
        uint64_t quantum=UINT64_C(1)<<shift;
        result=delta/quantum+(delta%quantum!=0);
        if(result>UINT32_MAX) result=UINT32_MAX;
    }
    *ticks=(uint32_t)result;return true;
}
bool lapic_timer_caps(uint64_t pin,uint64_t exit) {
    const uint64_t p=UINT64_C(1)<<6,e=UINT64_C(1)<<22;
    return !(pin&p) && ((pin>>32)&p) && !(exit&e) && ((exit>>32)&e);
}

// Guest APIC MSR and MMIO model.
extern "C" {
    #include "guest_apic.h"
}
#define MASK (1u<<16)
static int slot(uint32_t msr) {
    switch(msr) {
    case 0x82f:return 0;case 0x833:return 1;case 0x834:return 2;
    case 0x835:return 3;case 0x836:return 4;case 0x837:return 5;
    default:return -1;
    }
}
void guest_apic_init_mode(struct guest_apic *a,uint64_t now,bool x2apic) {
    *a = {};
    a->x2apic = x2apic;
    a->dfr = UINT32_MAX;
    lapic_init(&a->irq);
    /* Priority core uses MSR numbering in either exposed register mode. */
    (void)lapic_write(&a->irq,0x1b,UINT64_C(0xfee00d00));
    lapic_timer_init_guest(&a->timer,now);
    for(unsigned i=0;i<6;i++) a->lvt[i]=MASK;
}
void guest_apic_init(struct guest_apic *a,uint64_t now) {
    guest_apic_init_mode(a,now,true);
}
bool guest_apic_enqueue(struct guest_apic *a,unsigned v,bool level) {
    if(!a || v<32 || v>255) return false;
    uint32_t bit=UINT32_C(1)<<(v%32);
    if((a->irq.irr[v/32]&bit) && !!(a->pending_level[v/32]&bit)!=level)
        return false;
    if((a->irq.isr[v/32]&bit) && !!(a->tmr[v/32]&bit)!=level)
        return false;
    if(!lapic_enqueue_external(&a->irq,v)) return false;
    if(level) a->tmr[v/32]|=bit;
    else a->tmr[v/32]&=~bit;
    if(level) a->pending_level[v/32]|=bit;
    else a->pending_level[v/32]&=~bit;
    return true;
}
bool guest_apic_select(const struct guest_apic *a,uint8_t *v) {
    return a && v && lapic_select(&a->irq,v);
}
bool guest_apic_accept(struct guest_apic *a,uint8_t v) {
    if(!a || !lapic_accept(&a->irq,v)) return false;
    uint32_t bit=UINT32_C(1)<<(v%32);
    a->tmr[v/32]=(a->tmr[v/32]&~bit)|(a->pending_level[v/32]&bit);
    a->pending_level[v/32]&=~bit;
    return true;
}
bool guest_apic_poll(struct guest_apic *a,uint64_t now) {
    if(!a) return false;
    struct guest_apic n=*a;uint8_t v;
    enum lapic_timer_event e=lapic_timer_poll(&n.timer,now,&v);
    if(e==LAPIC_TIMER_INVALID) return false;
    if(e==LAPIC_TIMER_IRQ && (n.irq.svr&0x100) && !guest_apic_enqueue(&n,v,false))
        return false;
    *a=n;return true;
}
static bool read_register(struct guest_apic *a,uint32_t msr,uint64_t now,uint64_t *out) {
    if(!a || !out || now<a->timer.last_now) return false;
    struct guest_apic n=*a;uint64_t v;
    int index=slot(msr);
    if(index>=0) v=a->lvt[index];
    else if(msr>=0x818 && msr<=0x81f) v=a->tmr[msr-0x818];
    else switch(msr) {
    case 0x1b:v=a->x2apic?UINT64_C(0xfee00d00):UINT64_C(0xfee00900);break;
    case 0x803:v=0x60014;break; /* max LVT index 6, no EOI suppression */
    case 0x80d:v=1;break; /* x2APIC ID0 cluster0 logical bit0 */
    case 0x828:v=0;break; /* unsupported messages reject, ESR stays clear */
    case 0x830:v=a->icr;break;
    case 0x832:case 0x838:case 0x839:case 0x83e:
        if(!lapic_timer_read(&n.timer,msr,now,&v)) return false;
        break;
    default:if(!lapic_read(&n.irq,msr,&v)) return false;
        break;
    }
    n.timer.last_now=now;*a=n;*out=v;return true;
}
static bool write_inner(struct guest_apic *a,uint32_t msr,uint64_t value,
                        uint64_t now,struct guest_apic_effect *effect) {
    int index=slot(msr);
    if(index>=0) {
        /* Unsupported device sources stay masked. Preserve programmable
         * vector/delivery/polarity/trigger fields, reject status/reserved. */
        uint64_t allowed=0x100ff;
        if(msr==0x835 || msr==0x836) allowed|=0xa700;
        else if(msr!=0x837) allowed|=0x700;
        if(!(value&MASK) || (value&~allowed)) return false;
        a->lvt[index]=(uint32_t)value;return true;
    }
    switch(msr) {
    case 0x1b:
        if(value==(a->x2apic?UINT64_C(0xfee00d00):UINT64_C(0xfee00900))) return true;
        if(!a->x2apic && value==UINT64_C(0xfee00d00)) {a->x2apic=true;return true;}
        return false; /* disable/relocation/back-transition not supported */
    case 0x80b:
        if(value) return false;
        if(lapic_eoi_vector(&a->irq,&effect->vector)) {
            unsigned v=effect->vector;
            effect->eoi=true;
            effect->level=(a->tmr[v/32]&(UINT32_C(1)<<(v%32)))!=0;
            if(!(a->irq.irr[v/32]&(UINT32_C(1)<<(v%32))))
                a->tmr[v/32]&=~(UINT32_C(1)<<(v%32));
        }
        return true;
    case 0x828:return value==0;
    case 0x830: {
        /* Fixed edge/asserted self IPI: explicit physical ID0, self shorthand
         * or all-including-self with only BSP present. No lowest/NMI/INIT/SIPI. */
        uint32_t lo=(uint32_t)value;
        unsigned shorthand=(lo>>18)&3;
        if((value>>32)!=0 || (lo&~0xc40ffu) || shorthand==3)
            return false;
        /* Priority class one is available for local software interrupts.
         * External pins and timers in this model start at vector 32. */
        if((lo&255)<32){
            if(!lapic_enqueue_fixed(&a->irq,lo&255))return false;
        }else if(!guest_apic_enqueue(a,lo&255,false))return false;
        a->icr=value;return true;
    }
    case 0x83f:
        if(value>255) return false;
        return guest_apic_enqueue(a,(unsigned)value,false);
    case 0x832:case 0x838:case 0x83e:
        return lapic_timer_write(&a->timer,msr,value,now);
    default:return lapic_write(&a->irq,msr,value);
    }
}
static bool write_register(struct guest_apic *a,uint32_t msr,uint64_t value,
                       uint64_t now,struct guest_apic_effect *effect) {
    if(!a || !effect || now<a->timer.last_now) return false;
    struct guest_apic n=*a;
    guest_apic_effect result{};
    if(!write_inner(&n,msr,value,now,&result)) return false;
    n.timer.last_now=now;*a=n;*effect=result;return true;
}

bool guest_apic_read(struct guest_apic *a,uint32_t msr,uint64_t now,uint64_t *out) {
    if(!a || (!a->x2apic && msr!=0x1b)) return false;
    return read_register(a,msr,now,out);
}
bool guest_apic_write(struct guest_apic *a,uint32_t msr,uint64_t value,
                       uint64_t now,struct guest_apic_effect *effect) {
    if(!a || (!a->x2apic && msr!=0x1b)) return false;
    return write_register(a,msr,value,now,effect);
}
bool guest_apic_mmio(struct guest_apic *a,uint64_t offset,unsigned width,
                    bool write,uint32_t *value,uint64_t now,
                    struct guest_apic_effect *effect) {
    if(!a || !value || !effect || a->x2apic || width!=4 || (offset&15) ||
       offset>=0x400 || offset==0x3f0 || now<a->timer.last_now) return false;
    struct guest_apic n=*a;
    guest_apic_effect e{};uint64_t out=*value;
    if(offset==0xd0 || offset==0xe0) {
        if(write) {
            if(offset==0xd0) {
                if(*value&0xffffff) return false;
                n.ldr=*value;
            } else {if(*value!=UINT32_MAX && *value!=0x0fffffffu) return false;n.dfr=*value;}
        } else out=offset==0xd0?n.ldr:n.dfr;
    } else if(offset==0x310) {
        if(write) n.icr=((uint64_t)(*value>>24)<<32)|(uint32_t)n.icr;
        else out=(n.icr>>32)<<24;
    } else if(offset==0x300 && write) {
        uint32_t command=*value;
        unsigned dest=(unsigned)(n.icr>>32);
        bool local=guest_apic_target(0,0,n.dfr,n.ldr,dest,command);
        /* Flat logical and physical fixed IPIs share the single receiver.
         * Writing ICR-high alone never sends an interrupt. */
        if((command&~0xc48ffu) || (command&255)<16) return false;
        if(local && !write_inner(&n,0x830,0x40000|(command&255),now,&e)) return false;
        n.icr=((uint64_t)dest<<32)|command;
    } else if(write) {
        if(!write_register(&n,0x800+(uint32_t)(offset/16),*value,now,&e)) return false;
    } else {
        if(!read_register(&n,0x800+(uint32_t)(offset/16),now,&out)) return false;
    }
    n.timer.last_now=now;*a=n;*effect=e;
    if(!write) *value=(uint32_t)out;
    return true;
}
#undef MASK

// Runtime LAPIC MMIO register access.
#include "lapic_register.h"

namespace {

    bool lapic_register_mmio(guest_apic *apic, uint32_t off, bool write, uint32_t *value, uint64_t now,
                             guest_apic_effect *effect) noexcept {
        if (!apic || !value)
            return false;
        if (write && !(apic->irq.svr & 0x100u) && (off == 0x2f0u || (off >= 0x320u && off <= 0x370u)))
            *value |= 1u << 16;
        if (write && off == 0xf0u) {
            if (*value & ~0x3ffu)
                return false;
            if (!(*value & 0x100u)) {
                for (unsigned i = 0; i < 6u; ++i)
                    apic->lvt[i] |= 1u << 16;
                apic->timer.lvt |= 1u << 16;
            }
            apic->irq.svr = *value | 15u;
        } else if (write && (off == 0x350u || off == 0x360u || off == 0x370u) &&
                   !(*value & ~(off == 0x370u ? 0x110ffu : 0x1f7ffu))) {
            // Delivery status and LINT remote IRR are read-only even on RMW writes.
            apic->lvt[off == 0x350u ? 3u : off == 0x360u ? 4u : 5u] = *value & ~0x5000u;
        } else if (write && (off == 0x330u || off == 0x340u || off == 0x2f0u)) {
            if (*value & ~0x117ffu)
                return false;
            apic->lvt[off == 0x2f0u ? 0u : off == 0x330u ? 1u : 2u] = *value & ~0x1000u;
        } else if (write && off == 0x3e0u && *value == apic->timer.divide) {
            // Re-selecting the current divisor preserves the running countdown.
        } else if (!guest_apic_mmio(apic, off, 4u, write, value, now, effect)) {
            return false;
        }
        return true;
    }

}  // namespace

extern "C" bool syle_lapic_register_mmio(struct guest_apic *apic, uint32_t off, bool write, uint32_t *value,
                                         uint64_t now, struct guest_apic_effect *effect) {
    return lapic_register_mmio(apic, off, write, value, now, effect);
}

// Firmware timer handoff.
extern "C" {
    #include "../../../hv/lapic_timer.h"
}
#include "lapic_handoff.h"

bool firmware_lapic_prepare_handoff(struct guest_apic *target, const struct guest_apic *source,
                                    const struct ftis_session *session, uint64_t clock_origin, bool delivery_inflight) {
    if (!target || !source || target == source || !session || delivery_inflight || !session->ready || session->failed ||
        session->busy || session->active_attempt || session->event.phase != LEI_IDLE || session->event.armed)
        return false;
    const struct fti_owner *owner = &session->owner;
    if (!owner->ready || owner->terminal || !owner->masked || owner->pending || owner->in_service || owner->reserved ||
        owner->origin != clock_origin || owner->deadline_bus > UINT64_MAX / LAPIC_TIMER_BASE_TICKS)
        return false;

    struct guest_apic next = *source;
    lapic_timer_init_guest(&next.timer, 0);
    next.timer.lvt = (3u << 16) | FTI_VECTOR;
    next.timer.divide = 0xb;
    next.timer.initial = FTI_PERIOD_BUS;
    next.timer.period = FTI_PERIOD_BUS * LAPIC_TIMER_BASE_TICKS;
    next.timer.deadline = owner->deadline_bus * LAPIC_TIMER_BASE_TICKS;
    next.timer.armed = true;
    *target = next;
    return true;
}

// Nested LAPIC event transfer.
#include "../../hv/abi/hw_field.h"
extern "C" {
    #include "lapic_transfer.h"
}

bool nested_lapic_transfer(struct guest_apic *apic, uint64_t event,
    void *context, bool (*write)(void *, uint32_t, uint64_t)) {
    if (!apic || !write) return false;
    struct guest_apic next = *apic;
    if (event == UINT32_C(0x80000202)) {
        if (!next.nmi_pending) return false;
        next.nmi_pending = false;
    } else {
        unsigned vector = event & 255;
        if (event != (UINT64_C(0x80000000) | vector) || vector < 32 ||
            !guest_apic_accept(&next, (uint8_t)vector)) return false;
    }
    if (!write(context, syle_hw_field_id(SYLE_HW_ENTRY_INTR_INFO), event)) return false;
    *apic = next;
    return true;
}
