// The look of the game's own menus (user, Dec 21; approved from build/menu-preview pictures).
//
// Retail A51.exe (fixed base 00400000), checked byte for byte before anything changes:
//   006386B0  draw_GouraudRect: eax wire, ecx colour 1, esi irect*, stack colours 2-4 and
//             additive; the caller cleans up. Every menu dialog draws its panel with colour
//             (56,115,58,64) and its moving lines with (56,115,58,30).
//   006383E0  draw_Rect: eax wire, esi irect*, stack the colour by value; the caller cleans up.
//   005C1C40  ui_manager::RenderElement: eax manager, edx element, stack irect*, state,
//             colour*, additive; cleans its own 16 bytes. Elements: +68 array, +6C count,
//             each entry's name at +0. "frame", "highlight" and "screenglow" are the art here.
//   005D7540  ui_dialog::Render(ox, oy), thiscall: items (+10h, count +14h), then frame and title.
//             Every ui_win: flags +24, position +3C, label flags +A0, font +A8.
//   005FDDC0 / 00610180  dlg_main_menu / dlg_pause_main ::Render(ox, oy), thiscall.
//   0093E74C.. button colours: normal +0, disabled +8, selected +C; titles 0093E778.
//   0080ED2C  g_UiMgr: fonts +7C / +80, each entry's name at +0 and ui_font* at +24.
//   006179E0  ui_listbox::Render(ox, oy), thiscall: profiles, missions and checkpoints. Position +3C,
//             header +CC, items +148, selection +158, first row +160, rows shown +164, row height +168.
//   00615990  ui_font's text drawing: ecx string, stack font, irect*, flags, colour*, ...
//   (Its ScaleText switch, 0080ED54, is off and only widens letters in the PC game: unused here.)
//   ui_font: rhandle +0, bitmap size +4/+8, line height +10, characters +14, map +18/+1C, count +20.
//   008CF1B4 + handle * 98h + 84h = xbitmap*, its VRAM id +10, texture 007C5CD8[id].
#include "menu_style.hpp"
#include <windows.h>
#include <d3d9.h>
#include <MinHook.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <unordered_map>
#include <vector>
#include "config.hpp"
#include "log.hpp"
#include "menu_font.hpp"
#include "menu_layout.hpp"
#include "version.hpp"
#include "vr_settings.hpp"

namespace vr::menu_style {
namespace {
constexpr uintptr_t kRect = 0x6386B0, kElement = 0x5C1C40, kMainRender = 0x5FDDC0, kPauseRender = 0x610180;
constexpr uintptr_t kUiMgr = 0x80ED2C, kResources = 0x8CF1B4, kTextures = 0x7C5CD8, kText = 0x615990, kPlainRect = 0x6383E0, kList = 0x6179E0;
constexpr uintptr_t kDialog = 0x5D7540;
constexpr uintptr_t kScreen = 0x940B3C;   // width, height
constexpr DWORD Argb(int r, int g, int b, int a) { return (DWORD(a) << 24) | (r << 16) | (g << 8) | b; }

// Read by the assembly stubs below.
void* g_rectOriginal = nullptr;
void* g_elementOriginal = nullptr;
DWORD g_panelColour = Argb(0, 8, 5, 166);          // 65% dark
DWORD g_lineColour = Argb(96, 220, 160, 22);
int32_t g_panel[4] = {};                           // the last panel drawn
bool g_panelSeen = false;
bool g_menu = false;                               // a menu frame, as of the last Present
void* g_textOriginal = nullptr;
void* g_plainOriginal = nullptr;
void* g_textReturn = nullptr;
DWORD g_rectColours[4] = {};
DWORD g_textColour = 0;
bool g_replace = false;
int g_titleShift = 0;                              // how far down the title of the page being drawn goes
int32_t g_titleRect[4] = {};

using RenderFn = void(__thiscall*)(void*, int, int);
RenderFn g_mainRender = nullptr, g_pauseRender = nullptr, g_listRender = nullptr, g_dialogRender = nullptr;

template <class T> T& At(uintptr_t a) { return *reinterpret_cast<T*>(a); }

void Fill(int l, int t, int r, int b, DWORD colour)
{
    if (r <= l || b <= t) return;
    int32_t rect[4] = { l, t, r, b };
    int32_t* pr = rect;
    DWORD* pc = &colour;
    __asm {
        pushad
        mov esi, pr
        mov ecx, pc
        xor eax, eax
        push eax
        push ecx
        push ecx
        push ecx
        call g_rectOriginal
        add esp, 16
        popad
    }
}

int Thin() { return (std::max)(1, At<int32_t>(kScreen + 4) / 540); }

void Edge(const int32_t* p)
{
    const int e = Thin();
    const DWORD c = Argb(96, 220, 160, 150);
    Fill(p[0], p[1], p[2], p[1] + e, c);
    Fill(p[0], p[3] - e, p[2], p[3], c);
    Fill(p[0], p[1] + e, p[0] + e, p[3] - e, c);
    Fill(p[2] - e, p[1] + e, p[2], p[3] - e, c);
}

struct ElementArgs { const int32_t* rect; int32_t state; const DWORD* colour; int32_t additive; };

const char* ElementName(const BYTE* manager, int id)
{
    const int count = *reinterpret_cast<const int32_t*>(manager + 0x6C);
    if (id < 0 || id >= count || count > 512) return "";
    const auto* entry = (*reinterpret_cast<const char* const* const* const*>(manager + 0x68))[id];
    return entry && *entry ? *entry : "";
}

// True when the mod drew (or left out) the element itself.
bool __cdecl DrawElement(const BYTE* manager, int id, const ElementArgs* args)
{
    __try {
        if (!manager || !args->rect) return false;
        const char* name = ElementName(manager, id);
        const int32_t* r = args->rect;
        if (std::strcmp(name, "frame") == 0) {
            // The panel under this frame was drawn just before it. A frame without one keeps its art.
            const bool ours = g_panelSeen && g_panel[0] >= r[0] && g_panel[2] <= r[2] && g_panel[1] >= r[1] && g_panel[3] <= r[3];
            g_panelSeen = false;
            if (!ours) return false;
            Edge(g_panel);
            return true;
        }
        if (std::strcmp(name, "highlight") == 0) {
            const int t = r[1] + 12, b = r[3] - 12, e = Thin();   // the art is 12 taller than the row on each side
            if (b - t < 4) return false;
            Fill(r[0] + e, t, r[2] - e, b, Argb(24, 128, 86, 205));
            Fill(r[0] + e, t, r[0] + e * 4, b, Argb(150, 255, 205, 255));
            return true;
        }
        // The haze over the whole menu, and the light running around the old frame.
        return std::strcmp(name, "screenglow") == 0 || std::strcmp(name, "glow") == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

__declspec(naked) void ElementHook()
{
    __asm {
        push eax
        push edx
        lea ecx, [esp + 12]
        push ecx
        push edx
        push eax
        call DrawElement
        add esp, 12
        test al, al
        pop edx
        pop eax
        jz original
        ret 16
    original:
        jmp g_elementOriginal
    }
}

// The old lime green in this look's teal, as bright as it was; other colours stay.
DWORD Teal(DWORD c)
{
    const int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255, low = (std::min)(r, b);
    if (g < 24 || g <= r + g / 12 || g <= b + g / 12) return c;
    const float s = (std::min)(1.f, 1.35f * (g - low) / g);
    return (c & 0xFF000000) | (DWORD(g * (1.f - s * 0.564f)) << 16) | (g << 8) | DWORD(g * (1.f - s * 0.273f));
}

void __cdecl RectColours(const DWORD* first, const int32_t* rect, const DWORD** rest)
{
    g_replace = false;
    __try {
        if (*first == 0x4038733A) {
            std::memcpy(g_panel, rect, sizeof(g_panel));
            g_panelSeen = true;
            for (DWORD& c : g_rectColours) c = g_panelColour;
        } else if (*first == 0x1E38733A) {
            for (DWORD& c : g_rectColours) c = g_lineColour;
        } else if (g_menu) {
            const DWORD c[4] = { Teal(*first), Teal(*rest[0]), Teal(*rest[1]), Teal(*rest[2]) };
            std::memcpy(g_rectColours, c, sizeof(c));
        } else return;
        for (int i = 0; i < 3; ++i) rest[i] = &g_rectColours[i + 1];
        g_replace = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

__declspec(naked) void RectHook()
{
    __asm {
        pushad
        lea eax, [esp + 36]
        push eax
        push esi
        push ecx
        call RectColours
        add esp, 12
        popad
        cmp g_replace, 0
        je original
        lea ecx, g_rectColours
    original:
        jmp g_rectOriginal
    }
}

void __cdecl PlainColour(DWORD* colour) { if (g_menu) *colour = Teal(*colour); }
__declspec(naked) void PlainRectHook()
{
    __asm {
        pushad
        lea eax, [esp + 36]
        push eax
        call PlainColour
        add esp, 4
        popad
        jmp g_plainOriginal
    }
}

// Lime labels in menus become the near-white of the rest of the text. Lists and title bars have
// rows of a fixed 16 to 22 pixels, and the game leaves out text taller than its row: such text
// is drawn with the game's own small letters. True when it is; TextDone puts the sharp ones back.
// User, Dec 21: titles keep their size, the items under them are 30% smaller, and the version
// number is 60% smaller than an item.
enum Size { kGame = -1, kFull, kItem, kVersion, kSizes };
bool IsVersion(const wchar_t* text) { return text && std::wcscmp(text, L"" A51VR_MENU_LABEL) == 0; }
struct TextArgs { void* back; const BYTE* font; const int32_t* rect; uint32_t flags; const DWORD* colour; };
int UseSize(const BYTE* font, int size);
int LineOf(const BYTE* font, int size);
const BYTE* g_textFont = nullptr;                  // the font to put back to its full size
bool __cdecl TextBegin(TextArgs* args)
{
    __try {
        if (!g_menu) return false;
        // The two draws of a page title (its shadow, then the letters).
        const auto from = reinterpret_cast<uintptr_t>(args->back);
        const bool title = from == 0x5D767D || from == 0x5D76C8;
        if (g_titleShift && title) {
            std::memcpy(g_titleRect, args->rect, sizeof(g_titleRect));
            g_titleRect[1] += g_titleShift;
            g_titleRect[3] += g_titleShift;
            args->rect = g_titleRect;
        }
        const DWORD c = *args->colour;
        if (Teal(c) != c) {
            g_textColour = (c & 0xFF000000) | Argb(236, 250, 243, 0);
            args->colour = &g_textColour;
        }
        constexpr uint32_t kClipEllipsis = 0x10;
        if (g_textReturn) return false;
        // The string is in ecx, which the stub's pushad left just under these arguments.
        const auto* text = reinterpret_cast<const wchar_t* const*>(args)[-2];
        int size = title ? kFull : IsVersion(text) ? kVersion : kItem;
        if (LineOf(args->font, size) <= 0) size = kFull;     // the small font has no item size: it already is that size
        if ((args->flags & kClipEllipsis) && args->rect[3] - args->rect[1] < LineOf(args->font, size)) size = kGame;
        if (size == kFull || UseSize(args->font, size) == size) return false;
        g_textFont = args->font;
        g_textReturn = args->back;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void __cdecl TextDone() { UseSize(g_textFont, kFull); }

__declspec(naked) void TextReturn()
{
    __asm {
        push eax                 // room for the return address
        pushad
        call TextDone
        mov eax, g_textReturn
        mov [esp + 32], eax
        mov g_textReturn, 0
        popad
        ret
    }
}

__declspec(naked) void TextHook()
{
    __asm {
        pushad
        lea eax, [esp + 32]
        push eax
        call TextBegin
        add esp, 4
        test al, al
        popad
        jz original
        mov dword ptr [esp], offset TextReturn
    original:
        jmp g_textOriginal
    }
}
// VR SETTINGS is see-through: the menu it was opened from isn't drawn behind it.
void __fastcall MainRender(void* self, void*, int ox, int oy) { if (!vr_settings::IsOpen()) g_mainRender(self, ox, oy); }
void __fastcall PauseRender(void* self, void*, int ox, int oy) { if (!vr_settings::IsOpen()) g_pauseRender(self, ox, oy); }

// Unselected and selected text in the preview's colours. Written after the game sets its own.
void Colours()
{
    struct Colour { uintptr_t at; DWORD mine; };
    static const Colour colours[] = { { 0x93E74C, Argb(236, 250, 243, 255) }, { 0x93E754, Argb(122, 146, 135, 255) },
                                      { 0x93E758, Argb(255, 255, 255, 255) }, { 0x93E778, Argb(255, 255, 255, 255) } };
    for (const Colour& c : colours)
        if (At<DWORD>(c.at) != c.mine && (At<DWORD>(c.at) >> 24)) At<DWORD>(c.at) = c.mine;
}

// ---- Sharp letters ---------------------------------------------------------
struct Font {
    const char* name; int count, line, height;
    IDirect3DTexture9* original = nullptr;   // the game's; not owned
    int vram = -1;
    menu_font::Character* chars = nullptr;
    int32_t* metrics = nullptr;              // the ui_font: +4 width, +8 height, +C average, +10 line
    struct Sharp { IDirect3DTexture9* texture = nullptr; std::vector<menu_font::Character> chars; int32_t metrics[4] = {}; };
    Sharp sharp[kSizes];                     // ours
    std::vector<menu_font::Character> oldChars;
    int32_t oldMetrics[4] = {};
    int now = kGame, capital = 0;
    float scale = 1.f;                       // of the full size
    bool failed = false;
};
constexpr float kItemSize = 0.7f, kVersionSize = 0.4f;
Font g_fonts[2] = { { "large", 220, 24, 256 }, { "small", 208, 17, 128 } };

const BYTE* FindFont(const char* name)
{
    auto* manager = At<BYTE*>(kUiMgr);
    if (!manager) return nullptr;
    auto** fonts = *reinterpret_cast<BYTE***>(manager + 0x7C);
    const int count = *reinterpret_cast<int32_t*>(manager + 0x80);
    if (!fonts || count <= 0 || count > 32) return nullptr;
    for (int i = 0; i < count; ++i) {
        const char* n = fonts[i] ? *reinterpret_cast<const char**>(fonts[i]) : nullptr;
        if (n && std::strcmp(n, name) == 0) return *reinterpret_cast<const BYTE**>(fonts[i] + 0x24);
    }
    return nullptr;
}

IDirect3DTexture9* MakeTexture(IDirect3DDevice9* device, const menu_font::Result& sheet)
{
    // One level: the letters are drawn pixel for pixel.
    IDirect3DTexture9* texture = nullptr;
    if (FAILED(device->CreateTexture(sheet.width, sheet.height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr))) return nullptr;
    D3DLOCKED_RECT lock{};
    if (FAILED(texture->LockRect(0, &lock, nullptr, 0))) { texture->Release(); return nullptr; }
    for (int y = 0; y < sheet.height; ++y) {
        auto* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits) + static_cast<size_t>(y) * lock.Pitch);
        for (int x = 0; x < sheet.width; ++x) row[x] = (DWORD(sheet.alpha[static_cast<size_t>(y) * sheet.width + x]) << 24) | 0xFFFFFF;
    }
    texture->UnlockRect(0);
    return texture;
}
bool BuildFont(IDirect3DDevice9* device, Font& f, const BYTE* font)
{
    const int width = *reinterpret_cast<const int32_t*>(font + 4), height = *reinterpret_cast<const int32_t*>(font + 8);
    const int line = *reinterpret_cast<const int32_t*>(font + 0x10), mapSize = *reinterpret_cast<const int32_t*>(font + 0x1C);
    const int count = *reinterpret_cast<const int32_t*>(font + 0x20);
    if (width != 256 || height != f.height || line != f.line || mapSize != 256 || count != f.count) {
        VR_LOG_WARN("Menu letters: \"%s\" isn't the expected font (%dx%d, line %d, %d of %d). Keeping the game's.",
                    f.name, width, height, line, count, mapSize);
        return false;
    }
    D3DSURFACE_DESC desc{};
    D3DLOCKED_RECT lock{};
    if (FAILED(f.original->GetLevelDesc(0, &desc)) || desc.Width != 256 || desc.Height != UINT(height) ||
        desc.Format != D3DFMT_A8R8G8B8 || FAILED(f.original->LockRect(0, &lock, nullptr, D3DLOCK_READONLY))) {
        VR_LOG_WARN("Menu letters: can't read the \"%s\" picture (%ux%u, format %d). Keeping the game's.",
                    f.name, desc.Width, desc.Height, static_cast<int>(desc.Format));
        return false;
    }
    std::vector<uint8_t> pixels(size_t(1024) * height);
    for (int y = 0; y < height; ++y)
        std::memcpy(&pixels[size_t(1024) * y], static_cast<BYTE*>(lock.pBits) + static_cast<size_t>(y) * lock.Pitch, 1024);
    f.original->UnlockRect(0);

    menu_font::Sheet sheet;
    sheet.width = 256; sheet.height = height; sheet.line = line;
    sheet.bgra = pixels.data(); sheet.pitch = 1024;
    sheet.map = *reinterpret_cast<const menu_font::CharMap* const*>(font + 0x18); sheet.mapSize = mapSize;
    sheet.chars = f.chars; sheet.count = count;
    // The game's text is 24 pixels a line at every resolution. This is the size of the
    // approved picture: 4 times that at 2160 lines, and the same part of any other screen.
    const float scale = (std::max)(1.f, At<int32_t>(kScreen + 4) / 540.f);
    f.metrics = reinterpret_cast<int32_t*>(const_cast<BYTE*>(font) + 4);
    std::memcpy(f.oldMetrics, f.metrics, sizeof(f.oldMetrics));
    f.oldChars.assign(f.chars, f.chars + count);
    f.scale = scale;
    const bool large = &f == &g_fonts[0];
    for (int size = kFull; size < kSizes; ++size) {
        float s = scale;
        if (size == kItem) {
            if (!large) continue;
            s *= kItemSize;
        } else if (size == kVersion) {
            // Measured against an item, whichever font the game draws it in.
            const Font& items = g_fonts[0];
            if (large || !items.sharp[kItem].texture) continue;
            s = (std::max)(9.f, items.capital * items.scale * kItemSize * kVersionSize) / f.capital;
        }
        menu_font::Result result;
        IDirect3DTexture9* texture = menu_font::Build(sheet, s, result) ? MakeTexture(device, result) : nullptr;
        if (!texture) {
            VR_LOG_WARN("Menu letters: could not draw the \"%s\" letters at %.2f. Keeping the %s.", f.name, s, size ? "full size" : "game's");
            if (size == kFull) return false;
            continue;
        }
        f.capital = result.capital;
        Font::Sharp& to = f.sharp[size];
        to.texture = texture;
        const int32_t fresh[4] = { result.width, result.height, static_cast<int32_t>(f.oldMetrics[2] * s + 0.5f), result.line };
        std::memcpy(to.metrics, fresh, sizeof(fresh));
        to.chars = std::move(result.chars);
        VR_LOG_INFO("Menu letters: \"%s\" drawn at %.2f times the size (%d glyphs, %dx%d).", f.name, s, result.redrawn,
                    result.width, result.height);
    }
    return true;
}

void Switch(Font& f, int size)
{
    auto** slot = &At<IDirect3DTexture9*>(kTextures + 4 * uintptr_t(f.vram));
    if (size == f.now || (size != kGame && !f.sharp[size].texture) ||
        *slot != (f.now == kGame ? f.original : f.sharp[f.now].texture)) return;
    const auto& chars = size == kGame ? f.oldChars : f.sharp[size].chars;
    std::memcpy(f.chars, chars.data(), chars.size() * sizeof(menu_font::Character));
    std::memcpy(f.metrics, size == kGame ? f.oldMetrics : f.sharp[size].metrics, sizeof(f.oldMetrics));
    *slot = size == kGame ? f.original : f.sharp[size].texture;
    f.now = size;
}

Font* Ours(const BYTE* font)
{
    for (Font& f : g_fonts)
        if (font && f.metrics && f.now != kGame && reinterpret_cast<const BYTE*>(f.metrics) == font + 4) return &f;
    return nullptr;
}
// The height of a line at this size. 0: no such size.
int LineOf(const BYTE* font, int size)
{
    const Font* f = Ours(font);
    return !f ? 0 : size == kGame ? f->oldMetrics[3] : f->sharp[size].metrics[3];
}
// Between the letters of one text and the next. Gives the size it had, or `size` when nothing changed.
int UseSize(const BYTE* font, int size)
{
    for (Font& f : g_fonts) {
        if (!font || !f.metrics || reinterpret_cast<const BYTE*>(f.metrics) != font + 4 || !f.sharp[kFull].texture) continue;
        if (size != kFull && f.now == kGame) return size;    // the game's own letters are in use
        const int before = f.now;
        Switch(f, size);
        return f.now == before ? size : before;
    }
    return size;
}

// ---- Lists: rows tall enough for the sharp letters -------------------------
void TallRows(BYTE* list)
{
    const Font& f = g_fonts[1];
    if (!g_menu || f.now == kGame) return;
    auto field = [list](int offset) -> int32_t& { return *reinterpret_cast<int32_t*>(list + offset); };
    const int row = f.sharp[kFull].metrics[3] + 2 * Thin();
    if (field(0x168) <= 0 || field(0x168) >= row) return;
    // The game sizes, scrolls and points by this height; only the number shown was worked out before.
    const int shown = (std::max)(1, (field(0x48) - field(0x40) - (field(0xCC) ? 30 : 8)) / row);
    field(0x168) = row;
    field(0x164) = shown;
    const int selected = field(0x158);
    int first = field(0x160);
    if (selected >= 0) first = (std::max)(selected - shown + 1, (std::min)(first, selected));
    field(0x160) = (std::max)(0, (std::min)(first, field(0x148) - shown));
}

// ---- Text centred in its panel ----------------------------------------------
// User, Dec 21: equal space above and below. The title and the items move as one block.
// Items move through their own position, so pointing and the selection bar follow.
struct Moved { int original, mine; };
std::unordered_map<const BYTE*, Moved> g_moved;     // item -> its top as the game set it, and ours

int LineHeight(const BYTE* manager, const BYTE* item)
{
    const int id = *reinterpret_cast<const int32_t*>(item + 0xA8);
    if (id < 0 || id >= *reinterpret_cast<const int32_t*>(manager + 0x80)) return 0;
    const BYTE* font = *reinterpret_cast<const BYTE* const*>((*reinterpret_cast<const BYTE* const* const*>(manager + 0x7C))[id] + 0x24);
    if (!font) return 0;
    // As TextBegin will draw it.
    const int own = LineOf(font, IsVersion(*reinterpret_cast<const wchar_t* const*>(item + 0x5C)) ? kVersion : kItem);
    return own > 0 ? own : *reinterpret_cast<const int32_t*>(font + 0x10);
}

void CentreDialog(BYTE* dialog)
{
    g_titleShift = 0;
    const BYTE* manager = *reinterpret_cast<const BYTE* const*>(dialog + 4);
    const uint32_t flags = *reinterpret_cast<const uint32_t*>(dialog + 0x24);
    const auto* box = reinterpret_cast<const int32_t*>(dialog + 0x3C);
    const int count = *reinterpret_cast<const int32_t*>(dialog + 0x14), line = g_fonts[0].sharp[kFull].metrics[3];
    // Only a full menu page: its own panel was drawn just before, and it has finished opening.
    // Pop-ups (WF_DLG_CENTER) size and place themselves.
    if (!g_menu || g_fonts[0].now == kGame || !g_panelSeen || !manager || (flags & 0x25) != 5 || count <= 0 || count > 64 ||
        *reinterpret_cast<const int32_t*>(manager + 0x108) || g_panel[1] != box[1] || g_panel[3] != box[3]) return;
    BYTE** items = *reinterpret_cast<BYTE***>(dialog + 0x10);
    menu_layout::Span spans[64];
    int used = 0;
    if (g_moved.size() > 4096) g_moved.clear();
    for (int i = 0; i < count; ++i) {
        const BYTE* item = items[i];
        const auto* r = reinterpret_cast<const int32_t*>(item + 0x3C);
        auto [at, fresh] = g_moved.try_emplace(item, Moved{ r[1], r[1] });
        if (!fresh && at->second.mine != r[1]) at->second = { r[1], r[1] };   // the game placed it again
        const uint32_t label = *reinterpret_cast<const uint32_t*>(item + 0xA0);
        const bool help = *reinterpret_cast<const uintptr_t*>(item) == 0x736768 && (label & 0x400);   // drawn at the foot of the screen
        if (!(*reinterpret_cast<const uint32_t*>(item + 0x24) & 1) || r[3] <= r[1] || help) continue;
        const int top = at->second.original, bottom = top + r[3] - r[1];
        const uintptr_t kind = *reinterpret_cast<const uintptr_t*>(item);
        const int own = kind == 0x731BE8 || kind == 0x736768 ? LineHeight(manager, item) : 0;   // a button or a text
        spans[used++] = menu_layout::Letters(top, bottom, own, (label & 0x10) != 0);
    }
    const menu_layout::Shift shift = menu_layout::Centre(box[3] - box[1], line, 6, spans, used);
    g_titleShift = shift.title;
    // The game opens a page with its cursor on the first control: they move together, or the
    // control would lose its highlight. The user (dialog+8): in use +0, cursor +58/+5C, last +60/+64.
    auto* user = *reinterpret_cast<int32_t**>(dialog + 8);
    if (user && user[0] != 1) user = nullptr;
    int moved = 0;
    for (int i = 0; i < count; ++i) {
        auto* r = reinterpret_cast<int32_t*>(items[i] + 0x3C);
        Moved& m = g_moved[items[i]];
        const int by = m.original + shift.items - r[1];
        if (r[3] <= r[1] || !by) continue;
        if (user) {
            const int x = user[0x58 / 4] - box[0], y = user[0x5C / 4] - box[1];
            if (x >= r[0] && x < r[2] && y >= r[1] && y < r[3] && (*reinterpret_cast<const uint32_t*>(items[i] + 0x24) & 1)) {
                user[0x5C / 4] += by;
                user[0x64 / 4] += by;
                user = nullptr;
            }
        }
        r[1] += by; r[3] += by; m.mine = r[1];
        moved = by;
    }
    if (moved) {     // the selection bar was placed before the items moved
        BYTE* ui = At<BYTE*>(kUiMgr);
        if (*reinterpret_cast<int32_t*>(ui + 0x2C4)) {
            *reinterpret_cast<int32_t*>(ui + 0x2B8) += moved;
            *reinterpret_cast<int32_t*>(ui + 0x2C0) += moved;
        }
    }
}
void CentreGuarded(void* dialog) { __try { CentreDialog(static_cast<BYTE*>(dialog)); } __except (EXCEPTION_EXECUTE_HANDLER) { g_titleShift = 0; } }
void __fastcall DialogRender(void* self, void*, int ox, int oy)
{
    CentreGuarded(self);
    g_dialogRender(self, ox, oy);
    g_titleShift = 0;
}

void __fastcall ListRender(void* self, void*, int ox, int oy)
{
    __try { TallRows(static_cast<BYTE*>(self)); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_listRender(self, ox, oy);
}

// ---- Lime art (sliders, boxes, scroll bars) in teal, once per picture ------
std::vector<IDirect3DTexture9*> g_teal;
void RecolourArt()
{
    const BYTE* manager = At<BYTE*>(kUiMgr);
    const BYTE* resources = At<BYTE*>(kResources);
    if (!manager || !resources) return;
    const BYTE* const* list = *reinterpret_cast<const BYTE* const* const*>(manager + 0x68);
    const int count = *reinterpret_cast<const int32_t*>(manager + 0x6C);
    if (!list || count <= 0 || count > 512) return;
    for (int i = 0; i < count; ++i) {
        const int handle = list[i] ? *reinterpret_cast<const int16_t*>(list[i] + 0x24) : -1;
        if (handle < 0) continue;
        const BYTE* bitmap = *reinterpret_cast<BYTE* const*>(resources + handle * 0x98 + 0x84);
        const int vram = bitmap ? *reinterpret_cast<const int32_t*>(bitmap + 0x10) : 0;
        if (vram <= 0 || vram > 4096) continue;
        auto* texture = At<IDirect3DTexture9*>(kTextures + 4 * uintptr_t(vram));
        if (!texture || std::find(g_teal.begin(), g_teal.end(), texture) != g_teal.end()) continue;
        g_teal.push_back(texture);
        D3DSURFACE_DESC desc{};
        if (FAILED(texture->GetLevelDesc(0, &desc))) continue;
        const char* name = ElementName(manager, i);
        if (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8) {
            VR_LOG_INFO("Menu style: \"%s\" keeps its colour (format %d).", name, static_cast<int>(desc.Format));
            continue;
        }
        for (DWORD level = 0; level < texture->GetLevelCount(); ++level) {
            D3DLOCKED_RECT lock{};
            if (FAILED(texture->GetLevelDesc(level, &desc)) || FAILED(texture->LockRect(level, &lock, nullptr, 0))) break;
            for (UINT y = 0; y < desc.Height; ++y) {
                auto* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits) + static_cast<size_t>(y) * lock.Pitch);
                for (UINT x = 0; x < desc.Width; ++x) row[x] = Teal(row[x]);
            }
            texture->UnlockRect(level);
        }
        VR_LOG_INFO("Menu style: \"%s\" art recoloured (%ux%u).", name, desc.Width, desc.Height);
    }
}
void RecolourArtGuarded() { __try { RecolourArt(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
void UpdateFont(IDirect3DDevice9* device, Font& f, bool menu)
{
    if (f.failed) return;
    if (f.sharp[kFull].texture) { Switch(f, menu ? kFull : kGame); return; }
    if (!menu) return;
    const BYTE* font = FindFont(f.name);
    if (!font) return;
    const int handle = *reinterpret_cast<const int16_t*>(font);
    const BYTE* resources = At<BYTE*>(kResources);
    if (handle < 0 || !resources) return;
    const BYTE* bitmap = *reinterpret_cast<BYTE* const*>(resources + handle * 0x98 + 0x84);
    if (!bitmap) return;                                      // still loading
    f.vram = *reinterpret_cast<const int32_t*>(bitmap + 0x10);
    if (f.vram <= 0 || f.vram > 4096) return;
    f.original = At<IDirect3DTexture9*>(kTextures + 4 * uintptr_t(f.vram));
    f.chars = *reinterpret_cast<menu_font::Character* const*>(font + 0x14);
    if (!f.original || !f.chars) return;
    f.failed = !BuildFont(device, f, font);
    if (!f.failed) Switch(f, kFull);
}

void UpdateFontGuarded(IDirect3DDevice9* device, Font& f, bool menu)
{
    __try { UpdateFont(device, f, menu); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        f.failed = true;
        VR_LOG_WARN("Menu letters: unexpected \"%s\" font data. Leaving it alone.", f.name);
    }
}

template <size_t N> bool Same(uintptr_t at, const BYTE (&bytes)[N]) { return std::memcmp(reinterpret_cast<const void*>(at), bytes, N) == 0; }
bool RetailCode()
{
    __try {
        static const BYTE rect[] = { 0x85,0xC0,0x53,0x8B,0x5C,0x24,0x10,0x55,0x8B,0x6C,0x24,0x10,0x57,0x8B,0xF9 };
        static const BYTE plain[] = { 0x57,0x33,0xFF,0x3B,0xC7,0x0F,0x84,0xB2,0x01,0x00,0x00 };
        static const BYTE list[] = { 0x83,0xEC,0x60,0x53,0x55,0x56,0x57,0x8B,0xF9,0x8B,0x5F,0x24,0xF6,0xC3,0x01,0x0F };
        static const BYTE element[] = { 0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x83,0xEC,0x44,0x8B,0x48,0x68,0x53,0x8B,0x1C,0x91 };
        static const BYTE text[] = { 0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x6A,0xFF,0x68,0xCB,0x12,0x6E,0x00 };
        static const BYTE main[] = { 0x83,0xEC,0x34,0xA1,0x2C,0xED,0x80,0x00,0x8B,0x90,0xA8,0x02,0x00,0x00 };
        static const BYTE pause[] = { 0x83,0xEC,0x34,0xA1,0x38,0x0B,0x94,0x00,0x53,0x56,0x57,0x33,0xDB };
        static const BYTE dialog[] = { 0x83,0xEC,0x20,0x56,0x8B,0xF1,0xF6,0x46,0x24,0x01,0x0F,0x84 };
        static const BYTE title1[] = { 0xE8,0x13,0xE3,0x03,0x00 }, title2[] = { 0xE8,0xC8,0xE2,0x03,0x00 };   // 005D7678, 005D76C3
        static const BYTE activate[] = { 0x56,0x8B,0x70,0x10,0xA1,0xD8,0xED,0x80,0x00 };          // 0063C500
        static const BYTE textures[] = { 0x8B,0x3C,0xB5,0xD8,0x5C,0x7C,0x00 };                    // 0063C50C
        static const BYTE normal[] = { 0x8B,0x0D,0x4C,0xE7,0x93,0x00 };                           // 005CF65E
        return Same(kDialog, dialog) && Same(0x5D7678, title1) && Same(0x5D76C3, title2) && Same(kRect, rect) && Same(kPlainRect, plain) && Same(kList, list) && At<uintptr_t>(0x736508) == kList && Same(kText, text) && Same(kElement, element) && Same(kMainRender, main) && Same(kPauseRender, pause) &&
               Same(0x63C500, activate) && Same(0x63C50C, textures) && Same(0x5CF65E, normal) &&
               At<uintptr_t>(0x734DA8 + 2 * 4) == kMainRender && At<uintptr_t>(0x736068 + 2 * 4) == kPauseRender;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool g_installed = false;
}

void Install()
{
    static bool done = false;
    if (done) return;
    done = true;
    if (!GetConfig().menuStyle) {
        VR_LOG_INFO("Menu style: off (MenuStyle=0), the menus keep the game's look.");
        return;
    }
    if (reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) != 0x400000 || !RetailCode()) {
        VR_LOG_WARN("Menu style: this isn't the retail A51.exe. The menus keep the game's look.");
        return;
    }
    struct Hook { uintptr_t at; void* mine; void** original; };
    const Hook hooks[] = { { kRect, reinterpret_cast<void*>(&RectHook), &g_rectOriginal },
                           { kElement, reinterpret_cast<void*>(&ElementHook), &g_elementOriginal },
                           { kPlainRect, reinterpret_cast<void*>(&PlainRectHook), &g_plainOriginal },
                           { kList, reinterpret_cast<void*>(&ListRender), reinterpret_cast<void**>(&g_listRender) },
                           { kDialog, reinterpret_cast<void*>(&DialogRender), reinterpret_cast<void**>(&g_dialogRender) },
                           { kText, reinterpret_cast<void*>(&TextHook), &g_textOriginal },
                           { kMainRender, reinterpret_cast<void*>(&MainRender), reinterpret_cast<void**>(&g_mainRender) },
                           { kPauseRender, reinterpret_cast<void*>(&PauseRender), reinterpret_cast<void**>(&g_pauseRender) } };
    bool ok = true;
    for (const Hook& h : hooks) ok = ok && MH_CreateHook(reinterpret_cast<void*>(h.at), h.mine, h.original) == MH_OK;
    for (const Hook& h : hooks) ok = ok && MH_EnableHook(reinterpret_cast<void*>(h.at)) == MH_OK;
    if (!ok) {
        for (const Hook& h : hooks) MH_DisableHook(reinterpret_cast<void*>(h.at));
        VR_LOG_WARN("Menu style: could not hook the menus. They keep the game's look.");
        return;
    }
    g_installed = true;
    VR_LOG_INFO("Menu style: dark see-through panel, thin edges, solid selection bar.");
}

void OnFrame(IDirect3DDevice9* device, bool menu)
{
    if (!g_installed || !device) return;
    g_panelSeen = false;
    if (menu) { __try { Colours(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    if (menu && !g_menu) RecolourArtGuarded();
    g_menu = menu;
    for (Font& f : g_fonts) UpdateFontGuarded(device, f, menu);
}
}
