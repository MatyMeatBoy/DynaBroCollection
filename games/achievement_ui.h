#ifndef DYNA_ACHIEVEMENT_UI_H
#define DYNA_ACHIEVEMENT_UI_H
#include <stdint.h>
/* Host presentation only. Initialize after the achievement profile; root is
 * the assets/achievements directory, not the process working directory. */
void dyna_achievement_ui_init(const char *assets_root);
void dyna_achievement_ui_open(void);
int dyna_achievement_ui_is_open(void);
int dyna_achievement_ui_active(void); /* Includes a pending unlock toast. */
/* RecompRuntimeUiInput: toggle=0, back=1, up=2, down=3, left=4,
 * right=5, accept=6. Consume host input before forwarding to the guest. */
void dyna_achievement_ui_input(int semantic,int down,int repeat);
/* Compose on host ARGB8888 pixels after the guest pixel pipeline. */
void dyna_achievement_ui_render(uint32_t *pixels,int w,int h,int pitch_bytes);
void dyna_achievement_ui_reset(void);
/* A toast from another source (RetroAchievements), shown for 5 s after any
 * local unlock toast. badge_file_path: a PNG on disk, or NULL/"". */
void dyna_achievement_ui_notify(const char *heading,const char *title,const char *detail,const char *badge_file_path);
/* Achievements from another source, listed after the local goals. */
typedef struct {const char *title,*description;unsigned points;int unlocked;const char *badge_path;} DynaExternalAchievement;
void dyna_achievement_ui_set_external(const char *name,unsigned (*count)(void),
                                      int (*item)(unsigned index,DynaExternalAchievement *out));
#endif
