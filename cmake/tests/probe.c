#include <stddef.h>
#include "probe.h"

#ifndef SYLE_KERNEL
#error C compilation must receive the machine definitions
#endif
#if __STDC_HOSTED__
#error C compilation must be freestanding
#endif
_Static_assert(sizeof(wchar_t) == 2, "C and EFI wide-character ABI must agree");

volatile unsigned probe_calls;

int c_probe(const struct probe_record *record)
{
    probe_calls = probe_calls + 1;
    return record->_wide == L'A' && record->_value == UINT64_C(0x123456789abcdef0)
        && record->_count == 1;
}
