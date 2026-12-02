#ifndef SYLE_FIRMWARE_ROM_OBSERVATION_H
#define SYLE_FIRMWARE_ROM_OBSERVATION_H
#include "../firmware_vars_rom.h"
#include "../firmware_code_rom.h"
#include "../firmware_vars_dirty_transaction.h"
/* Legacy pinned-firmware observation, not a flash device implementation.
 * Address/stage and the one-shot dirty transaction belong to this VM's ROM.
 * Keep stable while callbacks/plans borrow it; no rearm while memory is owned. */
struct firmware_rom_observation {
 struct fvr_state vars;
 struct fcode_state code;
 struct fvdt_state vars_dirty;
};
#endif
