#include "fw_devs.hpp"
#include "../../../hv/firmware_cpuhp_absent.h"
#include "../../../hv/firmware_port92.h"
#include "../../../hv/firmware_tpm_absent.h"
#include "../../../hv/firmware_platform_id.h"
#include "../../../hv/firmware_pmtimer.h"
#include "retiring_io.h"
#include "../../../hv/core/firmware_vm_backing.h"
#include "platform_chipset.hpp"

namespace syle::vm_devices {

    bool platform_chipset::bind(const irq_sink &sink, void *clock_ctx,
                                uint32_t (*read_pm_ticks)(void *) noexcept) noexcept {
        if (_tx.is_busy() || _tx.is_failed())
            return false;
        _sink = sink;
        _clock_ctx = clock_ctx;
        _read_pm_ticks = read_pm_ticks;
        _bound = true;
        return true;
    }

    void platform_chipset::reset() noexcept {
        if (_tx.is_busy()) {
            _tx.latch_failed();
            return;
        }
        _cmos_index = 0;
        for (uint8_t &r : _cmos_regs)
            r = 0;
        _port92 = 0x02u;
        _pci_addr = 0;
        _tx.reset();
    }

    bool platform_chipset::handles_pio(uint16_t port) const noexcept {
        return port == kPortCmosIndex || port == kPortCmosData || port == kPort92 || port == kPortPmTimer ||
               port == kPortResetCtrl || (port >= kPortPciAddr && port <= kPortPciData + 3u);
    }

    bool platform_chipset::pio_read(uint32_t owner_cpu, uint16_t port, uint8_t width, uint32_t &out) noexcept {
        if (!_bound || _tx.is_failed() || (width != 1u && width != 2u && width != 4u))
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;

        switch (port) {
            case kPort92:
                if (width != 1u) return false;
                out = _port92;
                guard.commit();
                return true;
            case kPortCmosIndex:
                if (width != 1u) return false;
                out = _cmos_index;
                guard.commit();
                return true;
            case kPortCmosData:
                if (width != 1u) return false;
                out = _cmos_regs[_cmos_index & 0x7fu];
                guard.commit();
                return true;
            case kPortPmTimer:
                if (width != 4u) return false;
                out = _read_pm_ticks ? (_read_pm_ticks(_clock_ctx) & 0x00ffffffu) : 0u;
                guard.commit();
                return true;
            case kPortPciAddr:
                if (width != 4u) return false;
                out = _pci_addr;
                guard.commit();
                return true;
            case kPortResetCtrl:
                if (width != 1u) return false;
                out = 0u;
                guard.commit();
                return true;
            default:
                if (port >= kPortPciData && port <= kPortPciData + 3u) {
                    const bool enabled = (_pci_addr & 0x80000000u) != 0u;
                    const uint32_t bdf = (_pci_addr >> 8) & 0xffffu;
                    const uint32_t reg = (_pci_addr & 0xfcu) + static_cast<uint32_t>(port - kPortPciData);
                    uint32_t val = 0xffffffffu;
                    if (enabled && bdf == 0u) {
                        if ((reg & ~3u) == 0u) val = 0x12378086u;
                        else if ((reg & ~3u) == 0x08u) val = 0x06000002u;
                        else val = 0u;
                        val >>= (reg & 3u) * 8u;
                    }
                    const uint32_t mask = (width == 4u) ? 0xffffffffu : ((1u << (width * 8u)) - 1u);
                    out = val & mask;
                    guard.commit();
                    return true;
                }
                return false;
        }
    }

    bool platform_chipset::pio_write(uint32_t owner_cpu, uint16_t port, uint8_t width, uint32_t value) noexcept {
        if (!_bound || _tx.is_failed() || (width != 1u && width != 2u && width != 4u))
            return false;
        detail::atomic_tx_guard guard(_tx, owner_cpu);
        if (!guard.admitted())
            return false;

        switch (port) {
            case kPort92:
                if (width != 1u) return false;
                _port92 = static_cast<uint8_t>(value & 0x02u);
                if ((value & 0x01u) && _sink.request_reset)
                    _sink.request_reset(_sink.ctx);
                guard.commit();
                return true;
            case kPortResetCtrl:
                if (width != 1u) return false;
                if ((value & 0x04u) && _sink.request_reset)
                    _sink.request_reset(_sink.ctx);
                guard.commit();
                return true;
            case kPortCmosIndex:
                if (width != 1u) return false;
                _cmos_index = static_cast<uint8_t>(value & 0x7fu);
                guard.commit();
                return true;
            case kPortCmosData:
                if (width != 1u) return false;
                _cmos_regs[_cmos_index & 0x7fu] = static_cast<uint8_t>(value & 0xffu);
                guard.commit();
                return true;
            case kPortPciAddr:
                if (width != 4u) return false;
                _pci_addr = value & 0x80fffffcu;
                guard.commit();
                return true;
            default:
                if (port >= kPortPciData && port <= kPortPciData + 3u) {
                    guard.commit();
                    return true;
                }
                return false;
        }
    }

}  // namespace syle::vm_devices

// --- Folded from firmware_cpuhp_absent.cpp ---
bool fcha_io(uint16_t port, unsigned width, bool input, uint64_t *rax) {
    return rax && syle::vm_devices::fw_cpuhp_absent_io(port, width, input, *rax);
}

// --- Folded from firmware_port92.cpp ---
bool fp92_io(uint16_t port, unsigned width, bool input, uint64_t *rax) {
    return rax && syle::vm_devices::fw_port92_io(port, width, input, *rax);
}

// --- Folded from firmware_tpm_absent.cpp ---
bool fta_mmio(uint64_t gpa, unsigned width, bool write, uint64_t *value) {
    return value && syle::vm_devices::fw_tpm_absent_mmio(gpa, width, write, *value);
}

// --- Folded from firmware_platform_id.cpp ---
namespace {

constexpr bool canonical(uint64_t v) noexcept {
    return (v >> 47) == 0 || (v >> 47) == 0x1ffffu;
}

}  // namespace

bool fpid_read(uint32_t signature, uint32_t msr, uint64_t *value) {
    return value && syle::vm_devices::fw_platform_id_read(signature, msr, *value);
}

bool fpid_apply(fpid_state *s, uint32_t signature, bool intel_vendor, uint64_t g[15], uint64_t rip, unsigned length,
                unsigned cpl, uint32_t reason, const uint8_t *instruction, size_t available, bool exclusive, void *ctx,
                bool (*write)(void *, uint32_t, uint64_t)) {
    if (!exclusive || !s || s->failed)
        return false;
    uint64_t value = 0;
    if (!g || !intel_vendor || !write || !instruction || available < 2 || length != 2 || cpl || reason != 31 ||
        instruction[0] != 0x0f || instruction[1] != 0x32 || !canonical(rip) || rip > UINT64_MAX - 2 ||
        !canonical(rip + 2) || !fpid_read(signature, static_cast<uint32_t>(g[2]), &value) || !write(ctx, 0x681e, rip + 2)) {
        s->failed = true;
        return false;
    }
    g[0] = static_cast<uint32_t>(value);
    g[3] = static_cast<uint32_t>(value >> 32);
    return true;
}

// --- Folded from firmware_pmtimer.cpp ---
bool fpm_init_features(fpm_state *s, uint64_t e, uint64_t r, uint64_t gap, const fpm_features *f) {
    if (!s || s->ready || s->failed || !e || !gap || !f || f->s5_type > 7 ||
        ((f->timer_irq || f->s5) && !f->sci_control))
        return false;
    *s = fpm_state{};
    s->origin = r;
    s->last = r;
    s->epoch = e;
    s->max_gap = gap;
    s->pmba = 1;
    s->ready = true;
    s->features = *f;
    return true;
}

bool fpm_init(fpm_state *s, uint64_t e, uint64_t r, uint64_t gap) {
    const fpm_features features{};
    return fpm_init_features(s, e, r, gap, &features);
}

bool fpm_sample(fpm_state *s, uint64_t e, uint64_t r) {
    if (!s || !s->ready || s->failed)
        return false;
    if (e != s->epoch || r < s->last || r < s->origin || r - s->last > s->max_gap) {
        s->failed = true;
        return false;
    }
    const uint64_t elapsed = r - s->origin;
    /* Since 3579545<10000000, full result <= elapsed and cannot overflow. */
    const uint64_t ticks = (elapsed / 10000000) * UINT64_C(3579545) +
                           (elapsed % 10000000) * UINT64_C(3579545) / 10000000;
    if ((ticks >> 23) != (s->ticks >> 23))
        s->timer_status = true;
    s->ticks = ticks;
    s->last = r;
    return true;
}

bool fpm_config(fpm_state *s, unsigned off, unsigned width, bool write, uint32_t *v) {
    if (!s || !s->ready || s->failed || !v)
        return false;
    if (off == 0x40 && width == 4) {
        if (write) {
            if (*v != 1 && *v != 0xb001)
                return false;
            if (s->enable && *v != s->pmba)
                return false;
            s->pmba = *v;
        } else {
            *v = s->pmba;
        }
        return true;
    }
    if (off == 0x80 && width == 1) {
        if (write) {
            if (*v > 1 || (*v && s->pmba != 0xb001))
                return false;
            s->enable = static_cast<uint8_t>(*v);
        } else {
            *v = s->enable;
        }
        return true;
    }
    return false;
}

bool fpm_io(fpm_state *s, uint64_t e, uint64_t r, unsigned port, unsigned width, bool input, uint32_t *v) {
    if (!s || !s->ready || s->failed || !v || !s->enable || s->pmba != 0xb001)
        return false;
    if (s->features.timer_irq && port >= 0xb000 && port < 0xb004) {
        if ((width != 1 && width != 2) || (width == 2 && (port & 1u)) || !fpm_sample(s, e, r))
            return false;
        const bool status = port < 0xb002;
        if (input) {
            *v = (port & 1u) ? 0u : (status ? s->timer_status : s->timer_irq_enabled);
        } else if (!(port & 1u)) {
            if (status) {
                if (*v & 1u)
                    s->timer_status = false;
            } else {
                s->timer_irq_enabled = (*v & 1u) != 0;
            }
        }
        return true;
    }
    if (s->features.sci_control && port == 0xb004) {
        if (width != 2)
            return false;
        if (!input && s->features.s5 && (*v & 0x2000u) && ((*v >> 10) & 7u) == s->features.s5_type &&
            !(*v & ~0x3c01u)) {
            if (!fpm_sample(s, e, r))
                return false;
            s->sci_enabled = (*v & 1u) != 0;
            s->poweroff = true;
            return true;
        }
        if (!input && *v > 1)
            return false;
        if (!fpm_sample(s, e, r))
            return false;
        if (input)
            *v = s->sci_enabled ? 1u : 0u;
        else
            s->sci_enabled = *v != 0;
        return true;
    }
    if (port != 0xb008 || width != 4 || !input)
        return false;
    if (!fpm_sample(s, e, r))
        return false;
    *v = static_cast<uint32_t>(s->ticks) & 0xffffffu;
    return true;
}

// --- Folded from retiring_io.cpp ---
extern "C" {
}
bool syle_retiring_io(struct firmware_vm *vm,uint64_t rip,uint64_t q,uint64_t len,bool *handled,const struct syle_retiring_io_ops *ops){
 *handled=true;
 if(!len||len>15||rip>UINT64_MAX-len)return false;
 unsigned port=(unsigned)((q>>16)&0xffff);
 if(port==0xcfb)return ops->probe(rip,q,(unsigned)len);
 if(port==0xcf9)return ops->reset(rip,q,(unsigned)len);
 if(port==0x64){
  /* Ordinary keyboard status/commands still belong to the PS/2 controller. */
  if(!ops->ps2||(!(q&8)&&(uint8_t)vm->bsp.native.gpr[0]==0xfe))
   return ops->reset(rip,q,(unsigned)len);
 }
 if(ops->port(vm,(uint16_t)port))return ops->disk(rip,q,(unsigned)len,false);
 if(vm->devices->state->disk_attached && port>=0xcfc&&port<=0xcff&&
    (vm->devices->state->pci.pci.address&0x80ffff00)==0x80001800)
  return ops->disk(rip,q,(unsigned)len,true);
 *handled=false;return false;
}
bool syle_ap_disk_config(struct firmware_vm *vm,uint64_t *g,uint64_t ip,uint64_t q,unsigned len,
                          bool (*disk)(struct firmware_vm *,uint64_t *,uint64_t,uint64_t,unsigned,bool),
                          bool (*pm)(void *,const void *),const void *request){
 if(vm->devices->state->disk_attached)return disk(vm,g,ip,q,len,true);
 return pm(vm,request);
}
