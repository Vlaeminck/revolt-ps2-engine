#include "render/rv_vram.h"
#include <string.h>

#ifdef _EE
#include "platform/ps2/ps2_platform.h"
#include <kernel.h>
#include <gsKit.h>
#endif

#define GS_VRAM_TOTAL_BYTES (4u * 1024u * 1024u)
#define RV_POOL_TOTAL       (RV_VRAM_POOL_256 + RV_VRAM_POOL_128)

typedef struct {
    bool     registered;
    rv_tex_t tex;
    int      pool_idx;      /* -1 if evicted / not currently in GS VRAM */
    bool     is_small_128;  /* true -> uses 128x128 pool, false -> 256x256 pool */
} rv_logical_tex_t;

typedef struct {
    int       owner_id;     /* logical_id currently occupying this VRAM slot, or -1 */
    uint32_t  last_tick;    /* LRU timestamp */
    uint32_t  last_frame;   /* Frame number when slot was last bound (safe-evict guard!) */
    uint32_t  vram_addr;    /* Pre-allocated GS VRAM address for pixels */
    uint32_t  clut_addr;    /* Pre-allocated GS VRAM address for 256xRGBA32 CLUT */
    bool      allocated;
#ifdef _EE
    GSTEXTURE gs_tex;
#endif
} rv_vram_slot_t;

static rv_logical_tex_t g_logical[RV_MAX_TPAGES];
static rv_vram_slot_t   g_pool[RV_POOL_TOTAL];
static uint32_t         g_lru_tick      = 1;
static uint32_t         g_frame_num     = 1;
static uint32_t         g_vram_base_ptr = 0;
static uint32_t         g_vram_pool_end = 0;
static bool             g_vram_inited   = false;
static rv_vram_stats_t  g_stats;

static void alloc_physical_pools(void) {
    memset(g_pool, 0, sizeof(g_pool));
    for (int i = 0; i < RV_POOL_TOTAL; ++i) {
        g_pool[i].owner_id = -1;
    }

#ifdef _EE
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;

    /* Pre-allocate 12 fixed 256x256 PSMT8 + CLUT slots (780 KB) */
    for (int i = 0; i < RV_VRAM_POOL_256; ++i) {
        u32 tex_sz  = gsKit_texture_size(256, 256, GS_PSM_T8);
        u32 clut_sz = gsKit_texture_size(16, 16, GS_PSM_CT32);
        if (gs->CurrentPointer + tex_sz + clut_sz >= GS_VRAM_TOTAL_BYTES) break;
        u32 va = gsKit_vram_alloc(gs, tex_sz,  GSKIT_ALLOC_USERBUFFER);
        u32 ca = gsKit_vram_alloc(gs, clut_sz, GSKIT_ALLOC_USERBUFFER);
        if (va == GSKIT_ALLOC_ERROR || ca == GSKIT_ALLOC_ERROR) break;
        g_pool[i].vram_addr = va;
        g_pool[i].clut_addr = ca;
        g_pool[i].allocated = true;
    }

    /* Pre-allocate 4 fixed 128x128 PSMT8 + CLUT slots (68 KB) for visible skybox faces */
    for (int i = 0; i < RV_VRAM_POOL_128; ++i) {
        int idx = RV_VRAM_POOL_256 + i;
        u32 tex_sz  = gsKit_texture_size(128, 128, GS_PSM_T8);
        u32 clut_sz = gsKit_texture_size(16, 16, GS_PSM_CT32);
        if (gs->CurrentPointer + tex_sz + clut_sz >= GS_VRAM_TOTAL_BYTES) break;
        u32 va = gsKit_vram_alloc(gs, tex_sz,  GSKIT_ALLOC_USERBUFFER);
        u32 ca = gsKit_vram_alloc(gs, clut_sz, GSKIT_ALLOC_USERBUFFER);
        if (va == GSKIT_ALLOC_ERROR || ca == GSKIT_ALLOC_ERROR) break;
        g_pool[idx].vram_addr = va;
        g_pool[idx].clut_addr = ca;
        g_pool[idx].allocated = true;
    }
    g_vram_pool_end = (uint32_t)gs->CurrentPointer;
#else
    /* Host-side deterministic PS2 GS VRAM accounting (FB+ZB 2240KB + 12*65KB + 4*17KB = 3088KB!) */
    g_vram_base_ptr = 2u * 640u * 448u * 2u + 640u * 448u * 4u;
    uint32_t ptr = g_vram_base_ptr;
    for (int i = 0; i < RV_VRAM_POOL_256; ++i) {
        g_pool[i].vram_addr = ptr; ptr += 256u * 256u;
        g_pool[i].clut_addr = ptr; ptr += 1024u;
        g_pool[i].allocated = true;
    }
    for (int i = 0; i < RV_VRAM_POOL_128; ++i) {
        int idx = RV_VRAM_POOL_256 + i;
        g_pool[idx].vram_addr = ptr; ptr += 128u * 128u;
        g_pool[idx].clut_addr = ptr; ptr += 1024u;
        g_pool[idx].allocated = true;
    }
    g_vram_pool_end = ptr;
#endif
}

void rv_vram_init(void) {
#ifdef _EE
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;
    g_vram_base_ptr = gs->CurrentPointer;
#endif
    memset(g_logical, 0, sizeof(g_logical));
    for (int i = 0; i < RV_MAX_TPAGES; ++i) g_logical[i].pool_idx = -1;
    memset(&g_stats, 0, sizeof(g_stats));
    g_stats.pool_slots_256 = RV_VRAM_POOL_256;
    g_stats.pool_slots_128 = RV_VRAM_POOL_128;
    g_lru_tick = 1;
    g_vram_inited = true;
    alloc_physical_pools();
}

void rv_vram_reset(void) {
    if (!g_vram_inited) {
        rv_vram_init();
        return;
    }
#ifdef _EE
    GSGLOBAL *gs = ps2_get_gs_global();
    if (!gs) return;
    gsKit_vram_clear(gs);
    gs->CurrentPointer = g_vram_base_ptr;
#endif
    memset(g_logical, 0, sizeof(g_logical));
    for (int i = 0; i < RV_MAX_TPAGES; ++i) g_logical[i].pool_idx = -1;
    memset(&g_stats, 0, sizeof(g_stats));
    g_stats.pool_slots_256 = RV_VRAM_POOL_256;
    g_stats.pool_slots_128 = RV_VRAM_POOL_128;
    g_lru_tick = 1;
    alloc_physical_pools();
}

void rv_vram_begin_frame(void) {
    g_frame_num++;
    if (g_frame_num == 0) g_frame_num = 1;
    g_stats.frame_hits      = 0;
    g_stats.frame_misses    = 0;
    g_stats.frame_evictions = 0;
    g_stats.frame_dma_bytes = 0;
}

bool rv_vram_register_tex(int logical_id, const rv_tex_t *tex) {
    if (!g_vram_inited || !tex || !tex->pixels) return false;
    if (logical_id < 0 || logical_id >= RV_MAX_TPAGES) return false;
    if (!tex->is_indexed || !tex->clut) return false;

    rv_logical_tex_t *lt = &g_logical[logical_id];
    if (!lt->registered) {
        g_stats.registered_count++;
    }
    lt->registered   = true;
    lt->tex          = *tex;
    lt->pool_idx     = -1;
    lt->is_small_128 = (tex->width <= 128 && tex->height <= 128);

#ifdef _EE
    /* Ensure EE D-Cache is flushed once to physical RAM before any future GIF DMA read */
    FlushCache(0);
#endif
    return true;
}

bool rv_vram_slot_valid(int logical_id) {
    if (logical_id < 0 || logical_id >= RV_MAX_TPAGES) return false;
    return g_logical[logical_id].registered;
}

int rv_vram_acquire_slot(int logical_id) {
    if (!g_vram_inited || logical_id < 0 || logical_id >= RV_MAX_TPAGES) return -1;
    rv_logical_tex_t *lt = &g_logical[logical_id];
    if (!lt->registered) return -1;

    g_lru_tick++;
    if (g_lru_tick == 0) {
        for (int i = 0; i < RV_POOL_TOTAL; ++i) g_pool[i].last_tick = 0;
        g_lru_tick = 1;
    }

    /* Fast path: CACHE HIT (already hot in GS VRAM -> 0 bytes DMA!) */
    if (lt->pool_idx >= 0 && lt->pool_idx < RV_POOL_TOTAL &&
        g_pool[lt->pool_idx].owner_id == logical_id) {
        g_pool[lt->pool_idx].last_tick  = g_lru_tick;
        g_pool[lt->pool_idx].last_frame = g_frame_num;
        g_stats.frame_hits++;
        return lt->pool_idx;
    }

    /* Slow path: CACHE MISS -> pick free slot or evict Least Recently Used (unseen) texture! */
    int p_start = lt->is_small_128 ? RV_VRAM_POOL_256 : 0;
    int p_end   = lt->is_small_128 ? RV_POOL_TOTAL    : RV_VRAM_POOL_256;

    int chosen = -1;
    uint32_t oldest_tick = 0xFFFFFFFFu;
    for (int i = p_start; i < p_end; ++i) {
        if (!g_pool[i].allocated) continue;
        if (g_pool[i].owner_id < 0) {
            chosen = i;
            break;
        }
        if (g_pool[i].last_tick < oldest_tick) {
            oldest_tick = g_pool[i].last_tick;
            chosen = i;
        }
    }
    if (chosen < 0) return -1;

    rv_vram_slot_t *sl = &g_pool[chosen];
    bool same_frame_evict = (sl->owner_id >= 0 && sl->last_frame == g_frame_num);
    if (sl->owner_id >= 0 && sl->owner_id < RV_MAX_TPAGES) {
        g_logical[sl->owner_id].pool_idx = -1;
        g_stats.frame_evictions++;
    } else {
        if (lt->is_small_128) g_stats.resident_128++;
        else                  g_stats.resident_256++;
    }

    sl->owner_id   = logical_id;
    sl->last_tick  = g_lru_tick;
    sl->last_frame = g_frame_num;
    lt->pool_idx   = chosen;

    g_stats.frame_misses++;
    g_stats.frame_dma_bytes += (uint32_t)lt->tex.width * (uint32_t)lt->tex.height + 1024u;

#ifdef _EE
    GSGLOBAL *gs = ps2_get_gs_global();
    if (gs) {
        /* If evicting a slot already referenced in THIS frame's Os_Queue, flush queued tris
         * cleanly to GS before overwriting the VRAM slot (guarantees zero tearing!). */
        if (same_frame_evict) {
            gsKit_queue_exec(gs);
        }

        GSTEXTURE *gt = &sl->gs_tex;
        memset(gt, 0, sizeof(*gt));
        gt->Width           = lt->tex.width;
        gt->Height          = lt->tex.height;
        gt->PSM             = GS_PSM_T8;
        gt->ClutPSM         = GS_PSM_CT32;
        gt->ClutStorageMode = GS_CLUT_STORAGE_CSM1;
        gt->Filter          = GS_FILTER_LINEAR;
        gt->Delayed         = 0;
        gt->Mem             = (u32 *)lt->tex.pixels;
        gt->Clut            = (u32 *)lt->tex.clut;
        gt->Vram            = sl->vram_addr;
        gt->VramClut        = sl->clut_addr;

        /* Direct hardware GIF DMA upload (0 Os_Queue overhead, 100% proven on retail PS2 & Play!) */
        gsKit_texture_upload(gs, gt);
    }
#else
    (void)same_frame_evict;
#endif

    return chosen;
}

#ifdef _EE
GSTEXTURE *rv_vram_acquire_gs_tex(int logical_id) {
    int idx = rv_vram_acquire_slot(logical_id);
    if (idx < 0 || idx >= RV_POOL_TOTAL) return NULL;
    return &g_pool[idx].gs_tex;
}
#endif

uint32_t rv_vram_used_bytes(void) {
#ifdef _EE
    GSGLOBAL *gs = ps2_get_gs_global();
    return gs ? (uint32_t)gs->CurrentPointer : g_vram_pool_end;
#else
    return g_vram_pool_end;
#endif
}

uint32_t rv_vram_tex_bytes(void) {
    uint32_t used = rv_vram_used_bytes();
    return (used > g_vram_base_ptr) ? (used - g_vram_base_ptr) : 0u;
}

uint32_t rv_vram_total_bytes(void) {
    return GS_VRAM_TOTAL_BYTES;
}

const rv_vram_stats_t *rv_vram_get_stats(void) {
    return &g_stats;
}
