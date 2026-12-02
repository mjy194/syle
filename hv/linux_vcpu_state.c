#include "cpu/abi.h"

const uint32_t lvs_msr_ids[LVS_MSR_COUNT] = {
    0xc0000081u, 0xc0000082u, 0xc0000083u,
    0xc0000084u, 0xc0000102u, 0xc0000103u
};

/* Compatibility ABI for existing native, Windows and Nested callers. There is
 * one state machine, in cpu/hvcpu.cpp; the C bank/assembly layout is unchanged. */
bool lvs_init(struct lvs_state *state) { return syle_hvcpu_init(state); }
enum lvs_result lvs_run(struct lvs_state *state, const struct lvs_ops *ops) {
    return syle_hvcpu_run(state, ops);
}
bool lvs_restore_host(struct lvs_state *state, const struct lvs_ops *ops) {
    return syle_hvcpu_restore_host(state, ops);
}
