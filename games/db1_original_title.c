#include "db1_original_title.h"
#include "db1_title_art.h"
#include "engine_pool.h"
#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
int db1_original_title_active(const GVDP *vdp,int english,int enhanced){
    return vdp && english && !enhanced && db1_title_art_identified(vdp) &&
           db1_title_art_logo_ready();
}
typedef struct {const GVDP *vdp;uint32_t *pixels;int stride;} TitleRows;
static void title_rows(void *context,int begin,int end){
    const TitleRows *job=(const TitleRows *)context;
    for(int line=24+begin;line<24+end;line++)
        db1_title_art_row(job->vdp,line,job->pixels+(size_t)line*job->stride+48,224,-48,1);
}
/* DYNA_TITLE_ART_THREADS=1 opts into the worker pool (default serial). Every row reads only the
 * finished frame's VDP and the immutable art, and writes its own output row. */
static int title_parallel(void){
    static int enabled=-1;
    if(enabled<0){const char *e=getenv("DYNA_TITLE_ART_THREADS");enabled=e&&*e&&strcmp(e,"0");}
    return enabled;
}
int db1_original_title_render(const GVDP *vdp,uint32_t *pixels,int width,int height,
                              int pitch,int english,int enhanced){
    if(!pixels || width!=320 || height!=224 || pitch<320*4 || pitch>INT_MAX/224 || pitch%4 ||
       !db1_original_title_active(vdp,english,enhanced))return 0;
    /* Original backing has no canvas shift or generated vertical bands. */
    db1_title_art_geometry(224,0,224);
    /* Process only the logo region. The negative origin preserves native X. */
    TitleRows job={vdp,pixels,pitch/4};
    if(title_parallel())genesis_pool_for(120,8,title_rows,&job);
    else title_rows(&job,0,120);
    return 1;
}
