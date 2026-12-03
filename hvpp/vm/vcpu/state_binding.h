#pragma once
#include <stdbool.h>
struct lvs_state;
struct lvn_context;
struct fbd_bank;
struct vcpu_gp_event;
struct vcpu_debug_pf;
struct vcpu_event_commit;
/* Resident state owned by the same VM CPU as the software save area. No state
 * is copied: changes made by exit handlers are observed at the next entry. */
struct cpu_state_binding {
 struct lvn_context *native;
 struct fbd_bank *debug;
 struct vcpu_gp_event *gp;
 struct vcpu_debug_pf *debug_pf;
 struct vcpu_event_commit *event;
};
#ifdef __cplusplus
extern "C" {
#endif
bool cpu_local_events_valid(const struct vcpu_gp_event*,const struct vcpu_debug_pf*,const struct vcpu_event_commit*);
/* Bind after vCPU construction, before first entry. Identity cannot be changed
 * during the vCPU lifetime. All referenced records survive until CPU close. */
bool syle_vcpu_bind_state(struct lvs_state*,const struct cpu_state_binding*);
#ifdef __cplusplus
}
#endif
