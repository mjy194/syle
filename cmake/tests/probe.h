#ifndef SYLE_CXX_BUILD_PROBE_H
#define SYLE_CXX_BUILD_PROBE_H

#include <stddef.h>
#include <stdint.h>

struct probe_record {
    wchar_t _wide;
    uint64_t _value;
    unsigned _count;
};

#ifdef __cplusplus
extern "C" {
#endif
int c_probe(const struct probe_record *record);
int cxx_probe(void);
extern volatile unsigned probe_calls;
#ifdef __cplusplus
}
#endif

#endif
