#ifndef SYLE_VM_INSTRUCTION_FETCH_H
#define SYLE_VM_INSTRUCTION_FETCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

    struct firmware_memory;
    struct fmm_memory;

    /* Capture all paging/segment state before passing the borrowed memory to fetch. */
    struct syle_instruction_fetch_ops {
            bool (*read)(uint32_t, uint64_t *);
            size_t (*fetch)(const struct fmm_memory *, uint64_t, uint8_t[15]);
            void (*trace)(const char *);
    };

    size_t syle_instruction_fetch(struct firmware_memory *, uint64_t, uint8_t[15],
                                  const struct syle_instruction_fetch_ops *);
#ifdef __cplusplus
}
#endif

#endif
