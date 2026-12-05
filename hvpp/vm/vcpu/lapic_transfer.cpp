#include "../../hv/hw_field.h"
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
