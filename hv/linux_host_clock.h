#ifndef SYLE_LINUX_HOST_CLOCK_H
#define SYLE_LINUX_HOST_CLOCK_H
#include <stdbool.h>
#include <stdint.h>
#include "../hvpp/hv/abi/clock_source.h"
bool lhc_init(struct lhc_clock*,const struct lhc_source*,struct lhc_sample,uint64_t max_gap);
bool lhc_start(struct lhc_clock*,struct lhc_sample);
bool lhc_advance(struct lhc_clock*,struct lhc_sample);
bool lhc_stop(struct lhc_clock*,struct lhc_sample);
#endif
