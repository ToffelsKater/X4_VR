// The layer answers vkGetInstanceProcAddr(NULL, "vkCreateDevice") with its own vkCreateDevice, like
// the Vulkan loader's terminator. A layer above ours (OFXR-Bridge's Vulkan layer) asks it that way
// and fails X4's device creation if it gets null.
#include <windows.h>
#include <cstdio>
#include <cstring>

using Gipa = void* (__stdcall*)(void* instance, const char* name);

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: layer_entry_tests <x4vr_observe.dll>"); return 2; }
    const auto layer = LoadLibraryA(argv[1]);
    if (!layer) { std::printf("cannot load %s\n", argv[1]); return 1; }
    const auto gipa = reinterpret_cast<Gipa>(GetProcAddress(layer, "vkGetInstanceProcAddr"));
    const auto create_device = reinterpret_cast<void*>(GetProcAddress(layer, "vkCreateDevice"));
    int failures = 0;
    const auto check = [&](bool ok, const char* what) { if (!ok) { std::printf("FAIL: %s\n", what); ++failures; } };
    check(gipa && create_device, "layer exports vkGetInstanceProcAddr and vkCreateDevice");
    if (gipa) {
        check(gipa(nullptr, "vkCreateDevice") == create_device, "vkCreateDevice is answered without an instance");
        check(gipa(nullptr, "vkCreateInstance") != nullptr, "vkCreateInstance is answered without an instance");
        check(gipa(nullptr, "vkDestroyInstance") == nullptr, "instance functions still need an instance");
    }
    std::puts(failures ? "layer entry tests failed" : "layer entry tests passed");
    return failures ? 1 : 0;
}
