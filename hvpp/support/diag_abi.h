#ifndef SYLE_SUPPORT_DIAG_ABI_H
#define SYLE_SUPPORT_DIAG_ABI_H
#include "diag_types.h"
#ifdef __cplusplus
extern "C" {
#endif
void syle_diag_bind(struct syle_diag_sink,bool);
void syle_diag_set_perf(struct syle_diag_perf_ops,bool);
void syle_diag_reset(void);
bool syle_diag_start(void);
bool syle_diag_defer(void);
bool syle_diag_ok(void);
void syle_diag_finish(void);
void syle_diag_dump_fail(void);
void syle_diag_direct(void);
void syle_diag_retire(void);
void syle_diag_set_quiet(bool);
bool syle_diag_quiet(void);
void syle_diag_text(const char *);
void syle_diag_hex(uint64_t);
struct syle_diag_receipt syle_diag_receipt_get(void);
void syle_diag_console(uint8_t,void (*)(uint8_t));
const uint8_t *syle_diag_console_data(void);
unsigned syle_diag_console_count(void);
void syle_diag_first_exit(bool *,const char *,uint64_t);
void syle_diag_bsp_first(enum syle_diag_first,uint64_t);
void syle_diag_stage(const char *);
void syle_diag_irq(enum syle_diag_irq_kind,const char *,unsigned,unsigned,uint64_t,unsigned);
void syle_diag_branch(const char *);
void syle_diag_nested_run(void);
void syle_diag_perf_begin(void);
bool syle_diag_poll(const struct syle_diag_poll_view *,syle_diag_watch_snapshot);
#ifdef __cplusplus
}
#endif
#endif
