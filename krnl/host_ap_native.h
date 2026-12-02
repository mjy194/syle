#ifndef SYLE_HOST_AP_NATIVE_H
#define SYLE_HOST_AP_NATIVE_H
/* AP-only, IF=0, after exception tables are installed. */
void host_ap_prepare_local_cpu(void);
__attribute__((noreturn)) void host_ap_halt(void);
#endif
