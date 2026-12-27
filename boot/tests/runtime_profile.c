#include <assert.h>
#include <string.h>
#include "../../include/syle/runtime_profile.h"

int main(void) {
    struct syle_runtime_profile p = {1, {1, 0, 0}, 2, 0};
    const char fixed[] = "0 2 1 0 0\r\n";
    assert(syle_runtime_profile_parse(fixed, sizeof(fixed) - 1, &p));
    assert(!syle_runtime_profile_admitted(NULL));
    assert(!syle_runtime_width(NULL, 0, 1, 2));
    assert(!syle_runtime_width(&p, 0, 1, 0));
    assert(!syle_runtime_width(&p, 1, 1, 2));
    assert(!syle_runtime_width(&p, UINT32_MAX, 0, 2));
    assert(!syle_runtime_width(&p, 0, 129, 2));
    assert(syle_runtime_width(&p, 0, 0, 2) == 1);
    assert(syle_runtime_width(&p, 0, 1, 2) == 1);
    const char *other[] = {"0 0 1 0 0", "0 1 1 0 0", "0 3 1 0 0", "0 2 2 0 0",
                           "1 2 1 0 0", "2 2 1 1 0", "3 2 1 1 0", "3 2 1 1 1"};
    for (unsigned i = 0; i < sizeof(other) / sizeof(*other); ++i) {
        struct syle_runtime_profile out = p;
        const bool accepted = syle_runtime_profile_parse(other[i], strlen(other[i]), &out);
#ifdef SYLE_DOMAIN_PROBE
        assert(!accepted && !memcmp(&out, &p, sizeof(p)));
#else
        assert(accepted && syle_runtime_profile_admitted(&out));
#endif
    }
    struct syle_runtime_profile pool = {2, {1, 2, 0}, 2, 3};
    assert(syle_runtime_profile_valid(&pool));
    assert(!syle_runtime_width(&pool, 1, 0, 1));
    assert(!syle_runtime_width(&pool, 1, 3, 2));
#ifdef SYLE_DOMAIN_PROBE
    assert(!syle_runtime_profile_admitted(&pool));
    assert(!syle_runtime_width(&pool, 0, 1, 2));
    assert(!syle_runtime_width(&p, 0, 0, 1));
    assert(!syle_runtime_width(&p, 0, 1, 3));
    assert(!syle_runtime_width(&p, 0, 2, 2));
#else
    assert(syle_runtime_width(&pool, 1, 0, 2) == 2);
    assert(syle_runtime_width(&pool, 1, 1, 1) == 1);
    assert(syle_runtime_width(&p, 0, 128, 1) == 128);
#endif
    p.widths[1] = 1;
    assert(!syle_runtime_profile_admitted(&p));
    assert(!syle_runtime_width(&p, 0, 1, 2));
    return 0;
}
