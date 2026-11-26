/* VBlank status waits, included by step_adapter.c for both games:
 *   MOVE.W $C00004,D0; BTST #3,D0; BNE.S back   (leave VBlank)
 *   MOVE.W $C00004,D0; BTST #3,D0; BEQ.S back   (reach VBlank)
 * DB1: leave at $0774 (its reach loop at $0780 is db1_poll.inc).
 * DB2: leave at $0C06, reach at $0C12.
 * The same bounded batch as DB1's wait loop: every status read still goes
 * through the ordinary bus in order, cycles and instruction counts are those
 * of the unrolled loop, and the engine guard admits only iterations that fit
 * before any scheduler, deliverable interrupt, spin-yield or watchdog boundary. */
typedef struct {
    uint32_t read_pc;
    M68kStepOperation read, test, branch;
    int leave;
} WaitLoop;
#ifdef DYNA_HAS_OVERLAY
extern void db2step_at_000C06(M68kStepContext *);
extern void db2step_at_000C0C(M68kStepContext *);
extern void db2step_at_000C10(M68kStepContext *);
extern void db2step_at_000C12(M68kStepContext *);
extern void db2step_at_000C18(M68kStepContext *);
extern void db2step_at_000C1C(M68kStepContext *);
static const WaitLoop wait_loops[]={
    {0x0c06,db2step_at_000C06,db2step_at_000C0C,db2step_at_000C10,1},
    {0x0c12,db2step_at_000C12,db2step_at_000C18,db2step_at_000C1C,0},
};
#else
extern void db1step_at_000774(M68kStepContext *);
extern void db1step_at_00077A(M68kStepContext *);
extern void db1step_at_00077E(M68kStepContext *);
static const WaitLoop wait_loops[]={
    {0x0774,db1step_at_000774,db1step_at_00077A,db1step_at_00077E,1},
};
#endif
enum { WAIT_LOOPS=sizeof wait_loops/sizeof wait_loops[0] };
static int wait_loop_batches;
static unsigned long wait_tries,wait_nolimit,wait_hits,wait_iters;
static void wait_loop_report(void)
{
    fprintf(stderr,"[wait-poll] tries=%lu nolimit=%lu hits=%lu iterations=%lu\n",
            wait_tries,wait_nolimit,wait_hits,wait_iters);
}

/* The catalog must describe exactly these three instructions at each loop. */
static int wait_entry_matches(uint32_t pc,M68kStepOperation op,const uint16_t *words,
                              unsigned count,unsigned cycles)
{
    const M68kStepEntry *actual=dyna_step_find(&DYNA_STEP_MODULE,pc);
    return actual && actual->execute==op && actual->cycles==cycles &&
           actual->word_count==count && !memcmp(actual->words,words,count*sizeof(words[0]));
}
static int wait_loops_match_catalog(void)
{
    static const uint16_t read[]={0x3039,0x00c0,0x0004},test[]={0x0800,0x0003};
    for(unsigned i=0;i<WAIT_LOOPS;++i) {
        const WaitLoop *w=&wait_loops[i];
        const uint16_t branch[]={(uint16_t)(w->leave?0x66f4:0x67f4)};
        if(!wait_entry_matches(w->read_pc,w->read,read,3,16) ||
           !wait_entry_matches(w->read_pc+6,w->test,test,2,10) ||
           !wait_entry_matches(w->read_pc+10,w->branch,branch,1,10))return 0;
    }
    return 1;
}

static unsigned try_wait_loop_batch(M68kStepContext *ctx,unsigned *cycles)
{
    const WaitLoop *w=NULL;
    for(unsigned i=0;i<WAIT_LOOPS;++i)if(g_cpu.PC==wait_loops[i].read_pc){w=&wait_loops[i];break;}
    if(!w)return 0;
    if((g_cpu.SR&0x8000) || ctx->state.stopped || ctx->state.fault || ctx->fault_escape)return 0;
    const unsigned iteration_cycles=36;
    const uint32_t status_port=0xc00004;
    ++wait_tries;
    unsigned limit=genesis_native_poll_iterations(iteration_cycles,status_port);
    if(!limit){++wait_nolimit;return 0;}
    const uint8_t code[]={0x30,0x39,0x00,0xc0,0x00,0x04,0x08,0x00,0x00,0x03,
                          (uint8_t)(w->leave?0x66:0x67),0xf4};
    const uint8_t *live=cartridge_code_span(NULL,g_cpu.PC,sizeof code);
    if(!live || memcmp(live,code,sizeof code))return 0;

    unsigned iterations=0;
    uint16_t value;
    int taken;
    do {
        value=m68k_read16(status_port);
        ++iterations;
        taken=w->leave?(value&8)!=0:!(value&8);
    } while(taken && iterations<limit);
    /* MOVE.W sets N/Z and clears V/C; BTST then replaces Z with !bit3. */
    unsigned ccr=(value&0x8000?8u:0u)|(!(value&8)?4u:0u);
    uint32_t branch_pc=w->read_pc+10;
    g_cpu.D[0]=(g_cpu.D[0]&0xffff0000u)|value;
    g_cpu.SR=(uint16_t)((g_cpu.SR&~15u)|ccr);
    g_cpu.PC=taken?w->read_pc:branch_pc+2;
    copy_registers(&ctx->state.regs,&g_cpu);
    ctx->state.instruction_pc=branch_pc;
    ctx->state.fault_opcode=w->leave?0x66f4:0x67f4;
    ctx->state.exception_vector=0;
    ctx->charge=taken?10:8;
    *cycles=iteration_cycles*iterations-(taken?0:2);
    ctx->state.cycles+=*cycles;
    ++wait_hits;wait_iters+=iterations;
    unsigned retired=GENESIS_POLL_INSTRUCTIONS*iterations;
    ctx->state.instructions+=retired;
    return retired;
}
