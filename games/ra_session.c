/* Glue between the game and the RetroAchievements client (dyna_ra.c).
 *
 * Memory layout seen by the official sets (made on Genesis Plus GX):
 *   0x000000-0x00FFFF  68K work RAM $FF0000-$FFFFFF. Genesis Plus GX keeps it
 *                      as native 16-bit words, so on little-endian hosts each
 *                      byte pair is swapped: RA address a is 68K byte a ^ 1.
 *   0x010000-0x01FFFF  cartridge RAM, sram.sram[cart_address & 0xFFFF].
 * Tracking stops for diagnostic replays, scripted input and the cheat code. */
#include "ra_session.h"
#include "achievement_ui.h"
#include <string.h>

uint32_t dyna_ra_session_read(uint32_t address, uint8_t *out, uint32_t size,
                              const uint8_t *ram, const uint8_t *sram,
                              uint32_t sram_base, uint32_t sram_size) {
    uint32_t i;
    for (i = 0; i < size; ++i) {
        uint32_t a = address + i;
        if (a < 0x10000u) out[i] = ram[a ^ 1u];
        else if (a < 0x20000u) {
            /* The 64 KiB window that holds the cartridge save range. */
            uint32_t cart = (sram_base & ~0xFFFFu) + (a - 0x10000u);
            out[i] = sram && cart >= sram_base && cart - sram_base < sram_size ? sram[cart - sram_base] : 0;
        } else break;
    }
    return i;
}

#ifdef DYNA_RETROACHIEVEMENTS
#include "dyna_ra.h"
#include "genesis_runtime.h"
#include "video/genesis_machine.h"
#include <stdio.h>
#include <stdlib.h>

static DynaRa *s_ra;
static int s_hashed;

static uint32_t read_guest(uint32_t address, uint8_t *out, uint32_t size, void *userdata) {
    const GenesisBus *bus = &g_machine.bus;
    (void)userdata;
    return dyna_ra_session_read(address, out, size, g_ram, bus->sram,
                                bus->sram_present ? bus->sram_base : 0,
                                bus->sram_present ? bus->sram_size : 0);
}

static void shutdown_ra(void) {
    dyna_achievement_ui_set_external(NULL, NULL, NULL);
    dyna_ra_destroy(s_ra);
    s_ra = NULL;
}

/* RetroAchievements in the in-game list, after the local goals. */
static unsigned list_count(void) { return dyna_ra_count(s_ra); }
static int list_item(unsigned index, DynaExternalAchievement *out) {
    static DynaRaItem item;
    if (!dyna_ra_item(s_ra, index, &item)) return 0;
    out->title = item.title;
    out->description = item.description;
    out->points = item.points;
    out->unlocked = item.unlocked;
    out->badge_path = item.badge_path;
    return 1;
}

void dyna_ra_session_init(const char *settings_path) {
    char dir[1024];
    const char *a, *b, *sep;
    size_t n;
    if (s_ra) return;
    snprintf(dir, sizeof dir, "%s", settings_path ? settings_path : "");
    a = strrchr(dir, '/'); b = strrchr(dir, '\\');
    sep = !a ? b : !b ? a : a > b ? a : b;
    n = sep ? (size_t)(sep - dir) : 0;
    dir[n] = 0;
    s_ra = dyna_ra_create(n ? dir : ".", read_guest, NULL);
    if (s_ra) {
        dyna_achievement_ui_set_external("RA", list_count, list_item);
        atexit(shutdown_ra);
    }
}

void dyna_ra_session_rom(const uint8_t *rom, size_t size) {
    if (!s_ra || s_hashed) return;
    s_hashed = 1;   /* entry() runs again after a reset, on the translated image */
    dyna_ra_set_rom(s_ra, rom, size);
}

void dyna_ra_session_frame(int tracking) {
    const char *notice;
    char badge[1100];
    if (!s_ra) return;
    if (tracking && dyna_ra_active(s_ra) && !memcmp(g_ram + 0x4c2, "\x55\x48\x59\x6f", 4))
        dyna_ra_invalidate(s_ra, "Cheat code entered: RetroAchievements stopped for this session.");
    dyna_ra_pump(s_ra, tracking);
    while ((notice = dyna_ra_take_notice(s_ra, badge, sizeof badge)) != NULL) {
        char title[256];
        const char *nl = strchr(notice, '\n');
        size_t len = nl ? (size_t)(nl - notice) : strlen(notice);
        if (len >= sizeof title) len = sizeof title - 1;
        memcpy(title, notice, len); title[len] = 0;
        dyna_achievement_ui_notify("RETROACHIEVEMENTS", title, nl ? nl + 1 : "", badge);
    }
}

void dyna_ra_session_state_loaded(void) { dyna_ra_reset(s_ra); }
void dyna_ra_session_invalidate(const char *reason) { dyna_ra_invalidate(s_ra, reason); }
#else
void dyna_ra_session_init(const char *settings_path) { (void)settings_path; }
void dyna_ra_session_rom(const uint8_t *rom, size_t size) { (void)rom; (void)size; }
void dyna_ra_session_frame(int tracking) { (void)tracking; }
void dyna_ra_session_state_loaded(void) {}
void dyna_ra_session_invalidate(const char *reason) { (void)reason; }
#endif
