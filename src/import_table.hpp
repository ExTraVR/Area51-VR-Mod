#pragma once
#include <windows.h>
#include <cstring>

// Redirects a Windows function for the game's exe only: other DLLs keep the real one.
namespace vr::imports {

// The slot in the exe's import table, or null.
inline void** Find(const char* dll, const char* name)
{
    auto* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (auto* entry = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); entry->Name; ++entry)
    {
        if (_stricmp(reinterpret_cast<const char*>(base + entry->Name), dll) || !entry->OriginalFirstThunk)
            continue;
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + entry->OriginalFirstThunk);
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + entry->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots)
            if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) &&
                !std::strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name, name))
                return reinterpret_cast<void**>(&slots->u1.Function);
    }
    return nullptr;
}

inline bool Set(void** slot, void* function)
{
    DWORD old = 0;
    if (!slot || !VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = function;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

} // namespace vr::imports
