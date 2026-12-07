// DS Emulator - Step 0: "hello window"
// Opens a window with the DS's two 256x192 screens, stacked (like the real DS)
// or side by side (better fit for the Steam Deck). No emulation yet - this just
// proves the toolchain, SDL2, the screen layout, and touch/mouse mapping work.
//
// Controls:  L = toggle layout   F11 = fullscreen   Esc = quit
//            Click/drag on the bottom screen = "stylus" (draws dots)

#include <SDL.h>
#include <array>
#include <cstdint>
#include <cstdio>

constexpr int SCREEN_W = 256;   // each DS screen is 256x192 pixels
constexpr int SCREEN_H = 192;

// A framebuffer is just an array of pixels, 0xAARRGGBB. The real emulator's
// graphics chips will write into these two buffers every frame.
using Framebuffer = std::array<uint32_t, SCREEN_W * SCREEN_H>;

enum class Layout { Stacked, SideBySide };

struct Rects { SDL_Rect top, bottom; };

// Work out where each DS screen goes inside the window, as big as possible
// while keeping the pixels square.
Rects layout_rects(Layout layout, int win_w, int win_h) {
    int cols = (layout == Layout::SideBySide) ? 2 : 1;
    int rows = (layout == Layout::SideBySide) ? 1 : 2;
    float sx = float(win_w) / (SCREEN_W * cols);
    float sy = float(win_h) / (SCREEN_H * rows);
    float s = (sx < sy) ? sx : sy;
    int w = int(SCREEN_W * s), h = int(SCREEN_H * s);
    int total_w = w * cols, total_h = h * rows;
    int x0 = (win_w - total_w) / 2, y0 = (win_h - total_h) / 2;
    if (layout == Layout::SideBySide)
        return { {x0, y0, w, h}, {x0 + w, y0, w, h} };
    return { {x0, y0, w, h}, {x0, y0 + h, w, h} };
}

// Fill the top screen with a test gradient so we can see it's alive.
void draw_test_pattern(Framebuffer& fb, uint32_t frame) {
    for (int y = 0; y < SCREEN_H; y++)
        for (int x = 0; x < SCREEN_W; x++) {
            uint8_t r = uint8_t(x + frame), g = uint8_t(y * 256 / SCREEN_H), b = 160;
            fb[y * SCREEN_W + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
}

int main(int, char**) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");   // keep pixels sharp when scaled

    Layout layout = Layout::Stacked;
    SDL_Window* window = SDL_CreateWindow("DS Emulator - hello window",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, SCREEN_W * 2, SCREEN_H * 4,
        SDL_WINDOW_RESIZABLE);
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1,
        SDL_RENDERER_PRESENTVSYNC);   // GPU if available, software otherwise
    if (!window || !renderer) {
        std::printf("Window/renderer failed: %s\n", SDL_GetError());
        return 1;
    }

    // One GPU texture per DS screen; we upload the framebuffers to them each frame.
    SDL_Texture* tex_top = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
    SDL_Texture* tex_bottom = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);

    static Framebuffer top{}, bottom{};
    bottom.fill(0xFF202020);

    bool running = true, touching = false;
    uint32_t frame = 0;
    while (running) {
        int win_w, win_h;
        SDL_GetRendererOutputSize(renderer, &win_w, &win_h);
        Rects r = layout_rects(layout, win_w, win_h);

        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            else if (e.type == SDL_KEYDOWN) {
                switch (e.key.keysym.sym) {
                case SDLK_ESCAPE: running = false; break;
                case SDLK_l:
                    layout = (layout == Layout::Stacked) ? Layout::SideBySide : Layout::Stacked;
                    break;
                case SDLK_F11: {
                    bool fs = SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP;
                    SDL_SetWindowFullscreen(window, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                    break;
                }
                case SDLK_c: bottom.fill(0xFF202020); break;
                }
            }
            else if (e.type == SDL_MOUSEBUTTONDOWN) touching = true;
            else if (e.type == SDL_MOUSEBUTTONUP) touching = false;
        }

        // Touch: convert the mouse position in the window to a DS pixel (0-255, 0-191)
        // on the bottom screen. The real emulator hands this to the touchscreen chip.
        if (touching) {
            int mx, my;
            SDL_GetMouseState(&mx, &my);
            float sx = float(win_w), sy = float(win_h);
            int ww, wh; SDL_GetWindowSize(window, &ww, &wh);
            mx = int(mx * sx / ww); my = int(my * sy / wh);   // handle high-DPI screens
            SDL_Point p{mx, my};
            if (SDL_PointInRect(&p, &r.bottom)) {
                int tx = (mx - r.bottom.x) * SCREEN_W / r.bottom.w;
                int ty = (my - r.bottom.y) * SCREEN_H / r.bottom.h;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int x = tx + dx, y = ty + dy;
                        if (x >= 0 && x < SCREEN_W && y >= 0 && y < SCREEN_H)
                            bottom[y * SCREEN_W + x] = 0xFF5AC878;
                    }
                char title[96];
                std::snprintf(title, sizeof title, "DS Emulator - touch at (%d, %d)", tx, ty);
                SDL_SetWindowTitle(window, title);
            }
        }

        draw_test_pattern(top, frame++);

        SDL_UpdateTexture(tex_top, nullptr, top.data(), SCREEN_W * 4);
        SDL_UpdateTexture(tex_bottom, nullptr, bottom.data(), SCREEN_W * 4);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, tex_top, nullptr, &r.top);
        SDL_RenderCopy(renderer, tex_bottom, nullptr, &r.bottom);
        SDL_RenderPresent(renderer);   // vsync paces this to the monitor (~60 fps)
    }

    SDL_DestroyTexture(tex_top);
    SDL_DestroyTexture(tex_bottom);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
