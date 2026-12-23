#ifndef RV_VRAM_H
#define RV_VRAM_H

#include "common/rv_types.h"
#include "formats/rv_formats.h"

#define RV_MAX_TPAGES    24
#define RV_TPAGE_CAR_AI0 12
#define RV_TPAGE_CAR_AI1 13
#define RV_TPAGE_CAR     14
#define RV_TPAGE_SKY_FT  16
#define RV_TPAGE_SKY_BK 17
#define RV_TPAGE_SKY_LT 18
#define RV_TPAGE_SKY_RT 19
#define RV_TPAGE_SKY_TP 20
#define RV_TPAGE_SKY_BT 21

void   rv_vram_init(void);
void   rv_vram_reset(void);

/* Upload a parsed .r2t (PSMT8) or RGBA32 texture into a slot [0..RV_MAX_TPAGES-1]. */
bool   rv_vram_upload_slot(int slot, const rv_tex_t *tex);
bool   rv_vram_slot_valid(int slot);

/* Telemetry for debug overlay */
uint32_t rv_vram_used_bytes(void);
uint32_t rv_vram_tex_bytes(void);
uint32_t rv_vram_total_bytes(void);

#ifdef _EE
#include <gsKit.h>
GSTEXTURE *rv_vram_get_gs_tex(int slot);
#endif

#endif /* RV_VRAM_H */
