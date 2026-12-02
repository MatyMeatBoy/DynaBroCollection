#include "db1_smooth_move.h"
#include "db1_smooth_move_data.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern uint8_t g_rom[0x400000];

static int wanted, applied, saved_original;
static unsigned char original[sizeof smooth_bytes];
static char ini_path[1100];

static void ini_from_settings(const char *path){
    snprintf(ini_path,sizeof ini_path,"%s",path?path:"");
    char *a=strrchr(ini_path,'/'),*b=strrchr(ini_path,'\\'),*sep=!a?b:!b?a:a>b?a:b;
    size_t off=sep?(size_t)(sep+1-ini_path):0;
    snprintf(ini_path+off,sizeof ini_path-off,"dynabrothers-mods.ini");
}

void db1_smooth_move_load(const char *settings_path){
    ini_from_settings(settings_path);
    wanted=0;
    FILE *f=fopen(ini_path,"r");
    if(f){
        char line[96];int v;
        while(fgets(line,sizeof line,f))if(sscanf(line," db1_smooth_movement = %d",&v)==1){wanted=v!=0;break;}
        fclose(f);
    }
}

int db1_smooth_move_enabled(void){return wanted;}

void db1_smooth_move_set(int on){
    wanted=on!=0;
    if(!ini_path[0])return;
    FILE *f=fopen(ini_path,"w");
    if(!f)return;
    fprintf(f,"# DynaBroCollection mods\ndb1_smooth_movement = %d\n",wanted);
    fclose(f);
}

void db1_smooth_move_suspend(void){
    if(!applied)return;
    for(size_t i=0;i<sizeof smooth_records/sizeof *smooth_records;++i)
        memcpy(g_rom+smooth_records[i].offset,original+smooth_records[i].data,smooth_records[i].length);
    applied=0;
}

void db1_smooth_move_sync(void){
    if(wanted==applied)return;
    /* Wait until glue_init has copied the cartridge ("SEGA" at $100). */
    if(memcmp(g_rom+0x100,"SEGA",4))return;
    if(!saved_original){
        for(size_t i=0;i<sizeof smooth_records/sizeof *smooth_records;++i)
            memcpy(original+smooth_records[i].data,g_rom+smooth_records[i].offset,smooth_records[i].length);
        saved_original=1;
    }
    const unsigned char *src=wanted?smooth_bytes:original;
    for(size_t i=0;i<sizeof smooth_records/sizeof *smooth_records;++i)
        memcpy(g_rom+smooth_records[i].offset,src+smooth_records[i].data,smooth_records[i].length);
    applied=wanted;
    fprintf(stderr,"[mods] DB1 smooth movement %s\n",wanted?"on":"off");
}
