/* RetroAchievements address map: Genesis Plus GX layout. */
#include "ra_session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    static uint8_t ram[0x10000], sram[0x4000];
    uint8_t out[8];
    for (unsigned i = 0; i < sizeof ram; ++i) ram[i] = (uint8_t)(i * 7u);
    for (unsigned i = 0; i < sizeof sram; ++i) sram[i] = (uint8_t)(0xA0u + i);

    /* 68K byte $FF0000 is RA 0x000001, $FF0001 is RA 0x000000. */
    assert(dyna_ra_session_read(0, out, 4, ram, sram, 0x200001, 0x4000) == 4);
    assert(out[0] == ram[1] && out[1] == ram[0] && out[2] == ram[3] && out[3] == ram[2]);
    /* A 68K word $1234 at $FF0100 reads as little-endian 16-bit 0x1234. */
    ram[0x100] = 0x12; ram[0x101] = 0x34;
    assert(dyna_ra_session_read(0x100, out, 2, ram, sram, 0, 0) == 2);
    assert(out[0] == 0x34 && out[1] == 0x12);
    /* Last RAM byte, then the cartridge window. */
    assert(dyna_ra_session_read(0xFFFF, out, 1, ram, sram, 0, 0) == 1 && out[0] == ram[0xFFFE]);
    /* Cartridge RAM: RA 0x010000 + (cart & 0xFFFF); bus range starts at $200001. */
    assert(dyna_ra_session_read(0x10001, out, 2, ram, sram, 0x200001, 0x4000) == 2);
    assert(out[0] == sram[0] && out[1] == sram[1]);
    assert(dyna_ra_session_read(0x10000, out, 1, ram, sram, 0x200001, 0x4000) == 1 && out[0] == 0);
    /* No cartridge RAM: zeros, still inside the region. */
    assert(dyna_ra_session_read(0x10010, out, 1, ram, NULL, 0, 0) == 1 && out[0] == 0);
    /* Beyond the map. */
    assert(dyna_ra_session_read(0x1FFFF, out, 4, ram, sram, 0x200001, 0x4000) == 1);
    assert(dyna_ra_session_read(0x20000, out, 4, ram, sram, 0x200001, 0x4000) == 0);
    puts("ra_session map ok");
    return 0;
}
