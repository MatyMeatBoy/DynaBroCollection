#ifndef DYNA_RA_H
#define DYNA_RA_H
/* RetroAchievements client (rcheevos rc_client), ported from ReKHCoM's
 * achievements/ra_client.c to SDL2 and the Mega Drive. Softcore only.
 * All rcheevos callbacks run on the thread that calls dyna_ra_pump. */
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct DynaRa DynaRa;
/* Reads RetroAchievements addresses (0x000000-0x00FFFF work RAM,
 * 0x010000-0x01FFFF cartridge RAM). Returns the bytes read. */
typedef uint32_t (*DynaRaRead)(uint32_t address, uint8_t *out, uint32_t size, void *userdata);

/* directory keeps retroachievements.ini, the encrypted token and the queue
 * of unlocks not yet confirmed by the server. */
DynaRa *dyna_ra_create(const char *directory, DynaRaRead read, void *userdata);
void dyna_ra_destroy(DynaRa *ra);
/* Network completions; evaluate=1 also runs rc_client_do_frame. */
void dyna_ra_pump(DynaRa *ra, int evaluate);
/* Whole-file MD5 of the original cartridge (RC_CONSOLE_MEGA_DRIVE). */
void dyna_ra_set_rom(DynaRa *ra, const uint8_t *rom, size_t size);
void dyna_ra_reset(DynaRa *ra);              /* power cycle / state load */
void dyna_ra_invalidate(DynaRa *ra, const char *reason);
int dyna_ra_active(const DynaRa *ra);         /* signed in and a set loaded */
const char *dyna_ra_status(const DynaRa *ra);
const char *dyna_ra_hash(const DynaRa *ra);
/* Next notice ("title\ndescription"), or NULL; badge receives the cached
 * badge image path ("" when not downloaded yet). */
const char *dyna_ra_take_notice(DynaRa *ra, char *badge, size_t badge_size);
int dyna_ra_offline(const DynaRa *ra);       /* playing from the cache */
/* The loaded set for the achievement list. */
typedef struct {
    const char *title, *description;
    unsigned points;
    int unlocked;
    long long unlock_time;
    char badge_path[1100];   /* cached PNG, or "" */
} DynaRaItem;
unsigned dyna_ra_count(const DynaRa *ra);
int dyna_ra_item(DynaRa *ra, unsigned index, DynaRaItem *out);
#ifdef __cplusplus
}
#endif
#endif
