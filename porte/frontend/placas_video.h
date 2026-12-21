// placas_video.h - (21/12) the graphics cards of the PC, as Vulkan sees them (the order Azahar's physical_device uses),
// with the memory of each (DXGI). Used by the game (log, choice of the card, low video memory notices) and by the
// launcher (the question "which card?" the first time, only on PCs with two or more cards).
// Relatório 222356: notebook i5-13420H with Intel UHD - nothing in the logs said which card the game used.
// No Vulkan / DXGI headers needed: vulkan-1.dll and dxgi.dll are loaded at run time (the launcher has no Vulkan SDK).
#pragma once
#include <windows.h>
#include <dxgi1_4.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace PlacasVideo
{

struct Placa
{
    int indice = 0;                    // Vulkan order = Azahar's physical_device
    std::string nome;                  // UTF-8
    uint32_t vendor = 0, device = 0, driverRaw = 0;
    int tipo = 0;                      // VkPhysicalDeviceType: 1 integrated, 2 discrete, 3 virtual, 4 CPU
    unsigned char uuid[16] {};
    bool temUuid = false;
    bool temLuid = false;
    unsigned char luid[8] {};
    unsigned long long memLocal = 0;   // the biggest DEVICE_LOCAL heap (on an integrated card: a share of the RAM)
    unsigned long long vramDxgi = 0;   // DXGI's DedicatedVideoMemory (0 = unknown)

    bool Integrada() const { return tipo == 1; }
    bool Dedicada() const { return tipo == 2; }
    // the card's own memory: DXGI's when it knows it, else Vulkan's device-local heap
    unsigned long long Vram() const { return vramDxgi ? vramDxgi : memLocal; }
    std::string Uuid() const
    {
        if (!temUuid) return "";
        char b[40];
        for (int i = 0; i < 16; i++) snprintf(b + i * 2, 3, "%02x", uuid[i]);
        return b;
    }
    // the version the way each maker writes it (NVIDIA 566.36, Intel 101.7076, AMD/others major.minor.patch)
    std::string Driver() const
    {
        char b[48];
        const uint32_t v = driverRaw;
        if (vendor == 0x10DE) snprintf(b, sizeof(b), "%u.%02u", (v >> 22) & 0x3FF, (v >> 14) & 0xFF);
        else if (vendor == 0x8086) snprintf(b, sizeof(b), "%u.%u", v >> 14, v & 0x3FFF);
        else snprintf(b, sizeof(b), "%u.%u.%u", v >> 22, (v >> 12) & 0x3FF, v & 0xFFF);
        return b;
    }
    const char* TipoPt() const { return tipo == 1 ? "integrada" : tipo == 2 ? "dedicada" : tipo == 4 ? "processador" : "outra"; }
    const char* TipoEn() const { return tipo == 1 ? "integrated" : tipo == 2 ? "dedicated" : tipo == 4 ? "CPU" : "other"; }
};

inline std::string GB(unsigned long long b)
{
    char s[32];
    snprintf(s, sizeof(s), "%.1f GB", b / 1073741824.0);
    return s;
}

// the cards (empty = no Vulkan). Creates and destroys a Vulkan instance of its own (~0.1 s): call once and keep the list.
inline std::vector<Placa> Lista()
{
    std::vector<Placa> r;
    HMODULE vk = LoadLibraryW(L"vulkan-1.dll");
    if (!vk) return r;
    using PFN = void (*)();
    using GIPA = PFN(__stdcall*)(void*, const char*);
    struct AppInfo { int sType; const void* pNext; const char* app; uint32_t appV; const char* eng; uint32_t engV; uint32_t api; };
    struct InstInfo { int sType; const void* pNext; uint32_t flags; const AppInfo* app; uint32_t nl; const char* const* l; uint32_t ne; const char* const* e; };
    using Create = int(__stdcall*)(const InstInfo*, const void*, void**);
    using Destroy = void(__stdcall*)(void*, const void*);
    using Enum = int(__stdcall*)(void*, uint32_t*, void**);
    using Props = void(__stdcall*)(void*, void*);
    if (auto gipa = (GIPA)(void*)GetProcAddress(vk, "vkGetInstanceProcAddr"))
    {
        AppInfo ai { 0, nullptr, "Alola PC", 1, "none", 1, (1u << 22) | (1u << 12) };   // (Vulkan 1.1: GetPhysicalDeviceProperties2)
        InstInfo ii { 1, nullptr, 0, &ai, 0, nullptr, 0, nullptr };
        void* inst = nullptr;
        auto create = (Create)gipa(nullptr, "vkCreateInstance");
        if (create && create(&ii, nullptr, &inst) == 0 && inst)
        {
            auto en = (Enum)gipa(inst, "vkEnumeratePhysicalDevices");
            auto pr = (Props)gipa(inst, "vkGetPhysicalDeviceProperties");
            auto pr2 = (Props)gipa(inst, "vkGetPhysicalDeviceProperties2");
            auto mem = (Props)gipa(inst, "vkGetPhysicalDeviceMemoryProperties");
            uint32_t n = 0;
            if (en && pr && en(inst, &n, nullptr) == 0 && n > 0)
            {
                std::vector<void*> d(n);
                if (en(inst, &n, d.data()) >= 0)
                    for (uint32_t i = 0; i < n; i++)
                    {
                        Placa p;
                        p.indice = (int)i;
                        // VkPhysicalDeviceProperties (824 bytes): apiVersion 0, driverVersion 4, vendorID 8, deviceID 12,
                        // deviceType 16, deviceName[256] 20
                        alignas(8) unsigned char b[1024] {};
                        pr(d[i], b);
                        uint32_t api = 0;
                        memcpy(&api, b + 0, 4);
                        memcpy(&p.driverRaw, b + 4, 4);
                        memcpy(&p.vendor, b + 8, 4);
                        memcpy(&p.device, b + 12, 4);
                        memcpy(&p.tipo, b + 16, 4);
                        p.nome.assign((const char*)b + 20, strnlen((const char*)b + 20, 256));
                        // VkPhysicalDeviceIDProperties: the card's UUID (stable: the choice is kept by it) and LUID (DXGI)
                        if (pr2 && api >= ((1u << 22) | (1u << 12)))
                        {
                            struct Id { int sType; void* pNext; unsigned char devUuid[16], drvUuid[16], luid[8]; uint32_t mask, luidOk; };
                            struct P2 { int sType; void* pNext; alignas(8) unsigned char props[1024]; };
                            Id id {};
                            id.sType = 1000071004;   // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES
                            P2 p2 {};
                            p2.sType = 1000059001;   // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2
                            p2.pNext = &id;
                            pr2(d[i], &p2);
                            memcpy(p.uuid, id.devUuid, 16);
                            for (unsigned char c : p.uuid) if (c) p.temUuid = true;
                            if (id.luidOk) { memcpy(p.luid, id.luid, 8); p.temLuid = true; }
                        }
                        // VkPhysicalDeviceMemoryProperties: typeCount 0, types[32] 4, heapCount 260, heaps[16] 264 (size u64, flags u32)
                        if (mem)
                        {
                            alignas(8) unsigned char m[640] {};
                            mem(d[i], m);
                            uint32_t hc = 0;
                            memcpy(&hc, m + 260, 4);
                            for (uint32_t h = 0; h < hc && h < 16; h++)
                            {
                                unsigned long long sz = 0;
                                uint32_t fl = 0;
                                memcpy(&sz, m + 264 + h * 16, 8);
                                memcpy(&fl, m + 264 + h * 16 + 8, 4);
                                if ((fl & 1) && sz > p.memLocal) p.memLocal = sz;   // VK_MEMORY_HEAP_DEVICE_LOCAL_BIT
                            }
                        }
                        r.push_back(p);
                    }
            }
            if (auto ds = (Destroy)gipa(inst, "vkDestroyInstance")) ds(inst, nullptr);
        }
    }
    FreeLibrary(vk);
    // the dedicated memory from DXGI (the Vulkan heap of an integrated card is a share of the RAM)
    if (HMODULE dx = LoadLibraryW(L"dxgi.dll"))
    {
        using CF = HRESULT(WINAPI*)(REFIID, void**);
        if (auto cf = (CF)(void*)GetProcAddress(dx, "CreateDXGIFactory1"))
        {
            IDXGIFactory1* f = nullptr;
            if (SUCCEEDED(cf(__uuidof(IDXGIFactory1), (void**)&f)) && f)
            {
                IDXGIAdapter1* a = nullptr;
                for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++)
                {
                    DXGI_ADAPTER_DESC1 ds {};
                    if (SUCCEEDED(a->GetDesc1(&ds)))
                        for (auto& p : r)
                            if (p.temLuid && memcmp(p.luid, &ds.AdapterLuid, 8) == 0) p.vramDxgi = ds.DedicatedVideoMemory;
                    a->Release();
                }
                f->Release();
            }
        }
        // (dxgi.dll stays loaded: the game asks it for the memory in use later)
    }
    return r;
}

// the cards a player can pick (never the CPU / software ones)
inline int Reais(const std::vector<Placa>& l)
{
    int n = 0;
    for (const auto& p : l) if (p.tipo != 4) n++;
    return n;
}

// the recommended card: the dedicated one with the most memory; else the first that is not the CPU; else 0
inline int Recomendada(const std::vector<Placa>& l)
{
    int best = -1;
    for (const auto& p : l)
        if (p.Dedicada() && (best < 0 || p.Vram() > l[best].Vram())) best = p.indice;
    if (best >= 0) return best;
    for (const auto& p : l) if (p.tipo != 4) return p.indice;
    return 0;
}

// the card to use: the one chosen (config.ini placa_video = its UUID; the name when the UUID is not there any more),
// else the recommended one. -1 = no card at all
inline int Escolhe(const std::vector<Placa>& l, const std::string& uuid, const std::string& nome, bool* achouEscolhida = nullptr)
{
    if (achouEscolhida) *achouEscolhida = false;
    if (l.empty()) return -1;
    if (!uuid.empty())
        for (const auto& p : l) if (p.Uuid() == uuid) { if (achouEscolhida) *achouEscolhida = true; return p.indice; }
    if (!nome.empty())
        for (const auto& p : l) if (p.nome == nome) { if (achouEscolhida) *achouEscolhida = true; return p.indice; }
    return Recomendada(l);
}

// the video memory in use by THIS process and the budget Windows gives it (DXGI, the card's local segment).
// On an integrated card the "local" segment is the share of the RAM it may use.
struct Uso { unsigned long long usado = 0, orcamento = 0; bool ok = false; };
inline Uso UsoMemoria(const Placa& p)
{
    Uso u;
    if (!p.temLuid) return u;
    static IDXGIFactory1* f = nullptr;
    static bool tentou = false;
    if (!tentou)
    {
        tentou = true;
        if (HMODULE dx = LoadLibraryW(L"dxgi.dll"))
        {
            using CF = HRESULT(WINAPI*)(REFIID, void**);
            if (auto cf = (CF)(void*)GetProcAddress(dx, "CreateDXGIFactory1")) cf(__uuidof(IDXGIFactory1), (void**)&f);
        }
    }
    if (!f) return u;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++)
    {
        DXGI_ADAPTER_DESC1 ds {};
        const bool esta = SUCCEEDED(a->GetDesc1(&ds)) && memcmp(p.luid, &ds.AdapterLuid, 8) == 0;
        if (esta)
        {
            IDXGIAdapter3* a3 = nullptr;
            if (SUCCEEDED(a->QueryInterface(__uuidof(IDXGIAdapter3), (void**)&a3)) && a3)
            {
                DXGI_QUERY_VIDEO_MEMORY_INFO mi {};
                if (SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mi)))
                {
                    u.usado = mi.CurrentUsage;
                    u.orcamento = mi.Budget;
                    u.ok = mi.Budget > 0;
                }
                a3->Release();
            }
        }
        a->Release();
        if (esta) break;
    }
    return u;
}

}   // namespace PlacasVideo
