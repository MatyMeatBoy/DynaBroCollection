/* Full-screen status text for the unattended diagnostic. Exits by itself.
 * Usage: DynaDiagScreen blue|green|red SECONDS [LINE...] */
#include <SDL2/SDL.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* 5x7 glyphs, one byte per row, bit 4 is the left column. */
static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/-";
static const unsigned char glyphs[][7] = {
    {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31},{31,16,16,30,16,16,16},{14,17,16,23,17,17,15},{17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14},{7,2,2,2,2,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},{30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,27,17},{17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
    {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2},{31,16,30,1,1,17,14},{6,8,16,30,17,17,14},{31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14},{14,17,17,15,1,2,12},
    {1,1,2,4,8,16,16},{0,0,0,31,0,0,0}
};

static void text(SDL_Renderer *r, const char *line, int width, int y, int scale)
{
    int length = (int)strlen(line);
    while (scale > 1 && length * 6 * scale > width - 16) --scale;
    int x = (width - length * 6 * scale) / 2;
    for (int i = 0; i < length; ++i, x += 6 * scale) {
        const char *at = strchr(letters, toupper((unsigned char)line[i]));
        if (!line[i] || !at) continue;
        for (int row = 0; row < 7; ++row)
            for (int column = 0; column < 5; ++column)
                if (glyphs[at - letters][row] & (16 >> column)) {
                    SDL_Rect dot = {x + column * scale, y + row * scale, scale, scale};
                    SDL_RenderFillRect(r, &dot);
                }
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    int seconds = atoi(argv[2]);
    if (seconds < 0 || seconds > 60) return 2;
    if (SDL_Init(SDL_INIT_VIDEO)) return 1;
    SDL_Window *window = SDL_CreateWindow("diag", 0, 0, 640, 480, SDL_WINDOW_FULLSCREEN_DESKTOP);
    SDL_Renderer *renderer = window ? SDL_CreateRenderer(window, -1, 0) : NULL;
    if (!renderer) { SDL_Quit(); return 1; }
    SDL_ShowCursor(SDL_DISABLE);
    int width = 640, height = 480;
    SDL_GetRendererOutputSize(renderer, &width, &height);
    Uint32 start = SDL_GetTicks();
    do {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {}
        if (!strcmp(argv[1], "green")) SDL_SetRenderDrawColor(renderer, 0, 110, 30, 255);
        else if (!strcmp(argv[1], "red")) SDL_SetRenderDrawColor(renderer, 150, 20, 20, 255);
        else SDL_SetRenderDrawColor(renderer, 15, 30, 90, 255);
        SDL_RenderClear(renderer);
        SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
        int y = height / 2 - (argc - 3) * 40;
        for (int i = 3; i < argc; ++i, y += 80) text(renderer, argv[i], width, y, 8);
        SDL_RenderPresent(renderer);
        SDL_Delay(100);
    } while (SDL_GetTicks() - start < (Uint32)seconds * 1000u);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
