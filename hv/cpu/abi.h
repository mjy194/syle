#ifndef SYLE_HV_CPU_ABI_H
#define SYLE_HV_CPU_ABI_H
#include "../linux_vcpu_state.h"

#ifdef __cplusplus
extern "C" {
#endif
/* Internal C-to-C++ boundary. The public lvs_* ABI remains in its C adapter. */
bool syle_hvcpu_init(struct lvs_state *);
enum lvs_result syle_hvcpu_run(struct lvs_state *, const struct lvs_ops *);
bool syle_hvcpu_restore_host(struct lvs_state *, const struct lvs_ops *);
#ifdef __cplusplus
}
#endif
#endif
