#include "render/rv_vram.h"
#include "platform/ps2/ps2_platform.h"

#include <kernel.h>
#include <gsKit.h>
#include <string.h>

#define GS_VRAM_TOTAL_BYTES (4u * 1024u * 1024u)

static GSTEXTURE g_tex_slots[RV_MAX_TPAGES];
static bool      g_slot_valid[RV_MAX_TPAGES];
static uint32_t  g_vram_base_ptr = 0;
static bool      g_vram_inited   = false;

void rv_vram_init(void) {
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;
    memset(g_tex_slots, 0, sizeof(g_tex_slots));
    memset(g_slot_valid, 0, sizeof(g_slot_valid));
    g_vram_base_ptr = gs->CurrentPointer;
    g_vram_inited   = true;
}

void rv_vram_reset(void) {
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs || !g_vram_inited) return;
    gsKit_vram_clear(gs);
    gs->CurrentPointer = g_vram_base_ptr;
    memset(g_tex_slots, 0, sizeof(g_tex_slots));
    memset(g_slot_valid, 0, sizeof(g_slot_valid));
}

bool rv_vram_upload_slot(int slot, const rv_tex_t *tex) {
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs || !g_vram_inited || !tex || !tex->pixels) return false;
    if (slot < 0 || slot >= RV_MAX_TPAGES) return false;

    GSTEXTURE *gt = &g_tex_slots[slot];
    memset(gt, 0, sizeof(*gt));
    gt->Width   = tex->width;
    gt->Height  = tex->height;
    gt->Filter  = GS_FILTER_LINEAR;
    gt->Delayed = 0;

    if (tex->is_indexed && tex->clut) {
        gt->PSM             = GS_PSM_T8;
        gt->ClutPSM         = GS_PSM_CT32;
        gt->ClutStorageMode = GS_CLUT_STORAGE_CSM1;
        gt->Mem             = (u32 *)tex->pixels;
        gt->Clut            = (u32 *)tex->clut;

        u32 tex_sz  = gsKit_texture_size(gt->Width, gt->Height, gt->PSM);
        u32 clut_sz = gsKit_texture_size(16, 16, gt->ClutPSM);
        if (gs->CurrentPointer + tex_sz + clut_sz >= GS_VRAM_TOTAL_BYTES) {
            return false;
        }
        gt->Vram     = gsKit_vram_alloc(gs, tex_sz, GSKIT_ALLOC_USERBUFFER);
        gt->VramClut = gsKit_vram_alloc(gs, clut_sz, GSKIT_ALLOC_USERBUFFER);
        if (gt->Vram == GSKIT_ALLOC_ERROR || gt->VramClut == GSKIT_ALLOC_ERROR) {
            return false;
        }
    } else {
        gt->PSM = GS_PSM_CT32;
        gt->Mem = (u32 *)tex->pixels;
        u32 tex_sz = gsKit_texture_size(gt->Width, gt->Height, gt->PSM);
        if (gs->CurrentPointer + tex_sz >= GS_VRAM_TOTAL_BYTES) {
            return false;
        }
        gt->Vram = gsKit_vram_alloc(gs, tex_sz, GSKIT_ALLOC_USERBUFFER);
        if (gt->Vram == GSKIT_ALLOC_ERROR) {
            return false;
        }
    }

    /* Flush EE D-Cache before GIF DMA transfers texture & CLUT to GS VRAM */
    FlushCache(0);
    gsKit_texture_upload(gs, gt);
    g_slot_valid[slot] = true;
    return true;
}

bool rv_vram_slot_valid(int slot) {
    if (slot < 0 || slot >= RV_MAX_TPAGES) return false;
    return g_slot_valid[slot];
}

GSTEXTURE *rv_vram_get_gs_tex(int slot) {
    if (slot < 0 || slot >= RV_MAX_TPAGES || !g_slot_valid[slot]) return NULL;
    return &g_tex_slots[slot];
}

uint32_t rv_vram_used_bytes(void) {
    GSGLOBAL *gs = ps2_get_gs_global();
    return gs ? (uint32_t)gs->CurrentPointer : 0u;
}

uint32_t rv_vram_tex_bytes(void) {
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs || gs->CurrentPointer < g_vram_base_ptr) return 0u;
    return (uint32_t)(gs->CurrentPointer - g_vram_base_ptr);
}

uint32_t rv_vram_total_bytes(void) {
    return GS_VRAM_TOTAL_BYTES;
}
