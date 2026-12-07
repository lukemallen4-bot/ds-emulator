// DS Emulator - front end: the window, input, and timing.
// All the actual DS lives in ds::Nds (src/ds/nds.h); this file just feeds
// it buttons, runs it 60 times a second and shows its two screens.
//
//   ds_emulator              open the window, then drag a .nds file onto it
//   ds_emulator game.nds     start a game straight away
//
// Keys:  arrows = D-pad   X = A   Z = B   S = X   A = Y   Q = L   W = R
//        Enter = Start    Right Shift / Backspace = Select
//        Tab = stacked / side-by-side   F11 = fullscreen   Esc = quit
//        F12 = print a debug report (where the CPUs are) to the console
//        Mouse (or the Steam Deck's touchscreen) on the bottom screen = stylus
// Controllers work too (buttons by position, like a real DS).
//
// Saves: game.nds saves to game.sav next to it (written a moment after the
// game saves, and on exit). Same format as melonDS, so .sav files move
// between the two.

#include "ds/nds.h"
#include <SDL.h>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

using ds::Framebuffer;
using ds::SCREEN_H;
using ds::SCREEN_W;

enum class Layout { Stacked, SideBySide };
struct Rects { SDL_Rect top, bottom; };

// Where each DS screen goes in the window, as big as possible with square pixels.
static Rects layout_rects(Layout layout, int win_w, int win_h) {
    int cols = (layout == Layout::SideBySide) ? 2 : 1;
    int rows = (layout == Layout::SideBySide) ? 1 : 2;
    float sx = float(win_w) / float(SCREEN_W * cols);
    float sy = float(win_h) / float(SCREEN_H * rows);
    float s = (sx < sy) ? sx : sy;
    int w = int(SCREEN_W * s), h = int(SCREEN_H * s);
    int x0 = (win_w - w * cols) / 2, y0 = (win_h - h * rows) / 2;
    if (layout == Layout::SideBySide) return { {x0, y0, w, h}, {x0 + w, y0, w, h} };
    return { {x0, y0, w, h}, {x0, y0 + h, w, h} };
}

static std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

// "C:\roms\game.nds" -> "C:\roms\game.sav"
static std::string save_path_for(const std::string& rom_path) {
    size_t slash = rom_path.find_last_of("/\\");
    size_t dot = rom_path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return rom_path + ".sav";
    return rom_path.substr(0, dot) + ".sav";
}

// Keyboard and controller -> DS button bits.
static uint32_t read_buttons(SDL_GameController* pad) {
    const Uint8* k = SDL_GetKeyboardState(nullptr);
    uint32_t b = 0;
    if (k[SDL_SCANCODE_UP]) b |= ds::KeyUp;
    if (k[SDL_SCANCODE_DOWN]) b |= ds::KeyDown;
    if (k[SDL_SCANCODE_LEFT]) b |= ds::KeyLeft;
    if (k[SDL_SCANCODE_RIGHT]) b |= ds::KeyRight;
    if (k[SDL_SCANCODE_X]) b |= ds::KeyA;
    if (k[SDL_SCANCODE_Z]) b |= ds::KeyB;
    if (k[SDL_SCANCODE_S]) b |= ds::KeyX;
    if (k[SDL_SCANCODE_A]) b |= ds::KeyY;
    if (k[SDL_SCANCODE_Q]) b |= ds::KeyL;
    if (k[SDL_SCANCODE_W]) b |= ds::KeyR;
    if (k[SDL_SCANCODE_RETURN]) b |= ds::KeyStart;
    if (k[SDL_SCANCODE_RSHIFT] || k[SDL_SCANCODE_BACKSPACE]) b |= ds::KeySelect;

    if (pad) {
        auto btn = [&](SDL_GameControllerButton x) { return SDL_GameControllerGetButton(pad, x) != 0; };
        // SDL names buttons by Xbox position. The DS has A on the right,
        // B at the bottom, X at the top, Y on the left - map by position.
        if (btn(SDL_CONTROLLER_BUTTON_B)) b |= ds::KeyA;
        if (btn(SDL_CONTROLLER_BUTTON_A)) b |= ds::KeyB;
        if (btn(SDL_CONTROLLER_BUTTON_Y)) b |= ds::KeyX;
        if (btn(SDL_CONTROLLER_BUTTON_X)) b |= ds::KeyY;
        if (btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) b |= ds::KeyL;
        if (btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) b |= ds::KeyR;
        if (btn(SDL_CONTROLLER_BUTTON_START)) b |= ds::KeyStart;
        if (btn(SDL_CONTROLLER_BUTTON_BACK)) b |= ds::KeySelect;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_UP)) b |= ds::KeyUp;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN)) b |= ds::KeyDown;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT)) b |= ds::KeyLeft;
        if (btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) b |= ds::KeyRight;
        const int dead = 16000;  // left stick works as a D-pad too
        int ax = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        int ay = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        if (ax < -dead) b |= ds::KeyLeft;
        if (ax > dead) b |= ds::KeyRight;
        if (ay < -dead) b |= ds::KeyUp;
        if (ay > dead) b |= ds::KeyDown;
    }
    return b;
}

int main(int argc, char** argv) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");  // keep pixels sharp

    SDL_Window* window = SDL_CreateWindow("DS Emulator", SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED, SCREEN_W * 2, SCREEN_H * 4, SDL_WINDOW_RESIZABLE);
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_PRESENTVSYNC);
    if (!window || !renderer) {
        std::printf("Window/renderer failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Texture* tex_top = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);
    SDL_Texture* tex_bottom = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, SCREEN_W, SCREEN_H);

    auto nds = std::make_unique<ds::Nds>();  // big (several MB of RAM): heap, not stack
    bool running_game = false;
    std::string status = "drag a .nds file onto this window";
    std::string save_path;       // where the running game's save goes
    bool save_pending = false;   // the game wrote to its save chip since we last saved

    auto write_save = [&]() {
        if (!save_pending || save_path.empty()) return;
        save_pending = false;
        const std::vector<uint8_t>& data = nds->save_data();
        std::ofstream f(save_path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        if (!f) std::printf("Couldn't write the save file %s\n", save_path.c_str());
    };

    auto load = [&](const std::string& path) {
        write_save();            // don't lose the previous game's save
        std::vector<uint8_t> rom = read_file(path);
        std::string err = rom.empty() ? "couldn't read the file" : nds->load_rom(rom);
        if (err.empty()) {
            running_game = true;
            status = nds->header.title.empty() ? path : nds->header.title;
            std::printf("Loaded %s (%s): ARM9 %u bytes, ARM7 %u bytes\n", path.c_str(),
                        nds->header.game_code.c_str(), nds->header.arm9.size, nds->header.arm7.size);
            save_path = save_path_for(path);
            save_pending = false;
            std::vector<uint8_t> sav = read_file(save_path);
            if (!sav.empty() && !nds->load_save(sav))
                std::printf("%s has a size no save chip has (%zu bytes) - ignoring it\n", save_path.c_str(), sav.size());
            if (!nds->secure_area_note().empty()) std::printf("%s\n", nds->secure_area_note().c_str());
            std::printf("Save chip: %s%s -> %s\n", ds::Nds::save_type_name(nds->save_type()),
                        nds->save_type_guessed() ? " (a guess: unknown game)" : "", save_path.c_str());
        } else {
            status = "can't load: " + err;
            std::printf("Can't load %s: %s\n", path.c_str(), err.c_str());
        }
    };
    if (argc > 1) load(argv[1]);

    SDL_GameController* pad = nullptr;
    Layout layout = Layout::Stacked;
    Rects rects{};               // where the screens were drawn last time (for the mouse)
    bool quit = false;

    // Run the DS at its real speed (59.83 frames a second) whatever the
    // monitor's refresh rate: count real time and run frames to keep up.
    const double frame_seconds = 1.0 / 59.8261;
    const double tick = 1.0 / double(SDL_GetPerformanceFrequency());
    double behind = 0;
    Uint64 last = SDL_GetPerformanceCounter();
    int frames_this_second = 0;
    double second_timer = 0;
    int fps = 0;

    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT: quit = true; break;
            case SDL_DROPFILE:
                load(e.drop.file);
                SDL_free(e.drop.file);
                break;
            case SDL_CONTROLLERDEVICEADDED:
                if (!pad) pad = SDL_GameControllerOpen(e.cdevice.which);
                break;
            case SDL_CONTROLLERDEVICEREMOVED:
                if (pad && e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
                    SDL_GameControllerClose(pad);
                    pad = nullptr;
                }
                break;
            case SDL_KEYDOWN:
                if (e.key.keysym.sym == SDLK_ESCAPE) quit = true;
                if (e.key.keysym.sym == SDLK_TAB)
                    layout = (layout == Layout::Stacked) ? Layout::SideBySide : Layout::Stacked;
                if (e.key.keysym.sym == SDLK_F12 && running_game) {
                    std::printf("%s\n", nds->debug_report().c_str());
                    std::fflush(stdout);
                }
                if (e.key.keysym.sym == SDLK_F11) {
                    bool fs = SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP;
                    SDL_SetWindowFullscreen(window, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                }
                break;
            }
        }

        Uint64 now = SDL_GetPerformanceCounter();
        double elapsed = double(now - last) * tick;
        last = now;
        behind += elapsed;
        if (behind > 0.1) behind = 0.1;  // after a stall, don't try to catch up forever
        if (running_game) {
            nds->set_keys(read_buttons(pad));
            // Stylus: left mouse button held over the bottom screen. (Mouse
            // coordinates are in window units; the screens were placed in
            // renderer pixels, which differ on high-DPI displays.)
            int mx, my, ww, wh, ow, oh;
            Uint32 buttons = SDL_GetMouseState(&mx, &my);
            SDL_GetWindowSize(window, &ww, &wh);
            SDL_GetRendererOutputSize(renderer, &ow, &oh);
            mx = ww ? mx * ow / ww : mx;
            my = wh ? my * oh / wh : my;
            const SDL_Rect& b = rects.bottom;
            bool on_screen = mx >= b.x && my >= b.y && mx < b.x + b.w && my < b.y + b.h;
            if ((buttons & SDL_BUTTON_LMASK) && on_screen && b.w > 0 && b.h > 0)
                nds->set_touch(true, (mx - b.x) * SCREEN_W / b.w, (my - b.y) * SCREEN_H / b.h);
            else
                nds->set_touch(false);
            while (behind >= frame_seconds) {
                nds->run_frame();
                behind -= frame_seconds;
                frames_this_second++;
                if (nds->take_save_changed()) save_pending = true;
                // Ten seconds in and the top screen still switched off? Probably
                // stuck: print a report without being asked.
                if (nds->frame_count == 600 && (nds->top_screen()[0] == 0xFFFFFFFFu)) {
                    std::printf("Still a blank screen after 10 seconds - automatic report:\n%s\n",
                                nds->debug_report().c_str());
                    std::fflush(stdout);
                }
            }
        } else {
            behind = 0;
        }

        second_timer += elapsed;
        if (second_timer >= 1.0) {
            fps = frames_this_second;
            frames_this_second = 0;
            second_timer = 0;
            std::string title = "DS Emulator - " + status;
            if (running_game) title += " - " + std::to_string(fps) + " fps";
            if (!nds->stop_reason.empty()) title += " - STOPPED: " + nds->stop_reason;
            SDL_SetWindowTitle(window, title.c_str());
            write_save();        // at most once a second, and only if the game saved
        }

        int win_w, win_h;
        SDL_GetRendererOutputSize(renderer, &win_w, &win_h);
        Rects r = layout_rects(layout, win_w, win_h);
        rects = r;
        SDL_UpdateTexture(tex_top, nullptr, nds->top_screen().data(), SCREEN_W * 4);
        SDL_UpdateTexture(tex_bottom, nullptr, nds->bottom_screen().data(), SCREEN_W * 4);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, tex_top, nullptr, &r.top);
        SDL_RenderCopy(renderer, tex_bottom, nullptr, &r.bottom);
        SDL_RenderPresent(renderer);  // waits for the monitor's refresh
    }

    write_save();
    if (pad) SDL_GameControllerClose(pad);
    SDL_DestroyTexture(tex_top);
    SDL_DestroyTexture(tex_bottom);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
