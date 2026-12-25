/*
 * Compile-time check that the structs upstream marks PACKED keep their
 * on-disk sizes under MSVC, where msvc_compat.h drops the attribute.
 * The sizes are the ones upstream records beside each declaration.
 */

#include "intern.h"
#include "defs.h"
#include "menu.h"

static_assert(sizeof(Point8_t) == 2, "Point8_t");
static_assert(sizeof(LvlAnimSeqHeader) == 20, "LvlAnimSeqHeader");
static_assert(sizeof(LvlAnimSeqFrameHeader) == 8, "LvlAnimSeqFrameHeader");
static_assert(sizeof(LvlAnimHeader) == 8, "LvlAnimHeader");
static_assert(sizeof(LvlSprMoveData) == 8, "LvlSprMoveData");
static_assert(sizeof(LvlSprHotspotData) == 16, "LvlSprHotspotData");
static_assert(sizeof(DatSpritesGroup) == 16, "DatSpritesGroup");
static_assert(sizeof(DatBitmap) == 8, "DatBitmap");
static_assert(sizeof(DatBitmapsGroup) == 12, "DatBitmapsGroup");
