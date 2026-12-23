// The menu's version label. Retail A51.exe builds it once into a static string with
// xfs("ver 1.1.%du", g_Changelist), so it reads "ver 1.1.88999u". The mod points that
// format at its own label, so the menu shows which mod build is running. User, Dec 18:
// it follows every version bump, so it comes straight from A51VR_MENU_VERSION (CMake project
// VERSION).
//
// Retail A51.exe (fixed base 00400000), around 005FDCA8:
//   8B 0D 04 56 75 00      mov ecx,[00755604]      ; g_Changelist (88999)
//   51                     push ecx
//   8D 54 24 18            lea edx,[esp+18h]
//   68 30 4E 73 00         push 00734E30           ; "ver 1.1.%du" (only reference)
//   52                     push edx
//   E8 ...                 call xfs::xfs
// The push's operand at 005FDCB4 is replaced. The label has no '%', so the changelist
// argument is simply unused. Every byte is checked first; anything else leaves the
// game's label alone.
#include "version_label.hpp"
#include <windows.h>
#include <cstdint>
#include <cstring>
#include "log.hpp"
#include "version.hpp"

namespace vr::version_label {
namespace {
constexpr uintptr_t kSite = 0x5FDCA8;
constexpr uintptr_t kOperand = 0x5FDCB4;
constexpr uintptr_t kRetailFormat = 0x734E30;
constexpr BYTE kExpected[] = { 0x8B,0x0D,0x04,0x56,0x75,0x00, 0x51, 0x8D,0x54,0x24,0x18,
                               0x68,0x30,0x4E,0x73,0x00, 0x52, 0xE8 };
constexpr char kRetailText[] = "ver 1.1.%du";
// The version number and the credit. The log keeps the full build name. The game
// centres this text without clipping, so a longer line grows evenly both ways.
constexpr char kLabel[] = A51VR_MENU_LABEL;
static_assert(sizeof(kLabel) <= 32, "version label much longer than the retail one");
bool g_done = false;

bool RetailLayout()
{
    __try {
        return std::memcmp(reinterpret_cast<const void*>(kSite), kExpected, sizeof(kExpected)) == 0 &&
               std::memcmp(reinterpret_cast<const char*>(kRetailFormat), kRetailText, sizeof(kRetailText)) == 0;
        // g_Changelist (00755604) is 89007 in the installed retail exe, so its value isn't checked.
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}

const char* Label() { return kLabel; }

void Install()
{
    if (g_done)
        return;
    g_done = true;
    if (reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) != 0x400000 || !RetailLayout()) {
        VR_LOG_WARN("Version label: the menu's version code isn't the retail A51.exe one. Leaving \"ver 1.1\" alone.");
        return;
    }
    auto* operand = reinterpret_cast<const char**>(kOperand);
    DWORD old = 0;
    if (!VirtualProtect(operand, sizeof(*operand), PAGE_EXECUTE_READWRITE, &old)) {
        VR_LOG_WARN("Version label: could not patch the menu's version code. Leaving \"ver 1.1\" alone.");
        return;
    }
    *operand = kLabel;
    DWORD unused = 0;
    VirtualProtect(operand, sizeof(*operand), old, &unused);
    FlushInstructionCache(GetCurrentProcess(), operand, sizeof(*operand));
    VR_LOG_INFO("Version label: the menu shows \"%s\" in place of \"ver 1.1.%du\".", kLabel,
                *reinterpret_cast<const int32_t*>(0x755604));
}
}
