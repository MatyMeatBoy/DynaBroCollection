/* DB1 wait loops, shared by step_adapter.c and tests/db1_poll_test.c. The
 * includer provides g_cpu, the generated operations, m68k_read8/16,
 * copy_registers, cartridge_code_span, the module catalogs and the engine's
 * genesis_native_poll_* guards. */
static void vdp_poll_tail(M68kStepContext *ctx)
{
    db1step_at_000786(ctx);
    db1step_at_00078A(ctx);
}

static void ram_poll_tail(M68kStepContext *ctx)
{
    db1step_at_0028DE(ctx);
    db1step_at_0028E2(ctx);
}

static const M68kStepEntry vdp_poll_read = {0x0780, {0x3039,0x00c0,0x0004}, 3,16,db1step_at_000780};
static const M68kStepEntry vdp_poll_test = {0x0786, {0x0800,0x0003}, 2,10,db1step_at_000786};
static const M68kStepEntry vdp_poll_branch = {0x078a, {0x67f4}, 1,10,db1step_at_00078A};
static const M68kStepEntry ram_poll_read = {0x28da, {0x102d,0x0018}, 2,12,db1step_at_0028DA};
static const M68kStepEntry ram_poll_test = {0x28de, {0x0c00,0x0001}, 2,8,db1step_at_0028DE};
static const M68kStepEntry ram_poll_branch = {0x28e2, {0x65f6}, 1,10,db1step_at_0028E2};
static const M68kStepEntry *const vdp_poll_entries[] = {&vdp_poll_test, &vdp_poll_branch};
static const M68kStepEntry *const ram_poll_entries[] = {&ram_poll_test, &ram_poll_branch};
static const M68kStepFlowSpan vdp_poll = {vdp_poll_entries,vdp_poll_tail,2,20};
static const M68kStepFlowSpan ram_poll = {ram_poll_entries,ram_poll_tail,2,18};

static const M68kStepEntry *poll_entry(const M68kStepModule *module, uint32_t pc)
{
    size_t low=0, high=module->count;
    while (low<high) {
        size_t middle=low+(high-low)/2;
        const M68kStepEntry *entry=&module->entries[middle];
        if (entry->pc==pc) return entry;
        if (entry->pc<pc) low=middle+1;
        else high=middle;
    }
    return NULL;
}

static int poll_entry_matches_catalog(const M68kStepEntry *expected)
{
    const M68kStepEntry *actual=poll_entry(&DYNA_STEP_MODULE,expected->pc);
    return actual && !poll_entry(&db1jp_module,expected->pc) &&
           actual->execute==expected->execute && actual->cycles==expected->cycles &&
           actual->word_count==expected->word_count &&
           !memcmp(actual->words,expected->words,expected->word_count*sizeof(expected->words[0]));
}

static int poll_tail_matches_catalog(const M68kStepFlowSpan *tail)
{
    for (unsigned i=0; i<tail->count; ++i)
        if (!poll_entry_matches_catalog(tail->entries[i])) return 0;
    return 1;
}

static unsigned retire_poll_batch(M68kStepContext *ctx,const M68kStepEntry *branch,
                                  unsigned iterations,unsigned iteration_cycles,
                                  int taken,unsigned *cycles)
{
    copy_registers(&ctx->state.regs,&g_cpu);
    ctx->state.instruction_pc=branch->pc;
    ctx->state.fault_opcode=branch->words[0];
    ctx->state.exception_vector=0;
    ctx->charge=taken?10:8;
    *cycles=iteration_cycles*iterations-(taken?0:2);
    ctx->state.cycles+=*cycles;
    unsigned retired=GENESIS_POLL_INSTRUCTIONS*iterations;
    ctx->state.instructions+=retired;
    return retired;
}

static unsigned try_ram_poll_batch(M68kStepContext *ctx, unsigned *cycles)
{
    static const uint8_t code[]={0x10,0x2d,0x00,0x18,0x0c,0x00,0x00,0x01,0x65,0xf6};
    if (g_cpu.PC!=ram_poll_read.pc || (g_cpu.SR&0x8000) ||
        ctx->state.stopped || ctx->state.fault || ctx->fault_escape) return 0;
    uint32_t address=(g_cpu.A[5]+24u)&0xffffffu;
    if (address<0xff0000u) return 0;
    const unsigned iteration_cycles=30;
    unsigned limit=genesis_native_poll_iterations(iteration_cycles,0);
    if (!limit) return 0;
    const uint8_t *live=cartridge_code_span(NULL,g_cpu.PC,sizeof code);
    if (!live || memcmp(live,code,sizeof code)) return 0;

    /* MOVE.B (24,A5),D0; CMP.B #1,D0; BCS.S back. Every read still
     * uses the ordinary bus and keeps its watchdog and history event. */
    unsigned iterations=0;
    uint8_t value;
    do {
        value=m68k_read8(address);
        ++iterations;
    } while (!value && iterations<limit);
    uint8_t difference=(uint8_t)(value-1);
    unsigned ccr=(!value?1u:0u)|(value==0x80?2u:0u)|
                 (!difference?4u:0u)|(difference&0x80?8u:0u);
    g_cpu.D[0]=(g_cpu.D[0]&0xffffff00u)|value;
    g_cpu.SR=(uint16_t)((g_cpu.SR&~15u)|ccr);
    g_cpu.PC=value?ram_poll_branch.pc+2:ram_poll_read.pc;
    return retire_poll_batch(ctx,&ram_poll_branch,iterations,iteration_cycles,!value,cycles);
}

static unsigned try_vdp_poll_batch(M68kStepContext *ctx, unsigned *cycles)
{
    static const uint8_t code[]={0x30,0x39,0x00,0xc0,0x00,0x04,0x08,0x00,0x00,0x03,0x67,0xf4};
    if (g_cpu.PC!=vdp_poll_read.pc || (g_cpu.SR&0x8000) ||
        ctx->state.stopped || ctx->state.fault || ctx->fault_escape) return 0;
    const unsigned iteration_cycles=36;
    const uint32_t status_port=0xc00004;
    unsigned limit=genesis_native_poll_iterations(iteration_cycles,status_port);
    if (!limit) return 0;
    const uint8_t *live=cartridge_code_span(NULL,g_cpu.PC,sizeof code);
    if (!live || memcmp(live,code,sizeof code)) return 0;

    /* MOVE.W status,D0; BTST #3,D0; BEQ.S back. Do not combine the
     * status reads: each advances the VDP control-port side effects. */
    unsigned iterations=0;
    uint16_t value;
    do {
        value=m68k_read16(status_port);
        ++iterations;
    } while (!(value&8) && iterations<limit);
    int taken=!(value&8);
    g_cpu.D[0]=(g_cpu.D[0]&0xffff0000u)|value;
    g_cpu.SR=(uint16_t)((g_cpu.SR&~15u)|(taken?4u:0u)|(value&0x8000?8u:0u));
    g_cpu.PC=taken?vdp_poll_read.pc:vdp_poll_branch.pc+2;
    return retire_poll_batch(ctx,&vdp_poll_branch,iterations,iteration_cycles,taken,cycles);
}

/* Both tails follow an ordinary bus read and touch only CCR/PC. The four
 * addresses have no game observer or alternate Japanese catalog entry. */
static int try_poll_tail(M68kStepContext *ctx, unsigned *cycles)
{
    const M68kStepFlowSpan *span;
    switch (g_cpu.PC) {
    case 0x0786: span=&vdp_poll; break;
    case 0x28de: span=&ram_poll; break;
    default: return 0;
    }
    if (!genesis_native_poll_tail_ready(span->cycles)) return 0;
    copy_registers(&ctx->state.regs,&g_cpu);
    uint64_t before=ctx->state.cycles;
    if (m68k_step_execute_flow_span(ctx,span,span->cycles)!=M68K_STEP_OK) return 0;
    copy_registers(&g_cpu,&ctx->state.regs);
    *cycles=(unsigned)(ctx->state.cycles-before);
    return 1;
}
