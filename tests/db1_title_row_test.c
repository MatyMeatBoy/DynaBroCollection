/* The title background row compositor must equal the per-pixel sampler for
 * every live VDP state the title signature admits. */
#include "../games/db1_title_art.c"
#include <assert.h>
static GVDP v;
static uint32_t seed = 0x9e3779b9u;
static uint32_t random32(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
int main(void)
{
    db1_scenes_observe(0x1c9ce);
    db1_title_art_geometry(224, 0, 224);
    unsigned long long pixels = 0;
    for (unsigned trial = 0; trial < 3000; ++trial) {
        for (size_t n = 0; n < sizeof v.vram; ++n) v.vram[n] = (uint8_t)random32();
        for (size_t n = 0; n < 64; ++n) v.cram[n] = (uint16_t)(random32() & 0x0eee);
        for (size_t n = 0; n < sizeof v.vsram / sizeof v.vsram[0]; ++n) v.vsram[n] = (uint16_t)random32();
        for (unsigned n = 0; n < 24; ++n) v.reg[n] = (uint8_t)random32();
        v.reg[16] = 1; v.reg[1] |= 64; v.reg[12] &= (uint8_t)~6u;
        for (unsigned sample = 0; sample < 8; ++sample) {
            int line = sample < 2 ? (int)sample * 223 : (int)(random32() % 224);
            uint32_t row[224];
            original_background_row(&v, line, row);
            for (int x = 0; x < 224; ++x, ++pixels)
                assert(row[x] == db1_title_art_background_pixel(&v, 48 + x, line));
        }
    }
    printf("db1 title row differential: %llu pixels identical\n", pixels);
    return 0;
}
