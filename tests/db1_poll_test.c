/* Differential contract for the DB1 wait-loop batches and tails: the batched
 * path must leave exactly the registers, retirement diagnostics, cycles and
 * bus reads of the generated operations executed one at a time. */
#include "m68k_step.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static M68kStepRegisters g_cpu;
static M68kStepContext main_cpu;
extern void db1step_at_000780(M68kStepContext *);
extern void db1step_at_000786(M68kStepContext *);
extern void db1step_at_00078A(M68kStepContext *);
extern void db1step_at_0028DA(M68kStepContext *);
extern void db1step_at_0028DE(M68kStepContext *);
extern void db1step_at_0028E2(M68kStepContext *);
static const M68kStepModule db1step_module, db1jp_module;
#define DYNA_STEP_MODULE db1step_module

/* One scripted device: every read consumes the next value and is logged. */
static uint16_t script[64];
static uint32_t log_address[64];
static unsigned reads;
static uint16_t device_read(uint32_t address)
{
    assert(reads < 64);
    log_address[reads] = address;
    return script[reads++];
}
static uint8_t m68k_read8(uint32_t a) { return (uint8_t)device_read(a); }
static uint16_t m68k_read16(uint32_t a) { return device_read(a); }

static void copy_registers(void *to, const void *from) { memcpy(to, from, sizeof(g_cpu)); }
static const uint8_t vdp_code[] = {0x30,0x39,0x00,0xc0,0x00,0x04,0x08,0x00,0x00,0x03,0x67,0xf4};
static const uint8_t ram_code[] = {0x10,0x2d,0x00,0x18,0x0c,0x00,0x00,0x01,0x65,0xf6};
static const uint8_t *cartridge_code_span(void *user, uint32_t address, size_t length)
{
    (void)user;
    if (address >= 0x780 && address + length <= 0x780 + sizeof vdp_code) return vdp_code + (address - 0x780);
    if (address >= 0x28da && address + length <= 0x28da + sizeof ram_code) return ram_code + (address - 0x28da);
    return NULL;
}
enum { GENESIS_POLL_INSTRUCTIONS = 3 };
static unsigned poll_limit;
static unsigned genesis_native_poll_iterations(unsigned cycles, uint32_t spin)
{ (void)cycles; (void)spin; return poll_limit; }
static int genesis_native_poll_tail_ready(unsigned cycles) { (void)cycles; return 1; }

#include "db1_poll.inc"

static M68kStepBusResult bus_read8(void *u, uint32_t a, uint8_t *v)
{ (void)u; *v = m68k_read8(a); return M68K_BUS_OK; }
static M68kStepBusResult bus_read16(void *u, uint32_t a, uint16_t *v)
{ (void)u; *v = m68k_read16(a); return M68K_BUS_OK; }
static M68kStepBusResult bus_fetch16(void *u, uint32_t a, uint16_t *v)
{
    (void)u;
    const uint8_t *p = cartridge_code_span(NULL, a, 2);
    assert(p); *v = (uint16_t)((p[0] << 8) | p[1]); return M68K_BUS_OK;
}
static const M68kStepBus test_bus = {.read8 = bus_read8, .read16 = bus_read16, .fetch16 = bus_fetch16};

static uint32_t seed = 0x12345678u;
static uint32_t random32(void)
{ seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

static void same_context(const M68kStepContext *a, const M68kStepContext *b)
{
    assert(!memcmp(&a->state.regs, &b->state.regs, sizeof a->state.regs));
    assert(a->state.instruction_pc == b->state.instruction_pc);
    assert(a->state.fault_opcode == b->state.fault_opcode);
    assert(a->state.exception_vector == b->state.exception_vector);
    assert(a->state.cycles == b->state.cycles);
    assert(a->state.instructions == b->state.instructions);
    assert(a->charge == b->charge);
}

int main(void)
{
    unsigned long batches[2] = {0}, tails = 0;
    for (unsigned trial = 0; trial < 400000; ++trial) {
        int vdp = trial & 1;
        M68kStepRegisters start;
        for (size_t n = 0; n < sizeof start; ++n) ((uint8_t *)&start)[n] = (uint8_t)random32();
        start.PC = vdp ? 0x780 : 0x28da;
        start.SR &= 0x271f;
        start.A[5] = 0xff0000u | (random32() & 0xffe0u);
        /* Mostly keep waiting, with every flag-relevant value now and then. */
        for (unsigned n = 0; n < 64; ++n) {
            uint16_t value = (uint16_t)random32();
            if (random32() % 4) value = vdp ? (uint16_t)(value & ~8u) : (uint16_t)(value & 0xff00u);
            else if (!vdp && random32() % 2) value = (uint16_t)((value & 0xff00u) | (random32() % 4 ? 0x80 : 1));
            script[n] = value;
        }
        static const unsigned limits[] = {2, 4, 8};
        poll_limit = limits[random32() % 3];

        m68k_step_init(&main_cpu, &test_bus, NULL);
        assert(m68k_step_code_span(&main_cpu, cartridge_code_span));
        main_cpu.state.cycles = random32();
        main_cpu.state.instructions = random32();
        M68kStepContext reference = main_cpu;
        g_cpu = start; reads = 0;
        unsigned cycles = 0;
        unsigned retired = vdp ? try_vdp_poll_batch(&main_cpu, &cycles) : try_ram_poll_batch(&main_cpu, &cycles);
        assert(retired && retired % 3 == 0 && retired / 3 <= poll_limit);
        unsigned batch_reads = reads;
        uint32_t batch_log[64]; memcpy(batch_log, log_address, sizeof batch_log);
        M68kStepRegisters batch_cpu = g_cpu;

        reads = 0;
        reference.state.regs = start;
        const M68kStepEntry *entries[3] = {
            vdp ? &vdp_poll_read : &ram_poll_read, vdp ? &vdp_poll_test : &ram_poll_test,
            vdp ? &vdp_poll_branch : &ram_poll_branch};
        uint64_t before = reference.state.cycles;
        for (unsigned n = 0; n < retired; ++n)
            assert(m68k_step_execute(&reference, entries[n % 3]) == M68K_STEP_OK);
        assert(reads == batch_reads && !memcmp(batch_log, log_address, reads * sizeof *batch_log));
        assert(reference.state.cycles - before == cycles);
        assert(!memcmp(&batch_cpu, &reference.state.regs, sizeof batch_cpu));
        same_context(&main_cpu, &reference);
        /* The batch stops only on the exit value or the engine limit. */
        assert(retired / 3 == poll_limit || reference.state.regs.PC != start.PC);
        batches[vdp]++;

        /* Tail: the two instructions after an ordinary read. */
        g_cpu = start; g_cpu.PC = vdp ? 0x786 : 0x28de;
        reference = main_cpu; reference.state.regs = g_cpu;
        M68kStepRegisters tail_start = g_cpu;
        assert(try_poll_tail(&main_cpu, &cycles) == 1);
        before = reference.state.cycles;
        (void)tail_start;
        assert(m68k_step_execute(&reference, entries[1]) == M68K_STEP_OK);
        assert(m68k_step_execute(&reference, entries[2]) == M68K_STEP_OK);
        assert(reference.state.cycles - before == cycles);
        assert(!memcmp(&g_cpu, &reference.state.regs, sizeof g_cpu));
        same_context(&main_cpu, &reference);
        tails++;
    }
    /* Refusals leave no trace: trace bit, no budget, stack-relative non-RAM. */
    g_cpu.PC = 0x28da; g_cpu.A[5] = 0x1000; poll_limit = 8; reads = 0;
    unsigned cycles = 0;
    assert(!try_ram_poll_batch(&main_cpu, &cycles) && !reads);
    g_cpu.A[5] = 0xff0000; g_cpu.SR = 0x8000;
    assert(!try_ram_poll_batch(&main_cpu, &cycles) && !reads);
    g_cpu.SR = 0; poll_limit = 0;
    assert(!try_ram_poll_batch(&main_cpu, &cycles) && !reads);
    g_cpu.PC = 0x780;
    assert(!try_vdp_poll_batch(&main_cpu, &cycles) && !reads);
    printf("db1 poll differential: %lu ram batches, %lu vdp batches, %lu tails identical\n",
           batches[0], batches[1], tails);
    return 0;
}
