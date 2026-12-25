#include "../../include/krnl/cpu.hpp"
#ifdef SYLE_HOST_SMP
#include "ap_native.hpp"
#include "smp_cpu.h"
#endif
namespace krnl::cpu {
#ifdef SYLE_HOST_SMP
    namespace {
        struct ap_state {
                uint32_t apic_id{};
                uint64_t trampoline{};
                alignas(16) uint8_t stack[32768]{};
                smp_cpu_fault fault{};
                uint32_t online{};
                bool attempted{};
                void (*entry)(void *){};
                void *context{};
                apic local{};
        };

        constinit ap_state g_aps[HOST_AP_LIMIT]{};
        bool g_aps_claimed{};
        unsigned prepared_count{};

        // The loader reserves one writable WB EfiLoaderData page for the SIPI image.
        bool owns_trampoline(const syle_boot_info &boot) noexcept {
            const auto low = boot.ap_trampoline.base;
            const auto stride = boot.descriptor_size;
            if (!low || low >= 0x100000 || (low & 4095u) || boot.ap_trampoline.size != 4096 || !boot.memory_map ||
                stride < 40 || boot.memory_map_bytes % stride || boot.memory_map_bytes > UINT64_MAX - boot.memory_map ||
                boot.map_buffer.base != boot.memory_map || boot.memory_map_bytes > boot.map_buffer.size)
                return false;
            for (uint64_t off = 0; off < boot.memory_map_bytes; off += stride) {
                const auto d = page::ref().view(krnl::mem::hpa{boot.memory_map + off});
                if (!d)
                    return false;
                uint32_t type;
                uint64_t base, pages, attr;
                __builtin_memcpy(&type, d.get(), 4);
                __builtin_memcpy(&base, d.get() + 8, 8);
                __builtin_memcpy(&pages, d.get() + 24, 8);
                __builtin_memcpy(&attr, d.get() + 32, 8);
                if (type == 2 && (attr & 8) && !(attr & 0x23000) && !(base & 4095u) && base <= low &&
                    pages <= (UINT64_MAX - base) / 4096 && (low - base) / 4096 < pages)
                    return true;
            }
            return false;
        }

        [[noreturn]] void ap_entry(void *raw) noexcept {
            auto &state = *static_cast<ap_state *>(raw);
            const unsigned slot = static_cast<unsigned>(&state - g_aps);
            smp_cpu_init_at(slot, &state.fault);
            native::prepare_local_cpu();
            if (!ref().apic_init_local(state.local) || ref().apic_id(state.local) != state.apic_id)
                native::halt_cpu();
            state.entry(state.context);
            __atomic_store_n(&state.online, 0u, __ATOMIC_RELEASE);
            native::halt_cpu();
        }

        ap_state *state_for(ap_ref ref_value) noexcept {
            return ref_value.slot < prepared_count ? &g_aps[ref_value.slot] : nullptr;
        }

    }  // namespace

    apic native::local_apic(ap_ref handle) noexcept {
        const auto *state = state_for(handle);
        return state ? state->local : apic{};
    }

    void native::mark_offline(ap_ref handle) noexcept {
        if (auto *state = state_for(handle))
            __atomic_store_n(&state->online, 0u, __ATOMIC_RELEASE);
    }
#endif
    bool svc::prepare_aps(const syle_boot_info &boot, const topology &top, void (*entry)(void *), void *const *contexts,
                          unsigned count, ap_ref *out) const noexcept {
#ifdef SYLE_HOST_SMP
        if (g_aps_claimed || !entry || !contexts || !out || !count || count > HOST_AP_LIMIT ||
            count >= top.enabled_count || page::ref().ap_start_attempted() || !owns_trampoline(boot))
            return false;
        for (unsigned i = 0; i < count; ++i) {
            if (top.ap_ids[i] == UINT32_MAX || top.ap_ids[i] == top.bsp_id || (!top.x2apic && top.ap_ids[i] >= 255u))
                return false;
            for (unsigned j = 0; j < i; ++j)
                if (top.ap_ids[j] == top.ap_ids[i])
                    return false;
        }
        const auto trampoline = page::ref().view(krnl::mem::hpa{boot.ap_trampoline.base});
        if (!trampoline || !page::ref().root() || !page::ref().is_wb(krnl::mem::hpa{boot.ap_trampoline.base}))
            return false;
        g_aps_claimed = true;
        smp_cpu_boot launch[HOST_AP_LIMIT]{};
        for (unsigned i = 0u; i < count; ++i) {
            auto &state = g_aps[i];
            state.apic_id = top.ap_ids[i];
            state.trampoline = boot.ap_trampoline.base;
            state.entry = entry;
            state.context = contexts[i];
            state.local.x2apic = top.x2apic;
            launch[i] = {state.apic_id, reinterpret_cast<uint64_t>(state.stack + sizeof state.stack), &state};
        }
        // prepare_smp seals every writable alias. Publish handles only after sealing succeeds.
        if (!smp_bootstrap_prepare_many(trampoline.get(), boot.ap_trampoline.base, page::ref().root(), ap_entry, launch,
                                        count) ||
            !page::ref().prepare_smp(krnl::mem::hpa{boot.ap_trampoline.base}, krnl::mem::hpa{top.lapic_base}))
            return false;
        prepared_count = count;
        for (unsigned i = 0; i < count; ++i)
            out[i] = ap_ref{static_cast<uint16_t>(i)};
        return true;
#else
        (void)boot;
        (void)top;
        (void)entry;
        (void)contexts;
        (void)count;
        (void)out;
        return false;
#endif
    }

    ap_start_result svc::start_ap(ap_ref ref_value, const apic &device) const noexcept {
#ifdef SYLE_HOST_SMP
        auto *state = state_for(ref_value);
        if (!state || state->attempted || !device || device.x2apic != state->local.x2apic)
            return ap_start_result::invalid;
        if (state->trampoline == 0u || (state->trampoline & 4095u) || state->trampoline >= 0x100000u ||
            (!device.x2apic && state->apic_id > 255u) || __atomic_load_n(&state->online, __ATOMIC_ACQUIRE) ||
            __atomic_load_n(&state->fault.valid, __ATOMIC_ACQUIRE))
            return ap_start_result::invalid;
        state->local = device;
        state->attempted = true;
        page::ref().note_ap_start();
        const uint32_t sipi = 0x600u | static_cast<uint32_t>(state->trampoline >> 12u);
        if (!apic_send(device, state->apic_id, 0xc500u) || !native::boot_delay(11932u) ||
            !apic_send(device, state->apic_id, 0x8500u) || !native::boot_delay(239u) ||
            !apic_send(device, state->apic_id, sipi) || !native::boot_delay(239u) ||
            !apic_send(device, state->apic_id, sipi))
            return ap_start_result::send_failed;
        unsigned attempt = 0u;
        while (!__atomic_load_n(&state->online, __ATOMIC_ACQUIRE)) {
            if (attempt++ == 2000u || __atomic_load_n(&state->fault.valid, __ATOMIC_ACQUIRE) ||
                !native::boot_delay(1193u))
                return ap_start_result::wait_failed;
        }
        return ap_start_result::started;
#else
        (void)ref_value;
        (void)device;
        return ap_start_result::invalid;
#endif
    }

    uint64_t svc::ap_stack_top(ap_ref ref_value) const noexcept {
#ifdef SYLE_HOST_SMP
        auto *state = state_for(ref_value);
        return state ? reinterpret_cast<uint64_t>(state->stack + sizeof state->stack) : 0u;
#else
        (void)ref_value;
        return 0u;
#endif
    }

    bool svc::ap_online(ap_ref ref_value) const noexcept {
#ifdef SYLE_HOST_SMP
        auto *state = state_for(ref_value);
        return state && __atomic_load_n(&state->online, __ATOMIC_ACQUIRE) != 0u &&
               !__atomic_load_n(&state->fault.valid, __ATOMIC_ACQUIRE);
#else
        (void)ref_value;
        return false;
#endif
    }

    bool svc::read_ap_fault(ap_ref ref_value, ap_fault &out) const noexcept {
#ifdef SYLE_HOST_SMP
        auto *state = state_for(ref_value);
        if (!state || !__atomic_load_n(&state->fault.valid, __ATOMIC_ACQUIRE))
            return false;
        out = {state->fault.vector, state->fault.error, state->fault.rip, state->fault.cr2};
        return true;
#else
        (void)ref_value;
        (void)out;
        return false;
#endif
    }

    void svc::publish_online(ap_ref ref_value) const noexcept {
#ifdef SYLE_HOST_SMP
        if (auto *state = state_for(ref_value))
            __atomic_store_n(&state->online, 1u, __ATOMIC_RELEASE);
#else
        (void)ref_value;
#endif
    }

    void svc::set_ipi_handler(void (*handler)(void *), void *context) const noexcept {
#ifdef SYLE_HOST_SMP
        smp_cpu_set_ipi(handler, context);
#else
        (void)handler;
        (void)context;
#endif
    }

}  // namespace krnl::cpu
