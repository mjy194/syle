#ifndef SYLE_KRNL_ATA_IDENTIFY_H
#define SYLE_KRNL_ATA_IDENTIFY_H
#include <stdbool.h>
#include <stdint.h>

/* ATA IDENTIFY DEVICE, word 106: a valid size word with the long
 * logical-sector bit clear denotes 256 words. The older published ATA5
 * format has fixed 256-word sectors without the newer size extension. */
static inline bool ata_identify_logical_512(const uint16_t id[256]) {
    const uint16_t sizing = id[106];
    if ((sizing & 0xc000u) == 0x4000u)
        return (sizing & 0x1000u) == 0;
    return sizing == 0u && id[81] == 0x0016u && (id[80] & (1u<<5)) &&
           !(id[80] & 0xff00u) && !id[117] && !id[118];
}
#endif
