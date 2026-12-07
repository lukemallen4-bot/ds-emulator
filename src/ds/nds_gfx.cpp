// The 2D graphics engines (Step 4a). Each screen line is built from up to
// four background layers and up to 128 sprites, then mixed by priority:
//
//   backgrounds - maps of 8x8 tiles ("text"), or rotated/scaled maps
//                 ("affine"), or plain bitmaps ("extended")
//   sprites     - movable tiles-based objects (OAM: 128 entries x 8 bytes)
//
// Engine A (main) and B (sub) work the same way; A has a few extras (3D,
// VRAM display). Colours are 15-bit BGR555 until the very end.
// Reference: GBATEK "DS Video" chapters.

#include "ds/nds.h"
#include <cstring>

namespace ds {

namespace {

constexpr uint16_t TRANSPARENT = 0x8000;  // marks "no pixel" in a layer line

uint32_t bgr555_to_argb(uint16_t c) {
    uint32_t r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;
    r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

constexpr uint32_t PAGE = 16 * 1024;
constexpr uint32_t BANK_SIZE[9] = { 128 * 1024, 128 * 1024, 128 * 1024, 128 * 1024, 64 * 1024,
                                    16 * 1024, 16 * 1024, 32 * 1024, 16 * 1024 };
constexpr uint32_t REGION_SIZE[5] = { 512 * 1024, 128 * 1024, 256 * 1024, 128 * 1024, 256 * 1024 };

int32_t sign_extend28(uint32_t v) { return static_cast<int32_t>(v << 4) >> 4; }

// Sprite sizes in pixels, by [shape][size].
constexpr uint8_t OBJ_W[3][4] = { { 8, 16, 32, 64 }, { 16, 32, 32, 64 }, { 8, 8, 16, 32 } };
constexpr uint8_t OBJ_H[3][4] = { { 8, 16, 32, 64 }, { 8, 8, 16, 32 }, { 16, 32, 32, 64 } };

}  // namespace

// ===========================================================================
// VRAM mapping. Each bank's VRAMCNT byte: bit 7 = on, bits 0-2 = "MST"
// (which job), bits 3-4 = "OFS" (which slot within that job's area).
// ===========================================================================
void Nds::rebuild_vram_map() {
    for (int r = 0; r < VramRegionCount; r++) vram_map_[size_t(r)].assign(REGION_SIZE[r] / PAGE, VramPage{});
    for (auto& e : bg_extpal_) e.fill(nullptr);
    obj_extpal_.fill(nullptr);

    for (int i = 0; i < 9; i++) {
        const uint8_t cnt = vramcnt_[size_t(i)];
        if (!(cnt & 0x80)) continue;
        const uint32_t mst = cnt & (i < 2 ? 3 : 7), ofs = (cnt >> 3) & 3;
        uint8_t* base = vram_[size_t(i)].data();
        auto map = [&](VramRegion r, uint32_t offset) {
            auto& pages = vram_map_[size_t(r)];
            for (uint32_t p = 0; p < BANK_SIZE[i] / PAGE; p++) {
                VramPage& page = pages[(offset / PAGE + p) % pages.size()];
                if (page.count < page.banks.size()) page.banks[page.count++] = base + p * PAGE;
            }
        };
        const uint32_t small_ofs = 0x4000 * (ofs & 1) + 0x10000 * (ofs >> 1);  // banks F/G
        switch (i) {
        case 0: case 1:  // A, B
            if (mst == 1) map(VramBgA, 0x20000 * ofs);
            if (mst == 2) map(VramObjA, 0x20000 * (ofs & 1));
            break;       // (mst 3 = 3D textures: Step 6)
        case 2: case 3:  // C, D
            if (mst == 1) map(VramBgA, 0x20000 * ofs);
            if (mst == 2) map(VramArm7, 0x20000 * (ofs & 1));
            if (mst == 4) map(i == 2 ? VramBgB : VramObjB, 0);
            break;
        case 4:          // E
            if (mst == 1) map(VramBgA, 0);
            if (mst == 2) map(VramObjA, 0);
            if (mst == 4) for (int s = 0; s < 4; s++) bg_extpal_[0][size_t(s)] = base + 0x2000 * uint32_t(s);
            break;
        case 5: case 6:  // F, G
            if (mst == 1) map(VramBgA, small_ofs);
            if (mst == 2) map(VramObjA, small_ofs);
            if (mst == 4) for (uint32_t s = 0; s < 2; s++) bg_extpal_[0][(ofs & 1) * 2 + s] = base + 0x2000 * s;
            if (mst == 5) obj_extpal_[0] = base;
            break;
        case 7:          // H
            if (mst == 1) map(VramBgB, 0);
            if (mst == 2) for (int s = 0; s < 4; s++) bg_extpal_[1][size_t(s)] = base + 0x2000 * uint32_t(s);
            break;
        case 8:          // I
            if (mst == 1) map(VramBgB, 0x8000);
            if (mst == 2) map(VramObjB, 0);
            if (mst == 3) obj_extpal_[1] = base;
            break;
        }
    }
}

uint8_t Nds::vram_byte(VramRegion r, uint32_t offset) const {
    // Region sizes are powers of two, so "& mask" does the wrap-around (a
    // lot cheaper than %, and this runs for every pixel).
    const auto& pages = vram_map_[size_t(r)];
    const VramPage& page = pages[(offset / PAGE) & (pages.size() - 1)];
    if (page.count == 1) return page.banks[0][offset & (PAGE - 1)];  // the usual case
    uint8_t v = 0;
    for (int i = 0; i < page.count; i++) v |= page.banks[size_t(i)][offset & (PAGE - 1)];
    return v;
}

// ===========================================================================
// Engine registers
// ===========================================================================
void Nds::engine_reg_written(int e, uint32_t off) {
    // BG2X/BG2Y (0x28-0x2F) and BG3X/BG3Y (0x38-0x3F): writing them moves
    // the affine background's position immediately.
    if (off >= 0x28 && off < 0x30) reload_affine_refs(e, 0);
    if (off >= 0x38 && off < 0x40) reload_affine_refs(e, 1);
}

void Nds::reload_affine_refs(int e, int which) {
    Engine& g = eng_[size_t(e)];
    uint32_t base = 0x28 + 0x10 * uint32_t(which);
    g.ref_x[size_t(which)] = sign_extend28(g.r32(base));
    g.ref_y[size_t(which)] = sign_extend28(g.r32(base + 4));
}

// ===========================================================================
// One scanline of one engine.
// ===========================================================================
void Nds::render_line(int e, int line) {
    Engine& g = eng_[size_t(e)];
    const uint32_t dispcnt = g.dispcnt();
    uint32_t* out = &screen_of(e)[size_t(line) * SCREEN_W];

    uint32_t display_mode = (dispcnt >> 16) & (e == 0 ? 3 : 1);
    if (display_mode == 0 || (dispcnt & 0x80)) {  // display off / forced blank: white
        std::fill(out, out + SCREEN_W, 0xFFFFFFFFu);
        return;
    }
    if (display_mode == 2) {  // engine A "VRAM display": a bank shown as a plain bitmap
        uint32_t bank = (dispcnt >> 18) & 3;
        if ((vramcnt_[bank] & 0x87) != 0x80) { std::fill(out, out + SCREEN_W, 0xFF000000u); return; }
        const uint8_t* src = vram_[bank].data() + size_t(line) * SCREEN_W * 2;
        for (int x = 0; x < SCREEN_W; x++) out[x] = bgr555_to_argb(uint16_t(src[x * 2] | (src[x * 2 + 1] << 8)));
        return;
    }
    if (display_mode == 3) { std::fill(out, out + SCREEN_W, 0xFF000000u); return; }  // main-RAM FIFO: later

    // --- normal mode: backgrounds + sprites ---
    const uint8_t* pal = &palette_[size_t(e) * 0x400];
    const uint16_t backdrop = uint16_t(pal[0] | (pal[1] << 8)) & 0x7FFF;
    uint16_t layer[4][SCREEN_W];
    bool layer_on[4] = {};
    const uint32_t mode = dispcnt & 7;

    for (int bg = 0; bg < 4; bg++) {
        if (!(dispcnt & (0x100u << bg))) continue;
        // Which kind of background each BG is, in each mode:
        //   mode: 0     1      2      3      4      5      6
        //   BG2:  text  text   affine text   affine ext    big bitmap
        //   BG3:  text  affine affine ext    ext    ext    -
        if (bg == 0 && e == 0 && (dispcnt & 8)) continue;  // BG0 shows the 3D picture: Step 6
        if (bg < 2 || (bg == 2 && (mode == 0 || mode == 1 || mode == 3)) || (bg == 3 && mode == 0)) {
            render_text_bg(e, bg, line, layer[bg]);
        } else if (mode <= 5) {
            bool extended = (bg == 3 && mode >= 3) || (bg == 2 && mode == 5);
            render_affine_bg(e, bg, extended, layer[bg]);
        } else {
            continue;  // mode 6 large bitmap / invalid modes: later
        }
        layer_on[bg] = true;
    }

    uint16_t obj_color[SCREEN_W];
    uint8_t obj_prio[SCREEN_W];
    std::fill(obj_color, obj_color + SCREEN_W, TRANSPARENT);
    std::fill(obj_prio, obj_prio + SCREEN_W, uint8_t(4));
    if (dispcnt & 0x1000) render_sprites(e, line, obj_color, obj_prio);

    uint8_t bg_prio[4];
    for (int bg = 0; bg < 4; bg++) bg_prio[bg] = uint8_t(g.r16(0x08 + 2 * uint32_t(bg)) & 3);

    // Master brightness: fade towards white (mode 1) or black (mode 2).
    const uint16_t mb = g.r16(0x6C);
    const uint32_t mb_mode = mb >> 14, mb_factor = std::min<uint32_t>(mb & 0x1F, 16);

    for (int x = 0; x < SCREEN_W; x++) {
        // The front-most pixel wins: lowest priority number first; at equal
        // priority, sprites are in front of backgrounds, and BG0 in front of BG3.
        uint16_t c = backdrop;
        bool found = false;
        for (uint8_t p = 0; p < 4 && !found; p++) {
            if (obj_prio[x] == p && obj_color[x] != TRANSPARENT) { c = obj_color[x]; found = true; break; }
            for (int bg = 0; bg < 4; bg++)
                if (layer_on[bg] && bg_prio[bg] == p && layer[bg][x] != TRANSPARENT) { c = layer[bg][x]; found = true; break; }
        }
        if (mb_mode == 1 || mb_mode == 2) {
            uint32_t ch[3] = { c & 0x1Fu, (c >> 5) & 0x1Fu, (c >> 10) & 0x1Fu };
            for (uint32_t& v : ch) v = (mb_mode == 1) ? v + (31 - v) * mb_factor / 16 : v - v * mb_factor / 16;
            c = uint16_t(ch[0] | (ch[1] << 5) | (ch[2] << 10));
        }
        out[x] = bgr555_to_argb(c);
    }
}

// Text background: a map of 8x8 tiles. Each 16-bit map entry = tile number
// (bits 0-9), flip horizontally/vertically (10, 11), palette (12-15).
void Nds::render_text_bg(int e, int bg, int line, uint16_t* out) {
    const Engine& g = eng_[size_t(e)];
    const uint32_t dispcnt = g.dispcnt();
    const uint16_t cnt = g.r16(0x08 + 2 * uint32_t(bg));
    const uint32_t hofs = g.r16(0x10 + 4 * uint32_t(bg)) & 0x1FF, vofs = g.r16(0x12 + 4 * uint32_t(bg)) & 0x1FF;
    const uint32_t width = (cnt & 0x4000) ? 512 : 256, height = (cnt & 0x8000) ? 512 : 256;
    const bool colors256 = cnt & 0x80;
    // Engine A adds "big" 64 KB bases from DISPCNT to the BG's own bases.
    const uint32_t char_base = (e == 0 ? ((dispcnt >> 24) & 7) * 0x10000 : 0) + ((cnt >> 2) & 0xF) * 0x4000u;
    const uint32_t screen_base = (e == 0 ? ((dispcnt >> 27) & 7) * 0x10000 : 0) + ((cnt >> 8) & 0x1F) * 0x800u;
    const VramRegion region = e == 0 ? VramBgA : VramBgB;
    const uint8_t* pal = &palette_[size_t(e) * 0x400];
    // Extended palettes: 256-colour BGs can pick one of 16 palettes of 256.
    const uint8_t* ext = nullptr;
    if (colors256 && (dispcnt & (1u << 30))) ext = bg_extpal_[size_t(e)][size_t(bg < 2 && (cnt & 0x2000) ? bg + 2 : bg)];

    const uint32_t y = (uint32_t(line) + vofs) & (height - 1);
    uint32_t entry_tile_x = 0xFFFFFFFFu;  // which map entry we last fetched
    uint16_t entry = 0;
    for (int x = 0; x < SCREEN_W; x++) {
        const uint32_t sx = (uint32_t(x) + hofs) & (width - 1);
        if ((sx >> 3) != entry_tile_x) {  // new tile: fetch its map entry (once per 8 pixels)
            entry_tile_x = sx >> 3;
            // The map is made of 32x32-entry blocks (2 KB each), left to right, then down.
            const uint32_t block = (sx >> 8) + (y >> 8) * (width >> 8);
            entry = vram_half(region, screen_base + block * 0x800 + ((y & 255) >> 3) * 64 + ((sx & 255) >> 3) * 2);
        }
        uint32_t px = sx & 7, py = y & 7;
        if (entry & 0x400) px = 7 - px;
        if (entry & 0x800) py = 7 - py;
        const uint32_t tile = entry & 0x3FF, palno = entry >> 12;
        uint32_t index;
        if (colors256) {
            index = vram_byte(region, char_base + tile * 64 + py * 8 + px);
        } else {
            uint8_t b = vram_byte(region, char_base + tile * 32 + py * 4 + px / 2);
            index = (px & 1) ? b >> 4 : b & 0xF;
        }
        if (index == 0) { out[x] = TRANSPARENT; continue; }  // colour 0 = see-through
        const uint8_t* p = colors256 ? (ext ? ext + palno * 512 : pal) : pal + palno * 32;
        out[x] = uint16_t(p[index * 2] | (p[index * 2 + 1] << 8)) & 0x7FFF;
    }
}

// Affine (rotate/scale) and "extended" backgrounds (BG2/BG3). Each screen
// pixel steps through the background by (PA, PC) along the line; each line
// starts (PB, PD) further on. Values are fixed-point with 8 fraction bits.
void Nds::render_affine_bg(int e, int bg, bool extended, uint16_t* out) {
    Engine& g = eng_[size_t(e)];
    const uint32_t dispcnt = g.dispcnt();
    const int which = bg - 2;
    const uint32_t regs = 0x20 + 0x10 * uint32_t(which);
    const int32_t pa = int16_t(g.r16(regs)), pb = int16_t(g.r16(regs + 2));
    const int32_t pc = int16_t(g.r16(regs + 4)), pd = int16_t(g.r16(regs + 6));
    const uint16_t cnt = g.r16(0x08 + 2 * uint32_t(bg));
    const bool wrap = cnt & 0x2000;
    const VramRegion region = e == 0 ? VramBgA : VramBgB;
    const uint8_t* pal = &palette_[size_t(e) * 0x400];
    const uint32_t char_base = (e == 0 ? ((dispcnt >> 24) & 7) * 0x10000 : 0) + ((cnt >> 2) & 0xF) * 0x4000u;
    const uint32_t screen_base = (e == 0 ? ((dispcnt >> 27) & 7) * 0x10000 : 0) + ((cnt >> 8) & 0x1F) * 0x800u;

    // What kind: classic affine (8-bit map), extended with 16-bit map
    // entries, or a 256-colour / direct-colour bitmap.
    enum { Affine8, Affine16, Bitmap256, BitmapDirect } kind = Affine8;
    uint32_t w, h;
    if (!extended || !(cnt & 0x80)) {
        kind = extended ? Affine16 : Affine8;
        w = h = 128u << (cnt >> 14);
    } else {
        kind = (cnt & 4) ? BitmapDirect : Bitmap256;
        static constexpr uint32_t BW[4] = { 128, 256, 512, 512 }, BH[4] = { 128, 256, 256, 512 };
        w = BW[cnt >> 14]; h = BH[cnt >> 14];
    }
    const uint8_t* ext = (kind == Affine16 && (dispcnt & (1u << 30))) ? bg_extpal_[size_t(e)][size_t(bg)] : nullptr;
    const uint32_t bitmap_base = ((cnt >> 8) & 0x1F) * 0x4000u;

    int32_t fx = g.ref_x[size_t(which)], fy = g.ref_y[size_t(which)];
    for (int x = 0; x < SCREEN_W; x++, fx += pa, fy += pc) {
        int32_t tx = fx >> 8, ty = fy >> 8;
        if (tx < 0 || ty < 0 || uint32_t(tx) >= w || uint32_t(ty) >= h) {
            if (!wrap || kind == Bitmap256 || kind == BitmapDirect) { out[x] = TRANSPARENT; continue; }
            tx &= int32_t(w - 1); ty &= int32_t(h - 1);
        }
        const uint32_t ux = uint32_t(tx), uy = uint32_t(ty);
        uint16_t color = TRANSPARENT;
        switch (kind) {
        case Affine8: {
            uint32_t tile = vram_byte(region, screen_base + (uy / 8) * (w / 8) + ux / 8);
            uint32_t index = vram_byte(region, char_base + tile * 64 + (uy & 7) * 8 + (ux & 7));
            if (index) color = uint16_t(pal[index * 2] | (pal[index * 2 + 1] << 8)) & 0x7FFF;
            break;
        }
        case Affine16: {
            uint16_t entry = vram_half(region, screen_base + ((uy / 8) * (w / 8) + ux / 8) * 2);
            uint32_t px = ux & 7, py = uy & 7;
            if (entry & 0x400) px = 7 - px;
            if (entry & 0x800) py = 7 - py;
            uint32_t index = vram_byte(region, char_base + (entry & 0x3FFu) * 64 + py * 8 + px);
            const uint8_t* p = ext ? ext + (entry >> 12) * 512u : pal;
            if (index) color = uint16_t(p[index * 2] | (p[index * 2 + 1] << 8)) & 0x7FFF;
            break;
        }
        case Bitmap256: {
            uint32_t index = vram_byte(region, bitmap_base + uy * w + ux);
            if (index) color = uint16_t(pal[index * 2] | (pal[index * 2 + 1] << 8)) & 0x7FFF;
            break;
        }
        case BitmapDirect: {  // each pixel is a colour; bit 15 = "visible"
            uint16_t v = vram_half(region, bitmap_base + (uy * w + ux) * 2);
            if (v & 0x8000) color = v & 0x7FFF;
            break;
        }
        }
        out[x] = color;
    }
    g.ref_x[size_t(which)] += pb;  // next line
    g.ref_y[size_t(which)] += pd;
}

// Sprites. OAM holds 128 entries of 3 attributes (+ a 4th slot used for
// rotation/scaling parameters):
//   attr0: Y, affine?, double-size/hidden, mode, 256 colours?, shape
//   attr1: X (9-bit signed), flips or affine parameter number, size
//   attr2: tile number, priority, palette
void Nds::render_sprites(int e, int line, uint16_t* color, uint8_t* prio) {
    const uint32_t dispcnt = eng_[size_t(e)].dispcnt();
    const uint8_t* oam = &oam_[size_t(e) * 0x400];
    const uint8_t* pal = &palette_[size_t(e) * 0x400 + 0x200];
    const uint8_t* ext = (dispcnt & (1u << 31)) ? obj_extpal_[size_t(e)] : nullptr;
    const VramRegion region = e == 0 ? VramObjA : VramObjB;
    const bool map_1d = dispcnt & 0x10;
    const uint32_t boundary = (dispcnt >> 20) & 3;  // 1D: tile numbers count in 32 << boundary bytes
    auto u16 = [&](uint32_t off) { return uint16_t(oam[off] | (oam[off + 1] << 8)); };

    for (uint32_t i = 0; i < 128; i++) {
        const uint16_t a0 = u16(i * 8), a1 = u16(i * 8 + 2), a2 = u16(i * 8 + 4);
        const bool affine = a0 & 0x100;
        if (!affine && (a0 & 0x200)) continue;   // hidden
        const uint32_t obj_mode = (a0 >> 10) & 3;
        if (obj_mode == 2 || obj_mode == 3) continue;  // window / bitmap sprites: Step 4b
        const uint32_t shape = a0 >> 14, size = a1 >> 14;
        if (shape == 3) continue;
        const int w = OBJ_W[shape][size], h = OBJ_H[shape][size];
        const bool dbl = affine && (a0 & 0x200);
        const int bw = dbl ? w * 2 : w, bh = dbl ? h * 2 : h;   // bounding box on screen
        const int by = (line - (a0 & 0xFF)) & 0xFF;             // Y wraps at 256
        if (by >= bh) continue;
        int x0 = a1 & 0x1FF;
        if (x0 >= 256) x0 -= 512;                               // 9-bit signed X
        const bool c256 = a0 & 0x2000;
        const uint32_t tile_num = a2 & 0x3FF, palno = a2 >> 12;
        const uint8_t p = uint8_t((a2 >> 10) & 3);

        int32_t pa = 256, pb = 0, pc = 0, pd = 256;
        if (affine) {
            uint32_t group = ((a1 >> 9) & 0x1F) * 32;
            pa = int16_t(u16(group + 6)); pb = int16_t(u16(group + 14));
            pc = int16_t(u16(group + 22)); pd = int16_t(u16(group + 30));
        }

        for (int bx = 0; bx < bw; bx++) {
            const int sx = x0 + bx;
            if (sx < 0 || sx >= SCREEN_W) continue;
            if (color[sx] != TRANSPARENT && prio[sx] <= p) continue;  // an earlier sprite is already in front
            int tx, ty;
            if (affine) {   // rotate/scale around the sprite's centre
                tx = ((pa * (bx - bw / 2) + pb * (by - bh / 2)) >> 8) + w / 2;
                ty = ((pc * (bx - bw / 2) + pd * (by - bh / 2)) >> 8) + h / 2;
                if (tx < 0 || ty < 0 || tx >= w || ty >= h) continue;
            } else {
                tx = (a1 & 0x1000) ? w - 1 - bx : bx;
                ty = (a1 & 0x2000) ? h - 1 - by : by;
            }
            // Find the tile: in 1D mapping a sprite's tiles follow each other;
            // in 2D mapping they're laid out in a 32-tile-wide grid.
            uint32_t offset;
            const uint32_t tcol = uint32_t(tx) / 8, trow = uint32_t(ty) / 8;
            if (map_1d)
                offset = (tile_num << (5 + boundary)) + (trow * uint32_t(w / 8) + tcol) * (c256 ? 64 : 32);
            else
                offset = (c256 ? ((tile_num & ~1u) + trow * 32 + tcol * 2) : (tile_num + trow * 32 + tcol)) * 32;
            const uint32_t px = uint32_t(tx) & 7, py = uint32_t(ty) & 7;
            uint32_t index;
            if (c256) {
                index = vram_byte(region, offset + py * 8 + px);
            } else {
                uint8_t b = vram_byte(region, offset + py * 4 + px / 2);
                index = (px & 1) ? b >> 4 : b & 0xF;
            }
            if (!index) continue;
            const uint8_t* pp = c256 ? (ext ? ext + palno * 512 : pal) : pal + palno * 32;
            color[sx] = uint16_t(pp[index * 2] | (pp[index * 2 + 1] << 8)) & 0x7FFF;
            prio[sx] = p;
        }
    }
}

}  // namespace ds
