#pragma once
#include "m68k_step.h"
M68kStepResult dyna_step_cached(M68kStepContext *context,const M68kStepModule *module);
void dyna_step_cache_clear(void);
/* The same bounded cache without execution. The caller still owns every live
 * opcode/extension comparison. */
const M68kStepEntry *dyna_step_find(const M68kStepModule *module,uint32_t pc);
