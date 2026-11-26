#ifndef DYNA_RA_SESSION_H
#define DYNA_RA_SESSION_H
/* RetroAchievements for the running game. Every function is a no-op when the
 * build has no DYNA_RETROACHIEVEMENTS, so callers need no conditionals. */
#include <stddef.h>
#include <stdint.h>
void dyna_ra_session_init(const char *settings_path);
/* The cartridge exactly as accepted by the CRC check, before translation. */
void dyna_ra_session_rom(const uint8_t *rom, size_t size);
void dyna_ra_session_frame(int tracking);
void dyna_ra_session_state_loaded(void);
void dyna_ra_session_invalidate(const char *reason);
/* RetroAchievements address -> Genesis Plus GX layout (testable). */
uint32_t dyna_ra_session_read(uint32_t address, uint8_t *out, uint32_t size,
                              const uint8_t *ram, const uint8_t *sram,
                              uint32_t sram_base, uint32_t sram_size);
#endif
