/* Bounded descriptor lookup only. Every hit still uses the ordinary live
 * opcode/extension guards, bus helpers, exceptions and cycle accounting. */
#include "step_lookup.h"
#include <string.h>
#include <stdlib.h>
#if defined(DYNA_DB1_REGISTER_EXPERIMENT)
#include "db1step.h"
#include "db1jp.h"
#include "db1_register_bitmap.h"
#endif
typedef struct {
    const M68kStepModule *module;
    const M68kStepEntry *entry;
    uint32_t pc;
#if defined(DYNA_DB1_REGISTER_EXPERIMENT)
    int register_only;
#endif
} Slot;
static Slot slots[1024]; /* One native execution thread; immutable modules. */
_Static_assert(sizeof slots<=32768,"Lookup cache must remain bounded");
/* Direct tables map PCs to immutable module descriptors only, so they stay
 * valid across language patches; live code words are still compared. */
void dyna_step_cache_clear(void){memset(slots,0,sizeof slots);}

static M68kStepResult execute_slot(M68kStepContext *context, const Slot *slot)
{
    if (!slot->entry) return M68K_STEP_MISS;
#if defined(DYNA_DB1_REGISTER_EXPERIMENT)
    if (slot->register_only) {
        M68kStepResult result = m68k_step_execute_register(context, slot->entry);
        if (result != M68K_STEP_MISS) return result;
    }
#endif
    return m68k_step_execute(context, slot->entry);
}

#if defined(DYNA_DB1_REGISTER_EXPERIMENT)
static int register_only(const M68kStepModule *module, size_t index)
{
    const uint8_t *bits;
    if (module == &db1step_module && module->count == db1step_pure_count)
        bits = db1step_pure_bits;
    else if (module == &db1jp_module && module->count == db1jp_pure_count)
        bits = db1jp_pure_bits;
    else
        return 0;
    return (bits[index / 8] >> (index % 8)) & 1;
}
#endif

#if !defined(DYNA_DB1_REGISTER_EXPERIMENT)
/* Direct descriptor tables: one pointer per even guest PC up to the module's
 * last entry, filled lazily from the same binary search. A hit is the same
 * entry the bounded cache would return; absent PCs keep a shared sentinel.
 * Memory: 2 bytes of table per byte of covered guest code (DB1 ~2 MiB). */
static const M68kStepEntry absent_entry;
typedef struct { const M68kStepModule *module; const M68kStepEntry **table; uint32_t limit; } Direct;
static Direct directs[8];
static const M68kStepEntry *search(const M68kStepModule *module,uint32_t pc)
{
    size_t low=0,high=module->count;
    while(low<high) {
        size_t mid=low+(high-low)/2;
        const M68kStepEntry *entry=&module->entries[mid];
        if(entry->pc<pc)low=mid+1;
        else if(entry->pc>pc)high=mid;
        else return entry;
    }
    return NULL;
}
static Direct *direct_for(const M68kStepModule *module)
{
    for(size_t i=0;i<sizeof directs/sizeof directs[0];++i) {
        if(directs[i].module==module)return &directs[i];
        if(!directs[i].module) {
            uint32_t last=module->count?module->entries[module->count-1].pc:0;
            if(last>=0x1000000u)return NULL;
            uint32_t limit=(last>>1)+1u;
            const M68kStepEntry **table=calloc(limit,sizeof *table);
            if(!table)return NULL;
            directs[i]=(Direct){module,table,limit};
            return &directs[i];
        }
    }
    return NULL;
}
static inline const M68kStepEntry *direct_find(const M68kStepModule *module,uint32_t pc,int *ok)
{
    static const M68kStepModule *last_module; static Direct *last;
    Direct *d=module==last_module?last:direct_for(module);
    if(!d){*ok=0;return NULL;}
    last_module=module;last=d;*ok=1;
    if((pc&1u) || (pc>>1)>=d->limit)return NULL;
    const M68kStepEntry *e=d->table[pc>>1];
    if(!e){e=search(module,pc);d->table[pc>>1]=e?e:&absent_entry;return e;}
    return e==&absent_entry?NULL:e;
}
#endif

static inline const Slot *find_slot(const M68kStepModule *module,uint32_t pc) {
    Slot *slot=&slots[((pc>>1)^((uintptr_t)module>>4))&1023u];
    if(slot->module==module&&slot->pc==pc)
        return slot;
    size_t low=0,high=module->count;
    while(low<high) {
        size_t mid=low+(high-low)/2;
        const M68kStepEntry *entry=&module->entries[mid];
        if(entry->pc<pc)low=mid+1;
        else if(entry->pc>pc)high=mid;
        else {
            slot->module=module;slot->entry=entry;slot->pc=pc;
#if defined(DYNA_DB1_REGISTER_EXPERIMENT)
            slot->register_only=register_only(module,mid);
#endif
            return slot;
        }
    }
    /* Cache an absent descriptor, never a live opcode/extension guard miss. */
    *slot=(Slot){.module=module,.pc=pc};
    return slot;
}

M68kStepResult dyna_step_cached(M68kStepContext *context,const M68kStepModule *module) {
    if(!module||!module->entries)return M68K_STEP_MISS;
#if !defined(DYNA_DB1_REGISTER_EXPERIMENT)
    int ok; const M68kStepEntry *entry=direct_find(module,context->state.regs.PC,&ok);
    if(ok)return entry?m68k_step_execute(context,entry):M68K_STEP_MISS;
#endif
    return execute_slot(context,find_slot(module,context->state.regs.PC));
}

const M68kStepEntry *dyna_step_find(const M68kStepModule *module,uint32_t pc) {
    if(!module||!module->entries)return NULL;
#if !defined(DYNA_DB1_REGISTER_EXPERIMENT)
    int ok; const M68kStepEntry *entry=direct_find(module,pc,&ok);
    if(ok)return entry;
#endif
    return find_slot(module,pc)->entry;
}
