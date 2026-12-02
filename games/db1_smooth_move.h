#ifndef DYNA_DB1_SMOOTH_MOVE_H
#define DYNA_DB1_SMOOTH_MOVE_H
/* Optional "Smooth Movement Fix v1.0" for Dyna Brothers (DB1): replaces the
 * lumpy per-frame step tables (several pixels then pauses) with 1-3 px steps
 * every frame. Data only, applied to the ROM image in memory, off by default.
 * The choice persists in dynabrothers-mods.ini beside the settings file. */
void db1_smooth_move_load(const char *settings_path);
int db1_smooth_move_enabled(void);
/* Changes and saves the choice; applied at the next sync. */
void db1_smooth_move_set(int on);
/* Applies the choice once the ROM image is loaded; cheap when unchanged. */
void db1_smooth_move_sync(void);
/* Puts the original tables back (choice kept) so whole-ROM identity checks
 * see the cartridge; the next sync re-applies. */
void db1_smooth_move_suspend(void);
#endif
