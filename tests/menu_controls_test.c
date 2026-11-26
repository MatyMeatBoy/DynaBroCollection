#include "menu_controls.h"
#include "gamepad.h"
#include <assert.h>

int main(void) {
    DynaMenuControls s={0};
    /* START and short SELECT presses are game buttons. */
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_START,0,0)==DYNA_MENU_NONE);
    assert(!dyna_menu_controls_blocks(&s,0));
    assert(dyna_menu_controls_tick(&s,0,0,1)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,0,2)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,0,1500)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,0,0,1501)==DYNA_MENU_NONE);
    assert(!dyna_menu_controls_blocks(&s,0));
    /* START+SELECT never toggles (handhelds quit with it). */
    uint32_t chord=GP_OVERLAY_START|GP_OVERLAY_BACK;
    assert(dyna_menu_controls_tick(&s,chord,0,1600)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,chord,0,4000)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,0,0,4001)==DYNA_MENU_NONE);
    /* Holding SELECT alone for 2 s opens the menu, once per hold. */
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,0,5000)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,0,6999)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,0,7000)==DYNA_MENU_TOGGLE);
    assert(dyna_menu_controls_blocks(&s,0));
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,1,7100)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,1,9500)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,0,1,9501)==DYNA_MENU_NONE);
    /* Navigation inside the menu. */
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_UP,1,10000)==DYNA_MENU_UP);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_UP,1,10299)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_UP,1,10300)==DYNA_MENU_UP);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_UP,1,10380)==DYNA_MENU_UP);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_UP|GP_OVERLAY_DOWN,1,10390)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_LEFT|GP_OVERLAY_A,1,10400)==DYNA_MENU_ACCEPT);
    /* Route may close the menu immediately; suppress that same guest tick. */
    assert(dyna_menu_controls_blocks(&s,0));
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_A,0,10401)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_blocks(&s,0));
    assert(dyna_menu_controls_tick(&s,0,0,10402)==DYNA_MENU_NONE);
    assert(!dyna_menu_controls_blocks(&s,0));
    /* Holding SELECT again closes it. */
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,1,11000)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,1,13000)==DYNA_MENU_TOGGLE);
    assert(dyna_menu_controls_tick(&s,GP_OVERLAY_BACK,0,13001)==DYNA_MENU_NONE);
    assert(dyna_menu_controls_blocks(&s,0));
    assert(dyna_menu_controls_tick(&s,0,0,13002)==DYNA_MENU_NONE);
    assert(!dyna_menu_controls_blocks(&s,0));
    return 0;
}
