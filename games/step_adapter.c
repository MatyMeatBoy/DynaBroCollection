#include "progress_runtime.h"
#include "visor_settings.h"
#include "extras_ui.h"
#include <SDL.h>
#include "menu_controls.h"
/* Explicit-PC static operations use the shared MC68000 AOT ABI. */
#include "genesis_runtime.h"
#include "glue.h"
#include "game_spec.h"
#include "sim_step.h"
#include "native_interruptible.h"
#include "video/genesis_machine.h"
#include "m68k_step.h"
#include "m68k_step_chain.h"
#include "app_config.h"
#include "input_map.h"
#include "gamepad.h"
#include "language_settings.h"
#include "db2_bio_overlay.h"
#include "db2_glyph_text.h"
#include "language_patch.h"
#include "controller_profiles.h"
#include "step_lookup.h"
#include "achievement_session.h"
#include "achievement_ui.h"
#include "achievement_smoke.h"
#include "ra_session.h"
#ifdef DYNA_HAS_JP
#include "db1_smooth_move.h"
static const char *smooth_move_label(void){return db1_smooth_move_enabled()?"SMOOTH MOVEMENT: ON":"SMOOTH MOVEMENT: OFF";}
static void smooth_move_toggle(void){db1_smooth_move_set(!db1_smooth_move_enabled());db1_smooth_move_sync();}
#endif
#include DYNA_LANGUAGE_HEADER
#ifndef DYNA_CHAIN_DEFAULT
#define DYNA_CHAIN_DEFAULT 0
#endif
#if RECOMP_LAUNCHER
#include "recomp_runtime_ui.h"
static const char *const controller_choices[]={"Automatic","Custom SDL bindings","M30 Bluetooth / DirectInput","M30 Mini 2.4GHz receiver","M30 XInput"};
static const RecompRuntimeUiItem language_items[]={
    {"host.settings","Settings","Full Settings","Open the launcher settings in this game window.",RECOMP_RUNTIME_UI_ACTION,0,0,0},
    {"dyna.english","Language","English translation (restart)",
     "Partial translation. Changes apply after restarting the application; the running game keeps its current language.",
     RECOMP_RUNTIME_UI_BOOL,0,1,1},
    {"controls.p1_profile","Controls","Player 1 layout","Automatic detects known M30 devices. Select an M30 preset for shared/generic IDs; Custom uses your SDL bindings.",RECOMP_RUNTIME_UI_CHOICE,0,4,1,controller_choices,5},
    {"controls.p2_profile","Controls","Player 2 layout","Saved per connected device; does not overwrite another controller's bindings.",RECOMP_RUNTIME_UI_CHOICE,0,4,1,controller_choices,5},
#ifdef DYNA_HAS_JP
    {"dyna.smooth_move","Mods","Smooth movement","Smooth Movement Fix v1.0: 1-3 px steps every frame instead of bursts and pauses. Off keeps the original movement.",RECOMP_RUNTIME_UI_BOOL,0,1,1},
#endif
    {"dyna.save","Game","Save Game","Save the progress code shown by the original game.",RECOMP_RUNTIME_UI_ACTION,0,0,0},
    {"dyna.extras","Extras","Extras","Level Selection and Game Guide.",RECOMP_RUNTIME_UI_ACTION,0,0,0},
    {"dyna.achievements","Achievements","Achievement list","Local progress, badges and stage goals. Opens a paused list.",RECOMP_RUNTIME_UI_ACTION,0,0,0},
    {"dyna.return_to_title","System","Return to Title","End the current game and go back to its title screen.",RECOMP_RUNTIME_UI_ACTION,0,0,0},
    {"dyna.quit_game","System","Quit Game","Close this game.",RECOMP_RUNTIME_UI_ACTION,0,0,0},
    {RECOMP_RUNTIME_UI_KEY_QUIT,"System","Quit to Desktop","Close the game and the launcher.",RECOMP_RUNTIME_UI_ACTION,0,0,0}
};
#endif
#include DYNA_STEP_HEADER
#ifdef DYNA_HAS_JP
#include "db1_video.h"
#include "db1_scenes.h"
#include "db1_title_menu.h"
#include "db1_original_title.h"
#include "db1_title_art.h"
#include "db1_title_menu_smoke.h"
#include "db1_password_nav.h"
static Db1TitleMenu title_menu;
static Db1PasswordNav password_nav;
static Db1PasswordNavStatus navigation_seen;
static int native_title_entered,native_title_mature;
static void title_selection_update(void){
 unsigned selected;db1_video_set_title_menu_selection(db1_title_menu_selection(&title_menu,&selected)?(int)selected:-1);
 db1_video_set_title_menu_modal(title_menu.modal);
}
#include "db1jp.h"
#include "translation_identity_db1.h"
static const GameRomAlias db1_aliases[]={
    {"Japanese original",0x360C1B20u},
    {"English text repairs (partial)",DYNA_DB1_ENGLISH_CRC},
    {"English v0.2 map-label repairs (partial)",0x3BE23E09u},
    {"English previous text repairs (partial)",0x950A8FC3u},
    {"English speech repairs (partial)",0x38B20F8Fu}
};
#endif
#ifdef DYNA_HAS_OVERLAY
#include "db2overlay.h"
#include "db2_video.h"
#include "db2_menu_labels.h"
#include "translation_identity.h"
static const GameRomAlias english_prompts_alias={"English gameplay prompts (partial)",DYNA_DB2_ENGLISH_CRC};
static unsigned pad_trace_remaining;
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void glue_own_interrupt(int, GVDP *);
static M68kStepContext main_cpu;
static int cached_lookup=1;
static M68kStepResult execute_module(M68kStepContext *ctx,const M68kStepModule *module) {
    return cached_lookup?dyna_step_cached(ctx,module):m68k_step_module_execute(ctx,module);
}
extern const M68kStepEntry dyna_db2_ram_return;
static M68kStepBusResult read8(void *u,uint32_t a,uint8_t *v) { (void)u;*v=m68k_read8(a);return M68K_BUS_OK; }
static M68kStepBusResult read16(void *u,uint32_t a,uint16_t *v) { (void)u;*v=m68k_read16(a);return M68K_BUS_OK; }
static M68kStepBusResult fetch16(void *u,uint32_t a,uint16_t *v) { (void)u;*v=glue_peek16(a);return M68K_BUS_OK; }
static M68kStepBusResult write8(void *u,uint32_t a,uint8_t v) { (void)u;m68k_write8(a,v);return M68K_BUS_OK; }
static M68kStepBusResult write16(void *u,uint32_t a,uint16_t v) { (void)u;m68k_write16(a,v);return M68K_BUS_OK; }
static unsigned ack_interrupt(void *u,unsigned level) {
    (void)u;genesis_native_ack_interrupt(level);return M68K_STEP_AUTOVECTOR;
}
static const M68kStepBus bus={.read8=read8,.read16=read16,.write8=write8,.write16=write16,.fetch16=fetch16,.ack_interrupt=ack_interrupt};

static inline void copy_registers(void *destination, const void *source)
{
    _Static_assert(sizeof(M68kStepRegisters) == sizeof(g_cpu), "MC68000 register ABI");
#if defined(__arm__) && defined(__clang__)
    /* ARMv7 Clang otherwise emits two libc calls for the 76-byte register
     * transfer on each guest instruction. Both register blocks are aligned. */
    __builtin_memcpy_inline(__builtin_assume_aligned(destination, 4),
                            __builtin_assume_aligned(source, 4), sizeof(g_cpu));
#else
    memcpy(destination, source, sizeof(g_cpu));
#endif
}

static const uint8_t *cartridge_code_span(void *user, uint32_t address, size_t length)
{
    (void)user;
    if (address >= sizeof(g_rom) || length > sizeof(g_rom) - address)
        return NULL;
    /* The core still compares every fetched word with the descriptor. Any
     * overlap with the active SRAM mapping needs the ordinary bus resolver. */
    const GenesisBus *mapping = &g_machine.bus;
    if (mapping->sram_present && (mapping->sram_enabled || mapping->sram_always_mapped) &&
        address <= mapping->sram_end && address + length > mapping->sram_base)
        return NULL;
    return g_rom + address;
}

#ifdef DYNA_HAS_JP
static void navigation_sync(void){
 Db1PasswordNavStatus state=db1_password_nav_status(&password_nav);
 if(state==navigation_seen)return;
 navigation_seen=state;
 if(state!=DB1_PASSWORD_IDLE){
  int cancel=state==DB1_PASSWORD_CANCELED || state==DB1_PASSWORD_TIMEOUT || state==DB1_PASSWORD_UNAVAILABLE;
  dyna_progress_runtime_navigation_status(db1_password_nav_status_text(&password_nav),cancel);
  fprintf(stderr,"[level-nav] state=%u native=%u owns=%d\n",(unsigned)state,
          password_nav.native_selection,db1_password_nav_owns(&password_nav));
 }
}
static void navigation_observe(uint32_t pc){
 if(!db1_password_nav_owns(&password_nav))return;
 switch(pc){
 case 0x1950:case 0x1a14:case 0x1e024:case 0x1d7b6:case 0x1c5a4:
 case 0x1c9ce:case 0x1caf6:case 0x1cb0c:case 0x1cbc4:case 0x1cbea:
 case 0x1cc16:case 0x1cc5c:case 0x1cc7c:case 0x1cc80:case 0x1cc92:case 0x1cc96:
 case 0x1cb30:case 0x1cb34:case 0x1cb46:case 0x1cb4a:case 0x1cb4e:case 0x1cb54:break;
 default:return;
 }
 unsigned confirm=0;
 for(unsigned i=0;i<3;i++)if(g_ram[0x28+i]==1){confirm=1u<<i;break;}
 db1_password_nav_before(&password_nav,pc,((unsigned)g_ram[0xfe]<<8)|g_ram[0xff],confirm);
 navigation_sync();
}
#endif
#ifdef DYNA_HAS_JP
static int poll_tails;
static int ram_poll_batches;
static int vdp_poll_batches;
extern void db1step_at_000780(M68kStepContext *);
extern void db1step_at_000786(M68kStepContext *);
extern void db1step_at_00078A(M68kStepContext *);
extern void db1step_at_0028DA(M68kStepContext *);
extern void db1step_at_0028DE(M68kStepContext *);
extern void db1step_at_0028E2(M68kStepContext *);

#include "db1_poll.inc"
#endif
#include "db2_poll.inc"
/* Native chain (DYNA_NATIVE_CHAIN): consecutive cartridge instructions run in
 * one step() call under one fault frame. Each boundary still publishes the
 * registers, compares the live words and charges the same counters; the chain
 * ends before any boundary where something could observe or intervene. */
static int native_chain;
/* Every PC that retire() below (or an observer it calls) acts on. A chain
 * never starts an instruction here, so it re-enters retire() normally.
 * tests/test_native_chain_hooks.py compares this list with the sources. */
static const uint32_t observed_pcs[]={
    /* achievements */
    0x1c40,0x1c44,0x28ae,0xa10e,0xa13c,0xa162,0x11ef4,0x11ff6,0x12224,0x12194,0xd37a,
    0x1429e,0x14070,0x14566,0xc7a6,0xc7b8,0x3b1e,0x6f9a,0x3a38,0x3c70,0x3bb0,0x3bb4,0x3cb2,
    /* password navigation and title menu */
    0x1950,0x1a14,0x1e024,0x1d7b6,0x1c5a4,0x1c9ce,0x1caf6,0x1cb0c,0x1cbc4,0x1cbea,
    0x1cc16,0x1cc5c,0x1cc7c,0x1cc80,0x1cc92,0x1cc96,0x1cb30,0x1cb34,0x1cb46,0x1cb4a,
    0x1cb4e,0x1cb54,
    /* progress */
    0x1becc,0x1dd90,0x28f1a,0x28f2e,0x4913e,0x58ef2,0x1db7e,0x1db88,0x1dcec,0x1dd1a,
    0x1dce4,0x1bd6c,0x1bd7c,0x49708,0x49908,0x49926,
    /* DB1 video */
    0x19980,0x1b040,0x1c7d0,0x1b42,0x1b38,0x1c04,0x1bc04,0x5db8,0x5e66,0x1ba4a,0x48ae,
    0x48b6,0x1ec10,0x5ff6,0x62fc,0x132d8,0x13630,0x12fe6,0x13286,0x1429c,0x144f6,
    0x15d2c,0x15e52,0x5650,0x5d62,
    /* DB2 video, text overlays and controller trace */
    0x4e0,0x3b64,0x3b66,0x3c78,0x7308,0x734e,0xf794,0xf728,0x425c,0x4422,0xc158,0xc298,
    0x146c0,0x15220,0x5b278,0x5b174,0x5d3d4,0x5d57a,0x5d674,0x5d722,
    /* decompression traces */
    0x9828,0xfde,0x1080,
};
enum { CHAIN_LIMIT=0x400000 };
static uint8_t chain_stop[CHAIN_LIMIT/16]; /* one bit per instruction word */
static void chain_stop_at(uint32_t pc){if(pc<CHAIN_LIMIT)chain_stop[pc>>4]|=(uint8_t)(1u<<((pc>>1)&7u));}
static inline int chain_stops(uint32_t pc){return (chain_stop[pc>>4]>>((pc>>1)&7u))&1;}

/* Cartridge ROM is fixed between entry() (language patch) and the next
 * entry(). One successful live comparison per PC therefore stays true while
 * no SRAM mapping overlaps the instruction; that condition is rechecked. */
static uint8_t chain_valid[CHAIN_LIMIT/16];
static inline int chain_sram_overlap(uint32_t pc,size_t length)
{
    const GenesisBus *mapping=&g_machine.bus;
    return mapping->sram_present && (mapping->sram_enabled || mapping->sram_always_mapped) &&
           pc<=mapping->sram_end && pc+length>mapping->sram_base;
}
static const M68kStepEntry *chain_match(const M68kStepModule *module,uint32_t pc)
{
    const M68kStepEntry *entry=dyna_step_find(module,pc);
    if(!entry)return NULL;
    size_t length=(size_t)entry->word_count*2u;
    uint8_t bit=(uint8_t)(1u<<((pc>>1)&7u));
    int primary=module==&DYNA_STEP_MODULE;
    if(primary && (chain_valid[pc>>4]&bit) && !chain_sram_overlap(pc,length))return entry;
    const uint8_t *live=cartridge_code_span(NULL,pc,length);
    if(!live)return NULL;
    for(unsigned n=0;n<entry->word_count;++n)
        if((((unsigned)live[n*2u]<<8)|live[n*2u+1u])!=entry->words[n])return NULL;
    /* Two modules may describe one PC (DB1 EN/JP); remember only the first
     * module's proof, which chain_next also tries first. */
    if(primary)chain_valid[pc>>4]|=bit;
    return entry;
}

static const M68kStepEntry *chain_next(M68kStepContext *ctx,void *user)
{
    uint64_t *mark=user;
    copy_registers(&g_cpu,&ctx->state.regs);
    uint32_t pc=g_cpu.PC;
    if(ctx->state.stopped || (g_cpu.SR&0x8000) || (pc&1u))return NULL;
#ifdef DYNA_HAS_OVERLAY
    if(pc>=0xFF0000u) {
        /* DB2's decompressed RAM program: compare the live RAM words on every
         * boundary (RAM may change); anything else returns to retire(). */
        const M68kStepEntry *entry=dyna_step_find(&db2overlay_module,pc);
        if(!entry || (pc&0xFFFFu)+(uint32_t)entry->word_count*2u>0x10000u)return NULL;
        const uint8_t *live=g_ram+(pc&0xFFFFu);
        for(unsigned n=0;n<entry->word_count;++n)
            if((((unsigned)live[n*2u]<<8)|live[n*2u+1u])!=entry->words[n])return NULL;
        uint64_t now=ctx->state.cycles;
        if(!genesis_native_chain_advance((unsigned)(now-*mark)))return NULL;
        *mark=now;
        return entry;
    }
#endif
    if(pc>=CHAIN_LIMIT || chain_stops(pc))return NULL;
    const M68kStepEntry *entry=chain_match(&DYNA_STEP_MODULE,pc);
#ifdef DYNA_HAS_JP
    if(!entry)entry=chain_match(&db1jp_module,pc);
#endif
    if(!entry)return NULL;
    uint64_t now=ctx->state.cycles;
    if(!genesis_native_chain_advance((unsigned)(now-*mark)))return NULL;
    *mark=now;
    return entry;
}

/* *mark starts at the cycle count already reported to the main loop. */
static M68kStepResult execute_native(M68kStepContext *ctx,const M68kStepModule *module,uint64_t *mark)
{
    if(!native_chain || ctx!=&main_cpu)return execute_module(ctx,module);
    const M68kStepEntry *entry=dyna_step_find(module,ctx->state.regs.PC);
    return entry?m68k_step_execute_chain(ctx,entry,chain_next,mark):M68K_STEP_MISS;
}
/* "0" disables, "1" enables, anything else keeps the build default. */
static int switch_option(const char *name,int fallback)
{
    const char *value=getenv(name);
    if(value && !strcmp(value,"0"))return 0;
    if(value && !strcmp(value,"1"))return 1;
    return fallback;
}

static int retire(void *user,unsigned *cycles) {
    M68kStepContext *ctx=user;
#ifdef DYNA_HAS_JP
    if (ram_poll_batches && ctx==&main_cpu) {
        unsigned retired=try_ram_poll_batch(ctx,cycles);
        if (retired) return (int)retired;
    }
    if (vdp_poll_batches && ctx==&main_cpu) {
        unsigned retired=try_vdp_poll_batch(ctx,cycles);
        if (retired) return (int)retired;
    }
    if (poll_tails && ctx==&main_cpu && try_poll_tail(ctx,cycles)) return 2;
#endif
    if (wait_loop_batches && ctx==&main_cpu) {
        unsigned retired=try_wait_loop_batch(ctx,cycles);
        if (retired) return (int)retired;
    }
    /* Every PC an observer below acts on is in chain_stop (kept complete by
     * tests/test_native_chain_hooks.py), so one bit test skips the rest. */
    if(g_cpu.PC<CHAIN_LIMIT && chain_stops(g_cpu.PC)) {
    dyna_achievement_session_before(g_cpu.PC);
#ifdef DYNA_HAS_JP
    navigation_observe(g_cpu.PC);
#endif
    dyna_progress_runtime_before(g_cpu.PC,g_ram,sizeof g_ram,g_cpu.D,g_cpu.A);
#ifdef DYNA_HAS_OVERLAY
    if(pad_trace_remaining && g_cpu.PC==0x4e0 &&
       (g_cpu.A[0]==0xa10003 || g_cpu.A[0]==0xa10005)){
        unsigned port=(g_cpu.A[0]-0xa10003)/2,low=g_cpu.D[0]&255;
        unsigned id=((g_cpu.D[2]&255)+((low&12)?1:0))*2+((low&3)?1:0);
        if(id!=13){
            fprintf(stderr,"[pad-burst] invalid id=%u port=%u low=%02X count=%u buttons=%04X pad6=%u audio_cycles=%u master=%u\n",
                    id,port,low,g_machine.bus.pad_th_count[port],g_machine.bus.pad[port],g_machine.bus.pad_type[port],g_audio_cycle_counter,g_machine.master_cycle);
            --pad_trace_remaining;
        }
    }
    if(g_cpu.PC==0x3b64 || g_cpu.PC==0x3b66 || g_cpu.PC==0x3c70 ||
       g_cpu.PC==0x3c78 || g_cpu.PC==0x3bb0 ||
       g_cpu.PC==0x3bb4 || g_cpu.PC==0x7308 || g_cpu.PC==0x734e ||
       g_cpu.PC==0xf794 || g_cpu.PC==0xf728 ||
       g_cpu.PC==0x425c || g_cpu.PC==0x4422 ||
       g_cpu.PC==0xc158 || g_cpu.PC==0xc298 ||
       g_cpu.PC==0x146c0 || g_cpu.PC==0x15220)db2_video_observe(g_cpu.PC);
    if(g_cpu.PC==0x5b278){static int trace2=-1;if(trace2<0){const char *t=getenv("DYNA_TRACE_GLYPH");trace2=t&&t[0]=='1';}
        if(trace2){unsigned a1=g_cpu.A[1]&0xffffffu,w=(((unsigned)g_ram[(g_cpu.A[6]+12)&0xffff]<<8)|g_ram[(g_cpu.A[6]+13)&0xffff])>>2;
            unsigned word=a1<0x400000u?(((unsigned)g_rom[a1]<<8)|g_rom[a1+1]):(((unsigned)g_ram[a1&0xffff]<<8)|g_ram[(a1+1)&0xffff]);
            fprintf(stderr,"[glyph2] a1=%06X word=%04X width=%u a0=%08X\n",a1,word,w,g_cpu.A[0]);}}
    if(g_cpu.PC==0x5b174){static int trace=-1;if(trace<0){const char *t=getenv("DYNA_TRACE_GLYPH");trace=t&&t[0]=='1';}
        if(trace){unsigned a1=g_cpu.A[1]&0xffffffu,w=(((unsigned)g_ram[(g_cpu.A[6]+12)&0xffff]<<8)|g_ram[(g_cpu.A[6]+13)&0xffff])>>2;
            fprintf(stderr,"[glyph] a1=%06X word=%04X width=%u a0=%08X\n",a1,a1<0x400000u?(((unsigned)g_rom[a1]<<8)|g_rom[a1+1]):(((unsigned)g_ram[a1&0xffff]<<8)|g_ram[(a1+1)&0xffff]),w,g_cpu.A[0]);
            if(a1>=0xff0000u){static unsigned last;if(((a1&0xffffu)>>5)!=last){last=(a1&0xffffu)>>5;fprintf(stderr,"[glyph-ram] a1=%06X words:",a1);for(unsigned k=0;k<200;k++){unsigned o=(a1&0xffffu)+2*k;if(o>=0xfffe)break;fprintf(stderr," %02X%02X",g_ram[o],g_ram[o+1]);}fputc(10,stderr);}}}}
    {static int no_host_text=-1;if(no_host_text<0){const char *e=getenv("DYNA_DB2_NO_HOST_TEXT");no_host_text=e&&e[0]=='1';}
    /* Debug switch: disable the DB2 host text overlays to compare guest/audio state hashes. */
    if(!no_host_text){
    if(g_cpu.PC==0x5b174 && dyna_language_english())db2_glyph_text_observe(g_cpu.PC);
    if(dyna_language_english() && (g_cpu.PC==0x5d3d4 || g_cpu.PC==0x5d57a ||
       g_cpu.PC==0x5d674 || g_cpu.PC==0x5d722))db2_bio_overlay_observe(g_cpu.PC);
    }}
#endif
#ifdef DYNA_HAS_JP
    switch(g_cpu.PC){
    case 0x1950:case 0x1a14:case 0x1e024:case 0x1d7b6:case 0x1c5a4:
    case 0x1c9ce:case 0x1caf6:case 0x1cb0c:case 0x1cbc4:case 0x1cbea:
    case 0x1cc16:case 0x1cc5c:case 0x1cc7c:case 0x1cc92:
    case 0x1cb30:case 0x1cb34:case 0x1cb46:case 0x1cb4a:case 0x1cb4e:case 0x1cb54:
        if(g_cpu.PC>=0x1cb30 && g_cpu.PC<=0x1cb54){
            if(g_cpu.PC==0x1cb30)native_title_entered=1;
            if(native_title_entered && g_cpu.PC!=0x1cb30 && g_cpu.PC!=0x1cb34)native_title_mature=1;
        }else native_title_entered=native_title_mature=0;
        db1_title_menu_before(&title_menu,g_cpu.PC,((unsigned)g_ram[0xfe]<<8)|g_ram[0xff]);
        title_selection_update();break;
    default:break;
    }
    switch(g_cpu.PC){
    case 0x1c40:case 0x1c44:case 0x19980:case 0x1b040:
    case 0x1c5a4:case 0x1c7d0:case 0x1c9ce:case 0x1caf6:case 0x1cb0c:
    case 0x1e024:case 0x1d7b6:case 0x1b42:case 0x1b38:case 0x1c04:case 0x1950:case 0x1bc04:
    case 0x5db8:case 0x5e66:case 0x1ba4a:case 0x48ae:case 0x48b6:case 0x1ec10:
    case 0x5ff6:case 0x62fc:case 0x132d8:case 0x13630:
    case 0x12fe6:case 0x13286:case 0x14070:case 0x1429e:case 0x1429c:case 0x144f6:
    case 0x15d2c:case 0x15e52:case 0x5650:case 0x5d62:
        db1_video_observe(g_cpu.PC);break;
    default:break;
    }
#endif
    }
    if(DYNA_ENTRY==0x200u && g_cpu.PC==0x9828u && getenv("DYNA_LZ_TRACE")) {
        uint32_t dst=glue_peek32(g_cpu.A[7]+4u);
        uint32_t src=glue_peek32(g_cpu.A[7]+8u);
        fprintf(stderr,"[DB1-LZ] frame=%u source=$%06X target=$%06X bytes=%u method=%u\n",
                genesis_sim_tick_count(),src,dst,glue_peek16(src),glue_peek8(src+2u));
    }
    if(ctx==&main_cpu && !ctx->state.instructions && getenv("DYNA_IRQ_SELFTEST")) {
        g_cpu.SR=0x2300u;
        g_machine.vdp.reg[0]|=16u;
        glue_own_interrupt(4,&g_machine.vdp);
    }
    if(DYNA_ENTRY==0x738u && (g_cpu.PC==0xFDEu || g_cpu.PC==0x1080u) && getenv("DYNA_LZ_TRACE")) {
        uint32_t dst=glue_peek32(g_cpu.A[6]);
        uint32_t src=glue_peek32(g_cpu.A[6]+4u);
        fprintf(stderr,"[LZ] routine=$%04X source=$%06X target=$%06X bytes=%u\n",g_cpu.PC,src,dst,glue_peek16(src));
    }
    copy_registers(&ctx->state.regs,&g_cpu);
    uint64_t before=ctx->state.cycles;
    if(ctx==&main_cpu) {
        unsigned level=genesis_native_pending_interrupt();
        if(level) {
            uint32_t pc=ctx->state.regs.PC;
            uint16_t sr=ctx->state.regs.SR;
            if(!m68k_step_interrupt(ctx,level)) {
                fprintf(stderr,"[AOT-IRQ] INVALID core entry level=%u fault=%u\n",level,ctx->state.fault);
                return 0;
            }
            if(getenv("DYNA_IRQ_VERIFY")) {
                static unsigned checked;
                uint32_t sp=ctx->state.regs.A[7];
                if(ctx->state.cycles-before!=44 || glue_peek16(sp)!=sr ||
                   glue_peek32(sp+2u)!=(pc&0xffffffu) ||
                   ((ctx->state.regs.SR>>8)&7u)!=level) {
                    fprintf(stderr,"[AOT-IRQ] INVALID instruction-boundary frame/cycles level=%u\n",level);
                    return 0;
                }
                if(!(checked&(1u<<level))) {
                    checked|=1u<<level;
                    fprintf(stderr,"[AOT-IRQ] PASS level=%u real exception frame, 44 entry cycles, continuous native execution\n",level);
                }
            }
            copy_registers(&g_cpu,&ctx->state.regs);
        }
    }
    M68kStepResult result=execute_native(ctx,&DYNA_STEP_MODULE,&before);
#ifdef DYNA_HAS_JP
    if(result==M68K_STEP_MISS)
        result=execute_native(ctx,&db1jp_module,&before);
#endif
#ifdef DYNA_HAS_OVERLAY
    if(result==M68K_STEP_MISS)
        result=execute_native(ctx,&db2overlay_module,&before);
#endif
    if(result==M68K_STEP_MISS && DYNA_ENTRY==0x738u && g_cpu.PC==0xFF0070u)
        result=m68k_step_execute(ctx,&dyna_db2_ram_return);
    copy_registers(&g_cpu,&ctx->state.regs);
    if(result==M68K_STEP_STOPPED){*cycles=4;return 1;}
    if(result!=M68K_STEP_OK) {
        fprintf(stderr,"[AOT] missing/invalid operation PC=$%06X opcode=$%04X result=%d\n",g_cpu.PC,glue_peek16(g_cpu.PC),result);
        return 0;
    }
    *cycles=(unsigned)(ctx->state.cycles-before);
    return 1;
}
static void entry(void) {
    dyna_achievement_session_reset();
#ifdef DYNA_HAS_JP
    const char *poll_option=getenv("DYNA_DB1_POLL_TAILS");
    poll_tails=poll_option && !strcmp(poll_option,"1") &&
               poll_tail_matches_catalog(&vdp_poll) && poll_tail_matches_catalog(&ram_poll);
    const char *batch_option=getenv("DYNA_DB1_RAM_POLL_BATCHES");
    ram_poll_batches=batch_option && !strcmp(batch_option,"1") &&
                     poll_entry_matches_catalog(&ram_poll_read) &&
                     poll_tail_matches_catalog(&ram_poll);
    const char *vdp_batch_option=getenv("DYNA_DB1_VDP_POLL_BATCHES");
    vdp_poll_batches=vdp_batch_option && !strcmp(vdp_batch_option,"1") &&
                     poll_entry_matches_catalog(&vdp_poll_read) &&
                     poll_tail_matches_catalog(&vdp_poll);
    db1_video_reset();
    db1_title_menu_smoke_init();
    db1_password_nav_reset(&password_nav);navigation_seen=DB1_PASSWORD_IDLE;
    native_title_entered=native_title_mature=0;
    db1_title_menu_reset(&title_menu);
    db1_title_menu_enable(&title_menu,db1_video_enhanced());
#elif defined(DYNA_HAS_OVERLAY)
    db2_video_reset();

    const char *pad_trace=getenv("DYNA_PAD_TRACE");
    pad_trace_remaining=pad_trace&&!strcmp(pad_trace,"1")?32:0;
#endif
    { /* DB1 reuses its VDP wait-loop switch; DB2 has its own. */
#ifdef DYNA_HAS_OVERLAY
      const char *e=getenv("DYNA_DB2_VDP_POLL_BATCHES");
#else
      const char *e=getenv("DYNA_DB1_VDP_POLL_BATCHES");
#endif
      wait_loop_batches=e && !strcmp(e,"1") && wait_loops_match_catalog();
      static int reported;
      if(getenv("DYNA_POLL_STATS") && !reported){reported=1;atexit(wait_loop_report);} }
    const char *lookup=getenv("DYNA_AOT_LOOKUP");
    cached_lookup=!lookup||strcmp(lookup,"binary");
    dyna_step_cache_clear();
    char error[160];
#ifdef DYNA_HAS_JP
    /* The ROM identity checks below hash the whole image: hide the optional
     * smooth-movement tables until they are done. */
    db1_smooth_move_suspend();
#endif
    /* RetroAchievements identifies the untranslated cartridge (whole-file MD5). */
    dyna_ra_session_rom(g_rom,DYNA_SIZE);
    if(!dyna_language_apply(g_rom,DYNA_SIZE,&DYNA_LANGUAGE_IMAGE,dyna_language_english(),error,sizeof error)) {
        fprintf(stderr,"[language] %s\n",error);abort();
    }
#ifdef DYNA_HAS_JP
    db1_video_set_english(dyna_language_english());
#endif
#ifdef DYNA_HAS_OVERLAY
    db2_menu_labels_set_english(dyna_language_english());
#endif
#ifdef DYNA_HAS_JP
    dyna_progress_runtime_db1_identities(db1_language_sha256,sizeof db1_language_sha256/sizeof db1_language_sha256[0]);
#endif
    dyna_progress_runtime_start(DYNA_ENTRY==0x738u?2:1,g_rom,DYNA_SIZE);
    dyna_language_started();
#ifdef DYNA_HAS_JP
    db1_smooth_move_sync();
#endif
    fprintf(stderr,"[language] %s (translation remains partial)\n",dyna_language_english()?"English":"Japanese original");
    /* Both qualified dumps are Japan NTSC. DB2 reads $A10001 & $C0 at
     * $000A54 and rejects the shared runner's overseas default $80. */
    g_machine.bus.version=0x00;
    m68k_step_init(&main_cpu,&bus,NULL);
    { extern const volatile uint32_t *dyna_sample_guest_pc; dyna_sample_guest_pc=&main_cpu.state.regs.PC; }
    const char *code_span = getenv("DYNA_AOT_CODE_SPAN");
    if (!code_span || strcmp(code_span, "0"))
        m68k_step_code_span(&main_cpu, cartridge_code_span);
    native_chain=main_cpu.code_span && cached_lookup &&
                 switch_option("DYNA_NATIVE_CHAIN",DYNA_CHAIN_DEFAULT);
    memset(chain_stop,0,sizeof chain_stop);
    memset(chain_valid,0,sizeof chain_valid);
    for(size_t n=0;n<sizeof observed_pcs/sizeof observed_pcs[0];++n)chain_stop_at(observed_pcs[n]);
#ifdef DYNA_HAS_JP
    /* Enabled wait-loop paths are taken from retire(), so stop at their heads. */
    if(ram_poll_batches)chain_stop_at(ram_poll_read.pc);
    if(vdp_poll_batches)chain_stop_at(vdp_poll_read.pc);
    if(poll_tails){chain_stop_at(ram_poll_test.pc);chain_stop_at(vdp_poll_test.pc);}
#endif
    if(wait_loop_batches)for(unsigned i=0;i<WAIT_LOOPS;++i)chain_stop_at(wait_loops[i].read_pc);
    fprintf(stderr,"[68k] native_chain=%d poll_tails=%d ram_poll_batches=%d vdp_poll_batches=%d\n",
            native_chain,
#ifdef DYNA_HAS_JP
            poll_tails,ram_poll_batches,vdp_poll_batches);
#elif defined(DYNA_HAS_OVERLAY)
            0,0,wait_loop_batches);
#else
            0,0,0);
#endif
    genesis_native_mainloop(DYNA_ENTRY,retire,&main_cpu);
}
static void interrupt(uint32_t pc,unsigned level) {
    M68kStepContext irq;
    m68k_step_init(&irq,&bus,NULL);
    uint32_t sp=g_cpu.A[7];
    if(getenv("DYNA_IRQ_VERIFY")) {
        static unsigned checked;
        uint16_t saved_sr=glue_peek16(sp);
        if(glue_peek32(sp+2u)!=(g_cpu.PC&0xFFFFFFu) ||
           ((g_cpu.SR>>8)&7u)!=level || ((saved_sr>>8)&7u)>=level) {
            fprintf(stderr,"[AOT-IRQ] INVALID level=%u sp=$%06X saved_pc=$%06X interrupted_pc=$%06X sr=%04X saved_sr=%04X\n",
                    level,sp,glue_peek32(sp+2u),g_cpu.PC,g_cpu.SR,saved_sr);
            abort();
        }
        if(!(checked&(1u<<level))) {
            checked|=1u<<level;
            fprintf(stderr,"[AOT-IRQ] PASS level=%u real exception frame\n",level);
        }
    }
    g_cpu.PC=pc;
    main_cpu.state.stopped=0;
    for(unsigned guard=0;guard<1000000u;++guard) {
        int returning=g_cpu.A[7]==sp && glue_peek16(g_cpu.PC)==0x4E73u;
        unsigned cycles=0;
        if(!retire(&irq,&cycles))abort();
        g_native_insn_count++;
        g_cycle_accumulator+=cycles;g_audio_cycle_counter+=cycles;
        if(returning)return;
    }
    fprintf(stderr,"[AOT] IRQ instruction guard level=%u PC=$%06X opcode=$%04X SP=$%06X frame_sp=$%06X SR=$%04X frame_sr=$%04X frame_pc=$%06X\n",
        level,g_cpu.PC,glue_peek16(g_cpu.PC),g_cpu.A[7],sp,g_cpu.SR,glue_peek16(sp),glue_peek32(sp+2u));abort();
}
static void vint(void){interrupt(DYNA_VINT,6);}
static void hint(void){interrupt(DYNA_HINT,4);}
/* VSync choice from the launcher (dynabrothers-video.ini beside settings):
 * 1 on (default), 2 off, 3 adaptive (treated as on). */
static void video_choice(const char *path){
    const char *override=getenv("GENESIS_NO_VSYNC");
    if(override&&*override)return;
    char file[1100];snprintf(file,sizeof file,"%s",path?path:"");
    char *a=strrchr(file,'/'),*b=strrchr(file,'\\'),*sep=!a?b:!b?a:a>b?a:b;
    size_t off=sep?(size_t)(sep+1-file):0;snprintf(file+off,sizeof file-off,"dynabrothers-video.ini");
    FILE *f=fopen(file,"r");int v=1;
    if(f){char line[80];while(fgets(line,sizeof line,f))if(sscanf(line," vsync = %d",&v)==1)break;fclose(f);}
#ifdef _WIN32
    _putenv(v==2?"GENESIS_NO_VSYNC=1":"GENESIS_NO_VSYNC=");
#else
    if(v==2)setenv("GENESIS_NO_VSYNC","1",1);else unsetenv("GENESIS_NO_VSYNC");
#endif
}
/* Measured speed switches, on by default in every build (GA36 device and
 * ARMv7 VM: identical state, audio, image and WAV hashes). A value already in
 * the environment wins, so NAME=0 turns one off. load_settings runs before
 * the engine initialises audio, the machine and the main loop. */
static void default_env(const char *name,const char *value){
    if(getenv(name))return;
#ifdef _WIN32
    _putenv_s(name,value);
#else
    setenv(name,value,0);
#endif
}
static void runtime_defaults(void){
    static const char *const all[][2]={
        {"DYNA_NATIVE_CHAIN","1"},{"DYNA_CHAIN_INLINE_BUDGET","1"},
        {"DYNA_DB1_POLL_TAILS","1"},{"DYNA_DB1_RAM_POLL_BATCHES","1"},
        {"DYNA_DB1_VDP_POLL_BATCHES","1"},{"DYNA_DB2_VDP_POLL_BATCHES","1"},
        {"DYNA_TITLE_ART_THREADS","1"},{"GENESIS_AUDIO_ASYNC","1"},
        {"GENESIS_VDP_FAST_PLANES","1"},{"GENESIS_VDP_FAST_SPRITES","1"},
        {"GENESIS_VDP_FAST_EXPAND","1"},{"GENESISRECOMP_THUMB_EVERY","4"},
    };
    for(unsigned i=0;i<sizeof all/sizeof all[0];++i)default_env(all[i][0],all[i][1]);
#if defined(DYNA_R36S) || defined(__ANDROID__)
    /* Handhelds: skip presenting late frames on panels whose swap blocks
     * (GA36 ~55 Hz), and no per-frame feedback replay hashing. */
    default_env("GENESIS_PRESENT_DROP","1");
    default_env("GENESIS_REPLAY_RECORD","0");
    /* GA36: 25 ms with a 256-sample block played 0 gaps (50 ms/1024 also 0),
     * cutting sound-to-picture latency from ~52 ms to ~22 ms. */
    default_env("GENESIS_AUDIO_TARGET_MS","30");
    default_env("GENESIS_AUDIO_DEVICE_SAMPLES","256");
#endif
}
static void settings(const char *path){
    runtime_defaults();
    video_choice(path);
    dyna_language_settings_load(path);
#ifdef DYNA_HAS_JP
    dyna_visor_settings_bind(db1_video_set_visor_offset_tiles);
    db1_title_art_preload();
#elif defined(DYNA_HAS_OVERLAY)
    dyna_visor_settings_bind(db2_video_visor_offset);
    dyna_free_hud_bind(db2_video_free_hud);
#else
    dyna_visor_settings_bind(NULL);
#endif
    dyna_visor_settings_load(path,DYNA_ENTRY==0x738u?2:1);
    dyna_progress_runtime_settings(path);
    dyna_achievement_session_init(path,DYNA_ENTRY==0x738u);
    {
        char assets[2048];char *base=SDL_GetBasePath();
        snprintf(assets,sizeof assets,"%sassets/guide",base?base:"");SDL_free(base);
        dyna_extras_ui_init(DYNA_ENTRY==0x738u?2:1,assets);
    }
#ifdef DYNA_HAS_JP
    db1_smooth_move_load(path);
    dyna_extras_ui_set_toggle(smooth_move_label,smooth_move_toggle);
#endif
    dyna_controller_defaults();
    g_app_config.integer_scale=1;
    /* Use the common parser again after installing game defaults. Explicit
     * saved 3-button choices and unrelated settings retain their values. */
    for(int p=0;p<2;++p)g_input_map.p[p].pad_type=DYNA_ENTRY==0x738u?PAD_6BUTTON:PAD_3BUTTON;
    app_config_load(path);
    dyna_controllers_load(path);
    /* Dyna Brothers (DB1) only reads the three-button pad; a saved or launcher
     * six-button choice would just leave X/Y/Z/Mode unmapped for it. */
    if(DYNA_ENTRY!=0x738u)for(int p=0;p<2;++p)g_input_map.p[p].pad_type=PAD_3BUTTON;
}
static uint16_t game_input_filter(unsigned player,uint16_t mask){
#ifdef DYNA_HAS_JP
 if(!player){
  if(dyna_progress_runtime_take_navigation_request()){
   int started=db1_password_nav_request(&password_nav,native_title_mature,((unsigned)g_ram[0xfe]<<8)|g_ram[0xff]);
   navigation_sync();
   if(!started){
    dyna_progress_runtime_navigation_status(db1_password_nav_status_text(&password_nav),1);
    dyna_extras_ui_open();return 0;
   }
  }
  if(db1_password_nav_owns(&password_nav)){
   unsigned input=0,pad=0;int replace=0;
   if(mask&GPAD_A)input|=DB1_PASSWORD_A;
   if(mask&GPAD_B)input|=DB1_PASSWORD_B;
   if(mask&GPAD_C)input|=DB1_PASSWORD_C;
   if(mask&GPAD_UP)input|=DB1_PASSWORD_UP;
   if(mask&GPAD_DOWN)input|=DB1_PASSWORD_DOWN;
   if(mask&~(GPAD_A|GPAD_B|GPAD_C|GPAD_UP|GPAD_DOWN))input|=DB1_PASSWORD_OTHER;
   db1_title_menu_enable(&title_menu,0);title_selection_update();
   db1_password_nav_frame(&password_nav,input,&replace,&pad);navigation_sync();
   if(!db1_password_nav_owns(&password_nav)){
    db1_title_menu_resume_mature(&title_menu,db1_video_enhanced(),native_title_mature,!input,
                                ((unsigned)g_ram[0xfe]<<8)|g_ram[0xff]);
    title_selection_update();
   }
   /* Exclusive navigation skips replay_frame and virtual Extras until handoff. */
   if(replace)return (uint16_t)((pad&DB1_PASSWORD_A?GPAD_A:0)|(pad&DB1_PASSWORD_B?GPAD_B:0)|
       (pad&DB1_PASSWORD_C?GPAD_C:0)|(pad&DB1_PASSWORD_UP?GPAD_UP:0)|(pad&DB1_PASSWORD_DOWN?GPAD_DOWN:0));
  }
 }
#endif
 mask=dyna_progress_runtime_input(player,mask);
#ifdef DYNA_HAS_JP
 if(!player){
  db1_title_menu_smoke_frame();
  db1_title_menu_enable_mature(&title_menu,db1_video_enhanced(),native_title_mature,
                               ((unsigned)g_ram[0xfe]<<8)|g_ram[0xff]);
  if(title_menu.modal && !dyna_extras_ui_is_open())db1_title_menu_host_closed(&title_menu);
  unsigned input=0,pad=0;int replace=0;
  if(mask&GPAD_UP)input|=DB1_TITLE_UP;
  if(mask&GPAD_DOWN)input|=DB1_TITLE_DOWN;
  if(mask&(GPAD_A|GPAD_B|GPAD_C))input|=DB1_TITLE_CONFIRM;
  if(mask&GPAD_START)input|=DB1_TITLE_START;
  if(mask&~(GPAD_UP|GPAD_DOWN|GPAD_A|GPAD_B|GPAD_C|GPAD_START))input|=DB1_TITLE_OTHER;
  if(db1_title_menu_frame(&title_menu,input,&replace,&pad)){
   dyna_extras_ui_open();db1_title_menu_smoke_opened();
  }
  title_selection_update();
  if(replace)return (uint16_t)((pad&DB1_TITLE_UP?GPAD_UP:0)|(pad&DB1_TITLE_DOWN?GPAD_DOWN:0));
 }
#endif
 return mask;
}
static int game_runtime_get(const char *key,int *value){
#ifdef DYNA_HAS_JP
 if(key&&!strcmp(key,"dyna.smooth_move")){*value=db1_smooth_move_enabled();return 1;}
#endif
 return dyna_visor_runtime_get(key,value)||dyna_language_runtime_get(key,value);
}
static int game_runtime_set(const char *key,int value){
#ifdef DYNA_HAS_JP
 if(key&&!strcmp(key,"dyna.smooth_move")){db1_smooth_move_set(value!=0);db1_smooth_move_sync();return 1;}
#endif
 return dyna_visor_runtime_set(key,value)||dyna_language_runtime_set(key,value);
}
static const struct RecompLauncherCModProvider *game_mods(const struct RecompLauncherCModProvider *base){
 return dyna_visor_mods(dyna_language_mods(base));
}
static const char *snapshot_reason(void){return "Mid-battle save states and rewind are unavailable. Save Game stores native progress codes.";}
static int game_ui_open(void){return dyna_extras_ui_is_open() || dyna_achievement_ui_is_open();}
static int game_ui_active(void){
 int active=dyna_extras_ui_is_open() || dyna_achievement_ui_active() || dyna_progress_runtime_prompt(NULL,NULL);
#ifdef DYNA_HAS_JP
 active=active || db1_original_title_active(&g_machine.vdp,db1_video_english(),db1_video_enhanced());
#endif
 return active;
}
static void game_ui_input(int action,int down,int repeat) {
 if(dyna_extras_ui_is_open())dyna_extras_ui_input(action,down,repeat);
 else dyna_achievement_ui_input(action,down,repeat);
}
static void game_ui_render(uint32_t *pixels,int w,int h,int pitch) {
#ifdef DYNA_HAS_JP
 db1_original_title_render(&g_machine.vdp,pixels,w,h,pitch,db1_video_english(),db1_video_enhanced());
#endif
 unsigned selected;const char *feedback;
 if(dyna_progress_runtime_prompt(&selected,&feedback)){
  int kind=dyna_progress_runtime_prompt_kind();
  if(kind==2)dyna_extras_ui_ending_save_prompt(pixels,w,h,pitch,feedback);
  else dyna_extras_ui_progress_prompt(pixels,w,h,pitch,selected,feedback,kind==1);
 }
 dyna_achievement_smoke_render(pixels,w,h,pitch);
 dyna_extras_ui_render(pixels,w,h,pitch);
#ifdef DYNA_HAS_JP
 db1_title_menu_smoke_render(pixels,w,h,pitch);
#endif
}
static int game_ui_action(const char *key) {
 if(key && !strcmp(key,"dyna.extras")){dyna_extras_ui_open();return 1;}
 if(dyna_progress_runtime_action(key))return 1;
 return dyna_achievement_session_action(key);
}
/* The engine maps only arrows/Return/Space/Escape to host-menu actions. Add the
 * keyboard keys bound to pad A/C (accept) and B (back) so the Extras menu can
 * be driven with the same keys as the game (default Z/C and X). */
static uint32_t keyboard_menu_bits(void){
 int count=0;const Uint8 *keys=SDL_GetKeyboardState(&count);
 const PlayerInput *p=&g_input_map.p[0];
 uint32_t bits=0;
 if(!keys||!(p->device&INPUT_DEV_KEYBOARD))return 0;
#define HELD(b) (p->key[b]>0&&p->key[b]<count&&keys[p->key[b]])
 if(HELD(GB_A)||HELD(GB_C))bits|=GP_OVERLAY_A;
 if(HELD(GB_B))bits|=GP_OVERLAY_B;
#undef HELD
 return bits;
}
static int menu_tick(uint32_t mask,int open,uint64_t now,int *blocked) {
 static DynaMenuControls state;
#ifdef DYNA_HAS_JP
 db1_smooth_move_sync();
#endif
 int action=dyna_menu_controls_tick(&state,mask|keyboard_menu_bits(),open,now);
 *blocked=dyna_menu_controls_blocks(&state,open);
#if !RECOMP_LAUNCHER
 /* Handhelds have no settings overlay: holding SELECT opens Extras (level
  * selection, game guide, achievements) instead. */
 if(action==DYNA_MENU_TOGGLE && !open){dyna_extras_ui_open();return DYNA_MENU_NONE;}
#endif
 return action;
}
static int title_active(void){
#ifdef DYNA_HAS_JP
 return db1_scenes_kind()==DB1_SCENE_TITLE;
#else
 return db2_video_title_active(&g_machine.vdp);
#endif
}
const GameSpec g_game_spec={
    .title_active=title_active,
    .take_return_to_title=dyna_progress_runtime_take_title_request,
    .menu_input_tick=menu_tick,
    .input_filter=game_input_filter,
    .pacing_default="accurate",.frame_rate_numerator=53693175,.frame_rate_denominator=3420*262,
    .native_aspect_width=4,.native_aspect_height=3,
    .display_name=DYNA_DISPLAY_NAME,.short_name=DYNA_NAME,
    .region_label="NTSC-J (Japan)",
#if RECOMP_LAUNCHER
    .runtime_menu_items=language_items,
    .runtime_menu_item_count=sizeof language_items/sizeof *language_items,
    .runtime_menu_get=game_runtime_get,.runtime_menu_set=game_runtime_set,
    .runtime_menu_action=game_ui_action,
#endif
    .host_ui_open=game_ui_open,.host_ui_active=game_ui_active,
    .host_ui_input=game_ui_input,.host_ui_render=game_ui_render,
    .on_diagnostic_session=dyna_achievement_session_diagnostic,
    .on_frame_post=dyna_achievement_session_frame,
    .sram_loaded=dyna_achievement_session_sram_loaded,
    .controller_prepare=dyna_controller_prepare,.controller_mask=dyna_controller_mask,
    .controller_removed=dyna_controller_removed,
    .expected_rom_crc32=DYNA_CRC,.expected_rom_size=DYNA_SIZE,
    .call_entry_point=entry,.call_vblank=vint,.call_hblank=hint,
    .tier3_floor_default=0,
    .load_settings=settings,
    .mods=game_mods,
    .state_unavailable_reason=snapshot_reason,
#ifdef DYNA_HAS_JP
    .video=&db1_video,.video_default="16:9",
    .rom_aliases=db1_aliases,.num_rom_aliases=5,
#elif defined(DYNA_HAS_OVERLAY)
    .video=&db2_video,.video_default="16:9",
    .rom_aliases=&english_prompts_alias,.num_rom_aliases=1,
#endif
};
