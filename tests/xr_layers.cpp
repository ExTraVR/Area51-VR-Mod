// OpenXR add-ons the 32-bit game cannot load are skipped, all others are left alone.
// With the path of openxr_loader.dll as argument, it also starts OpenXR on this PC. Never starts the game.
#include "../src/xr_layers.hpp"

#include <openxr/openxr.h>

#include <cstdio>
#include <filesystem>

namespace {
int failures = 0;

void Check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}

void WriteDll(const std::filesystem::path& path, WORD machine)
{
    IMAGE_DOS_HEADER dos = {};
    dos.e_magic  = IMAGE_DOS_SIGNATURE;
    dos.e_lfanew = sizeof(dos);
    const DWORD signature = IMAGE_NT_SIGNATURE;
    IMAGE_FILE_HEADER header = {};
    header.Machine = machine;
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(&dos), sizeof(dos));
    file.write(reinterpret_cast<const char*>(&signature), sizeof(signature));
    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
}

bool Skipped(const std::filesystem::path& folder, const std::string& library, const char* variable)
{
    const auto manifest = folder / "layer.json";
    std::ofstream(manifest) << "{ \"file_format_version\": \"1.0.0\", \"api_layer\": { \"name\":  \"XR_TEST\",\n"
                            << "  \"library_path\" :  \"" << library << "\",\n  \"disable_environment\":\"" << variable << "\" } }";
    const std::string name = vr::xr_layers::SkipIfWrongKind(manifest.wstring());
    const bool set = GetEnvironmentVariableA(variable, nullptr, 0) != 0;
    if (set != !name.empty())
        Check(false, "the variable is set exactly when an add-on is reported");
    return set;
}

int StartOpenXR(const wchar_t* loaderPath)
{
    const HMODULE loader = LoadLibraryW(loaderPath);
    const auto create = loader ? reinterpret_cast<PFN_xrCreateInstance>(GetProcAddress(loader, "xrCreateInstance")) : nullptr;
    const auto destroy = loader ? reinterpret_cast<PFN_xrDestroyInstance>(GetProcAddress(loader, "xrDestroyInstance")) : nullptr;
    if (!create || !destroy)
        return -9999;
    XrInstanceCreateInfo info = { XR_TYPE_INSTANCE_CREATE_INFO };
    std::strcpy(info.applicationInfo.applicationName, "A51 layer test");
    info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    XrInstance instance = XR_NULL_HANDLE;
    const XrResult result = create(&info, &instance);
    if (XR_SUCCEEDED(result))
        destroy(instance);
    return result;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    const auto folder = std::filesystem::temp_directory_path() / ("a51_layers_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);
    WriteDll(folder / "x64.dll", IMAGE_FILE_MACHINE_AMD64);
    WriteDll(folder / "x86.dll", IMAGE_FILE_MACHINE_I386);
    std::ofstream(folder / "text.dll") << "not a DLL";

    std::string absolute;
    for (char c : (folder / "x64.dll").string())
        absolute += c == '\\' ? "\\\\" : std::string(1, c);

    Check(Skipped(folder, ".\\\\x64.dll", "A51_TEST_1"), "64-bit add-on next to its manifest is skipped");
    Check(Skipped(folder, absolute, "A51_TEST_2"), "64-bit add-on with a full path is skipped");
    Check(!Skipped(folder, ".\\\\x86.dll", "A51_TEST_3"), "32-bit add-on is left alone");
    Check(!Skipped(folder, ".\\\\missing.dll", "A51_TEST_4"), "missing DLL is left to the loader");
    Check(!Skipped(folder, ".\\\\text.dll", "A51_TEST_5"), "a file that is not a DLL is left to the loader");
    Check(!Skipped(folder, "x64.dll", "A51_TEST_6"), "a bare file name is left to the loader");
    Check(vr::xr_layers::SkipIfWrongKind((folder / "none.json").wstring()).empty(), "a missing manifest is harmless");
    std::filesystem::remove_all(folder);

    if (argc > 1)
    {
        std::printf("this PC, before: xrCreateInstance = %d\n", StartOpenXR(argv[1]));
        for (const std::string& name : vr::xr_layers::SkipUnusable())
            std::printf("this PC, skipped: %s\n", name.c_str());
        const int after = StartOpenXR(argv[1]);
        std::printf("this PC, after:  xrCreateInstance = %d\n", after);
        Check(after == XR_SUCCESS, "OpenXR starts on this PC (needs a VR runtime such as Virtual Desktop)");
    }
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures != 0;
}
