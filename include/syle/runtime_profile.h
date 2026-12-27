#ifndef SYLE_RUNTIME_PROFILE_H
#define SYLE_RUNTIME_PROFILE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One ABI for EFI, the kernel and management. hosts=0 selects discovery. */
struct syle_runtime_profile {
    uint32_t slots;
    uint32_t widths[3];
    uint32_t hosts;
    uint32_t menu; /* 0 fixed single, 1 interactive single, 2 pair, 3 pool */
};

static inline bool syle_runtime_profile_valid(const struct syle_runtime_profile *p) {
    if (!p || !p->slots || p->slots > 3 || p->hosts > 128) return false;
    for (unsigned i = 0; i < 3; ++i)
        if ((i < p->slots) != (p->widths[i] != 0)) return false;
    switch (p->menu) {
    case 0:
    case 1:
        return p->slots == 1 && p->widths[0] <= 128;
    case 2:
        return p->slots == 2 && p->hosts <= 2 && p->widths[0] == 1 && p->widths[1] == 1;
    case 3:
        if (p->slots < 2 || p->hosts > 4) return false;
        for (unsigned i = 0; i < p->slots; ++i)
            if (p->widths[i] > (p->hosts ? p->hosts : 4)) return false;
        return true;
    default:
        return false;
    }
}

/* A valid record must also fit the capabilities of this image. */
static inline bool syle_runtime_profile_admitted(const struct syle_runtime_profile *p) {
    if (!syle_runtime_profile_valid(p)) return false;
#ifdef SYLE_DOMAIN_PROBE
    return p->menu == 0 && p->hosts == 2 && p->widths[0] == 1;
#else
    return true;
#endif
}

/* CREATE uses zero for the configured default. Return zero on rejection. */
static inline unsigned syle_runtime_width(const struct syle_runtime_profile *p, unsigned index,
                                          unsigned requested, unsigned online) {
    if (!syle_runtime_profile_admitted(p) || index >= p->slots || !online) return 0;
    const unsigned width = requested ? requested : p->widths[index];
    if (width > 128 || (p->slots > 1 && width > online)) return 0;
#ifdef SYLE_DOMAIN_PROBE
    if (online != 2 || width != 1) return 0;
#endif
    return width;
}

/* ESP syle/runtime.cfg: menu hosts A B C, optional LF or CRLF. Reject
 * truncated records, embedded NULs and trailing data before publication. */
static inline bool syle_runtime_profile_parse(const char *data, size_t size,
                                              struct syle_runtime_profile *out) {
    if (!data || !out) return false;
    uint32_t values[5];
    size_t pos = 0;
    for (unsigned i = 0; i < 5; ++i) {
        if (i && (pos == size || data[pos++] != ' ')) return false;
        size_t start = pos;
        uint32_t n = 0;
        while (pos < size && data[pos] >= '0' && data[pos] <= '9') {
            if (pos - start >= 3) return false;
            n = n * 10 + (uint32_t)(data[pos++] - '0');
        }
        if (start == pos) return false;
        values[i] = n;
    }
    if (size - pos == 2 && data[pos] == '\r') ++pos;
    if (pos < size && data[pos++] != '\n') return false;
    if (pos != size) return false;
    const struct syle_runtime_profile p = {
        values[4] ? 3u : values[3] ? 2u : 1u, {values[2], values[3], values[4]}, values[1], values[0]
    };
    if (!syle_runtime_profile_admitted(&p)) return false;
    *out = p;
    return true;
}
#endif
