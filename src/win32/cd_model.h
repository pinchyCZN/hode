/*
 * A CD drive's speed on the PC: a FileSystem over another whose
 * background reads (FileSystem::prefetch() and readable()) come no
 * faster than a drive's, kbs KB/s after a seek of seekMs (cd_model.cpp,
 * docs/menu.txt 5), once cdModel_setSpeed() sets them: hode.ini [cd]
 * for hode_pc, --cd for hode_mon.
 */

#ifndef CD_MODEL_H__
#define CD_MODEL_H__

#include "fs.h"

FileSystem *cdModel_create(FileSystem *inner);
/* kbs 0: no model, the default */
void cdModel_setSpeed(uint32_t kbs, uint32_t seekMs);

#endif /* CD_MODEL_H__ */
