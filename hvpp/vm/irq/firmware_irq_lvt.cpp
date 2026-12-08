#include "../../../hv/firmware_irq_lvt.h"
#include "../../../hv/guest_mmio_mov.h"

namespace {

fat_result fail(ftis_session *session) noexcept {
    session->failed = true;
    session->busy = false;
    fti_quarantine(&session->owner);
    return FAT_FATAL;
}

}  // namespace

fat_result firmware_irq_lvt_write(bool allow_mask, fag_state *device, ftis_session *session, uint64_t registers[15],
                                  const fmm_memory *memory, const fat_exit *exit, bool exclusive, void *context,
                                  lei_write write) {
    if (!exclusive)
        return FAT_REJECTED;
    if (session && session->busy)
        return fail(session);
    bool ready = false;
    if (!registers || !memory || !exit || !write || !fiap_select(device, session, &ready) || exit->ds_base ||
        exit->es_base || exit->ss_base || exit->vectoring || exit->entry_event || exit->blocking ||
        exit->pending_debug || exit->dr7 != 0x400 || !(exit->rflags & 2u) || (exit->rflags & ~UINT64_C(0x250ed7)) ||
        exit->physical != 0xfee00320)
        return FAT_REJECTED;

    static constexpr unsigned register_map[16] = {0, 2, 3, 1, 15, 6, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14};
    uint64_t decoded_registers[16]{};
    for (unsigned i = 0; i < 16; ++i)
        decoded_registers[i] = i == 4 ? exit->rsp : registers[register_map[i]];
    uint8_t bytes[15]{};
    const size_t count = fmm_fetch(memory, exit->rip, bytes);
    guest_mmio_mov plan{};
    if (!count || !guest_mmio_mov_decode(bytes, count, exit->rip, decoded_registers, &plan) || !plan.write ||
        plan.width != 4 || (plan.store_value != 0x20020 && !(allow_mask && plan.store_value == 0x30020)) ||
        !fmm_validate(memory, plan.linear, 4, true, exit->reason, exit->qualification, exit->linear, exit->physical,
                      exit->vectoring, 0xfee00320, 4))
        return FAT_REJECTED;

    session->busy = true;
    if (exit->rflags & 0x10000u) {
        if (!write(context, 0x6820, exit->rflags & ~UINT64_C(0x10000)) || session->failed || !session->busy)
            return fail(session);
    }
    if (!write(context, 0x681e, plan.next_rip) || session->failed || !session->busy)
        return fail(session);
    session->busy = false;
    if (allow_mask && !fti_mask(&session->owner, (plan.store_value & 0x10000u) != 0))
        return fail(session);
    return FAT_COMMITTED;
}
