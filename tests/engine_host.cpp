// Offline test: maps the game executable without running its entry point,
// loads the string-table DLL next to it and drives the engine's own text code.
// usage: engine_host GAME_EXE CRES_DLL FONT_FFB OUT_TXT [CSHELL_DLL]
//        engine_host GAME_EXE --order NAME REZ...
// The second form registers the archives in the given order, like repeated -rez options,
// and prints which archive the engine reads NAME from.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_failures;
#define CHECK(x) do { if (!(x)) { ++g_failures; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static std::vector<uint8_t> readFile(const char* name) {
    FILE* f = nullptr;
    std::vector<uint8_t> d;
    if (fopen_s(&f, name, "rb") || !f) { printf("cannot open %s\n", name); exit(2); }
    fseek(f, 0, SEEK_END); d.resize(ftell(f)); rewind(f);
    size_t got = fread(d.data(), 1, d.size(), f); fclose(f);
    if (got != d.size()) exit(2);
    return d;
}

static bool g_starting;  // while the game's static initializers run
static int __cdecl missing() {
    if (g_starting) RaiseException(0xE0000001, 0, 0, nullptr);
    printf("call to an unavailable function\n"); fflush(stdout); ExitProcess(3);
}

static uint8_t* mapImage(const char* name) {
    auto d = readFile(name);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(d.data() + reinterpret_cast<IMAGE_DOS_HEADER*>(d.data())->e_lfanew);
    auto base = reinterpret_cast<uint8_t*>(nt->OptionalHeader.ImageBase);  // set aside by the parent process
    memcpy(base, d.data(), nt->OptionalHeader.SizeOfHeaders);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        memcpy(base + sec[i].VirtualAddress, d.data() + sec[i].PointerToRawData,
               min(sec[i].SizeOfRawData, sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData));
    auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + nt->OptionalHeader.DataDirectory[1].VirtualAddress);
    for (; imp->Name; ++imp) {
        const char* dll = reinterpret_cast<char*>(base + imp->Name);
        HMODULE m = nullptr;
        for (const char* ok : {"kernel32.dll", "user32.dll", "msvcrt.dll", "msvcp60.dll"})
            if (!_stricmp(dll, ok)) m = LoadLibraryA(dll);
        auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto slots = reinterpret_cast<void**>(base + imp->FirstThunk);
        for (int i = 0; names[i].u1.AddressOfData; ++i) {
            void* p = nullptr;
            if (m && !IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal))
                p = reinterpret_cast<void*>(GetProcAddress(m, reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData)->Name));
            slots[i] = p ? p : reinterpret_cast<void*>(missing);
        }
    }
    return base;
}

static void** importSlot(uint8_t* base, const char* wanted) {
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + nt->OptionalHeader.DataDirectory[1].VirtualAddress);
    for (; imp->Name; ++imp) {
        if (!imp->OriginalFirstThunk) continue;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        for (int i = 0; names[i].u1.AddressOfData; ++i)
            if (!IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal) &&
                !strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData)->Name, wanted))
                return reinterpret_cast<void**>(base + imp->FirstThunk) + i;
    }
    return nullptr;
}

// ------------------------------------------------ engine interface stand-ins

struct Vertex { float x, y, z; uint32_t color; float u, v; };
struct Quad { Vertex v[4]; };
struct Fake { void** table; };

static int __fastcall setXYWH(void*, int, Quad* q, float x, float y, float w, float h) {
    q->v[0].x = x; q->v[0].y = y; q->v[1].x = x + w; q->v[1].y = y;
    q->v[2].x = x + w; q->v[2].y = y + h; q->v[3].x = x; q->v[3].y = y + h; return 0;
}
static int __fastcall setUV(void*, int, Quad* q, uintptr_t texture, float u, float v, float w, float h) {
    q->v[0].u = u; q->v[0].v = v; q->v[1].u = w; q->v[1].v = h; q->v[2].z = static_cast<float>(texture); return 0;
}
static int __fastcall clearUV(void*, int, Quad* q, float, float, float, float) { q->v[1].u = 0; return 0; }
static int __fastcall setColor(void*, int, Quad* q, uint32_t c, uint32_t, uint32_t, uint32_t) { q->v[0].color = c; return 0; }
static std::vector<std::string> g_textureNames;
static int __fastcall findTexture(void*, int, uintptr_t* handle, const char* name) {
    g_textureNames.push_back(name); *handle = g_textureNames.size(); return 0;
}
static void* g_genTable[128];
static void* g_drawTable[128];
static void* g_texTable[128];

struct Stream;
struct StreamTable { void* a; void* b; int(__fastcall* read)(Stream*, int, void*, uint32_t); void* c[3]; int(__fastcall* pos)(Stream*, int, uint32_t*); };
struct Stream { StreamTable* table; std::vector<uint8_t> data; size_t at; int missing; };
static int __fastcall streamRead(Stream* s, int, void* p, uint32_t n) {
    if (s->at + n > s->data.size()) { ++s->missing; return 1; }  // the engine asks for one byte more than its own fonts have
    memcpy(p, &s->data[s->at], n); s->at += n; return 0;
}
static int __fastcall streamPos(Stream* s, int, uint32_t* p) { *p = static_cast<uint32_t>(s->at); return 0; }

struct WideString { uint16_t *begin, *end, *limit; };
struct Text {
    std::vector<uint16_t> wide; WideString s;
    explicit Text(const std::string& t) {
        for (unsigned char c : t) wide.push_back(c);
        wide.push_back(0);
        s = {wide.data(), wide.data() + wide.size() - 1, wide.data() + wide.size()};
    }
};

template <class R, class... A> static R method(void* self, int slot, A... a) {
    return reinterpret_cast<R(__fastcall*)(void*, int, A...)>((*static_cast<void***>(self))[slot])(self, 0, a...);
}
template <class T> static T& field(void* p, int o) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + o); }

static std::string gb(const wchar_t* w) {
    char b[4096]; int n = WideCharToMultiByte(936, 0, w, -1, b, sizeof b, nullptr, nullptr); return std::string(b, n - 1);
}

static uint8_t* g_base;
static std::vector<int> lineEnds(void* poly) {
    std::vector<int> r;
    int* head = field<int*>(poly, 0x8C);
    for (int* n = reinterpret_cast<int*>(head[0]); n != head; n = reinterpret_cast<int*>(n[0])) r.push_back(n[2]);
    return r;
}
static void* makeText(void* font, const std::string& s, int wrap, int height) {
    Text t(s);
    uint8_t factory[8] = {0, 0, 0, 0, 1};
    // font, text, x, y, alignment
    void* poly = reinterpret_cast<void*(__fastcall*)(void*, int, void*, WideString*, float, float, int)>(0x55DEF0)(factory, 0, font, &t.s, 0.f, 0.f, 0);
    method<int>(poly, 0xAC / 4, wrap);
    field<int>(poly, 0x7C) = height; field<int>(poly, 0x80) = height;
    method<int>(poly, 0x94 / 4); method<int>(poly, 0x88 / 4);
    return poly;
}
static size_t length(void* poly) { return field<uint16_t*>(poly, 0x18) - field<uint16_t*>(poly, 0x14); }

// Starts this program again with the game's address range already reserved.
static HMODULE g_cres;
static const char* state() { return reinterpret_cast<const char*(*)()>(GetProcAddress(g_cres, "LocalizationState"))(); }

static int relaunch(const char* game) {
    auto d = readFile(game);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(d.data() + reinterpret_cast<IMAGE_DOS_HEADER*>(d.data())->e_lfanew);
    SetEnvironmentVariableA("ENGINE_HOST_CHILD", "1");
    for (int attempt = 0; attempt < 20; ++attempt) {
        STARTUPINFOA si{sizeof si};
        PROCESS_INFORMATION pi;
        std::string command = GetCommandLineA();
        if (!CreateProcessA(nullptr, &command[0], nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) return 2;
        if (!VirtualAllocEx(pi.hProcess, reinterpret_cast<void*>(nt->OptionalHeader.ImageBase), nt->OptionalHeader.SizeOfImage,
                            MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) {
            TerminateProcess(pi.hProcess, 4);
            continue;
        }
        ResumeThread(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 2;
        GetExitCodeProcess(pi.hProcess, &code);
        return static_cast<int>(code);
    }
    printf("address range is taken\n");
    return 4;
}

static LONG CALLBACK crashed(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    printf("access violation at %p, address %p\n", e->ExceptionRecord->ExceptionAddress, reinterpret_cast<void*>(e->ExceptionRecord->ExceptionInformation[1]));
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void initialize() {
    *reinterpret_cast<int*>(0x5EC7A4) = *reinterpret_cast<int*>(0x5EC7A8) = -1;  // use the plain _onexit
    g_starting = true;
    int skipped = 0;
    for (auto f = reinterpret_cast<void(__cdecl**)()>(0x5A8000); f < reinterpret_cast<void(__cdecl**)()>(0x5A9164); ++f) {
        if (!*f) continue;
        __try { (*f)(); } __except (EXCEPTION_EXECUTE_HANDLER) { ++skipped; }  // graphics and sound are not available
    }
    g_starting = false;
    if (skipped) printf("%d initializers skipped\n", skipped);
}

static int resourceOrder(const char* name, char** archives, int count) {
    static uint8_t manager[0x2000];
    initialize();
    AddVectoredExceptionHandler(1, crashed);
    field<uintptr_t>(manager, 0) = 0x589520;
    method<int>(manager, 1);
    std::vector<int> loaded(count);
    std::vector<void*> trees(count);
    int opened = 0;
    method<int>(manager, 6, archives, count, loaded.data(), &opened);
    if (opened != count) { printf("only %d of %d archives opened\n", opened, count); return 1; }
    int i = 0;  // the list starts with the archive registered last
    for (auto n = field<void*>(manager, 8); n != manager + 4; n = field<void*>(n, 4)) trees[count - ++i] = field<void*>(field<void*>(n, 8), 12);
    struct { int type; const char* name; int id; } ref = {0, name, 0};
    void* found = method<void*>(manager, 9, &ref, 0xFF);
    if (!found) { printf("%s: not found\n", name); return 1; }
    for (i = 0; i < count; ++i)
        if (trees[i] == field<void*>(found, 0x10)) printf("%s: %s\n", name, archives[i]);
    return 0;
}

// On its own: the compiler does not expect a call inside assembly code to change the SSE registers.
__declspec(noinline) static int runPromptHook(uint8_t* hook, uint8_t* prompts, int tall) {
    int kept;
    __asm {
        push esi
        mov esi, prompts
        mov edx, tall
        mov eax, 16
        call hook
        mov kept, eax
        pop esi
    }
    return kept;
}

// ------------------------------------------------ enlarged parts of the display

struct Draw { DWORD type; UINT count, size; float x[4], y[4]; };
static std::vector<Draw> g_draws;
static int g_seen[2];
static float g_seenScale[2];
static uint8_t* g_screen;
static void* g_deviceTable[256];
static Fake g_device{g_deviceTable};
static void* __cdecl currentDevice() { return &g_device; }
static HRESULT WINAPI deviceDraw(void*, DWORD type, UINT count, const uint8_t* v, UINT size) {
    Draw d{type, count, size};
    for (int i = 0; i < 4; ++i, v += size) { memcpy(&d.x[i], v, 4); memcpy(&d.y[i], v + 4, 4); }
    g_draws.push_back(d);
    return 0;
}
static HRESULT WINAPI deviceTwo(void*, DWORD) { return 0; }
static HRESULT WINAPI deviceThree(void*, DWORD, DWORD) { return 0; }
static HRESULT WINAPI deviceFour(void*, DWORD, DWORD, DWORD) { return 0; }
static void __cdecl noTexture() {}
// What the loading screen does in a thread of its own while a part works: draw a frame.
static uint8_t* g_otherPart;
static uint8_t* g_otherDrawing;
static DWORD WINAPI drawOther(void*) {
    method<int>(g_otherDrawing, 0x5C / 4, g_otherPart + 0x2C, 1);
    return 0;
}
static void __fastcall seeScreen(void*, int) {
    if (g_otherPart) {
        HANDLE thread = CreateThread(nullptr, 0, drawOther, nullptr, 0, nullptr);
        CHECK(thread && WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0);
        if (thread) CloseHandle(thread);
    }
    memcpy(g_seen, g_screen + 0x4C, 8);
    memcpy(g_seenScale, g_screen + 0x44, 8);
}

// Runs the changed instructions of the texture loader (0x465E41) with its registers and stack.
static uint8_t* g_sizeNote = reinterpret_cast<uint8_t*>(0x465E41);
static __declspec(naked) uint8_t* __cdecl runSizeNote(void*, void*, int, int) {
    __asm {
        push esi
        push ebx
        mov ebx, g_sizeNote
        add ebx, [ebx + 1]
        add ebx, 5
        mov esi, [esp + 0Ch]
        mov edx, [esp + 10h]
        mov eax, [esp + 14h]
        mov ecx, [esp + 18h]
        push edx
        sub esp, 10h
        call ebx
        add esp, 14h
        mov eax, ecx
        pop ebx
        pop esi
        ret
    }
}

// The game's own armour display, through its own method table, drawn by the engine's own code.
static void testElements(uint8_t* code) {
    static uint8_t drawing[0x4000], interfaceManager[0x29000], client[0x2000], part[0x400], screen[0x100], player[0x100], state[0x1000], cross[0x200];
    for (auto& slot : g_deviceTable) slot = reinterpret_cast<void*>(missing);
    g_deviceTable[0x14C / 4] = reinterpret_cast<void*>(deviceDraw);
    // View, vertex format and shader; transforms, render states, textures; texture stages, samplers.
    for (int i : {0xBC, 0xC0, 0x164, 0x170}) g_deviceTable[i / 4] = reinterpret_cast<void*>(deviceTwo);
    for (int i : {0xB0, 0xB4, 0xE4, 0xE8, 0x100, 0x104}) g_deviceTable[i / 4] = reinterpret_cast<void*>(deviceThree);
    for (int i : {0x108, 0x10C, 0x110, 0x114}) g_deviceTable[i / 4] = reinterpret_cast<void*>(deviceFour);
    static void* device = &g_device;
    *reinterpret_cast<void***>(0x5D9AA8) = &device;
    *reinterpret_cast<void**>(0x5D5E90) = reinterpret_cast<void*>(currentDevice);
    *reinterpret_cast<void**>(0x5D5EAC) = *reinterpret_cast<void**>(0x5D5EB0) = reinterpret_cast<void*>(noTexture);
    field<uint32_t>(drawing, 0) = 0x587A10;
    g_screen = screen;
    interfaceManager[0x28BC0] = 1;
    field<uint8_t*>(code, 0x270154) = drawing;
    field<uint8_t*>(code, 0x271BDC) = interfaceManager;
    field<uint8_t*>(code, 0x2714D4) = client;
    field<uint8_t*>(code, 0x271774) = screen;
    field<uint8_t*>(code, 0x2716B0) = player;
    field<uint8_t*>(player, 0x28) = state;
    state[0x876] = 1;
    void* table[16];
    memcpy(table, code + 0x1EAC1C, sizeof table);
    table[6] = reinterpret_cast<void*>(seeScreen);
    struct { int width, height, seenWide, seenTall; float mark; } const pictures[] = {
        {640, 480, 640, 480, 32}, {800, 600, 800, 600, 32}, {1280, 720, 1280, 720, 32}, {1920, 1080, 1280, 720, 48},
        {1600, 1200, 1280, 960, 40}, {2560, 1440, 1280, 720, 64}, {3440, 1440, 1720, 720, 64}, {3840, 2160, 1280, 720, 96}, {7680, 4320, 1280, 720, 192}};
    for (auto& picture : pictures) {
        field<float>(screen, 0x44) = picture.width / 640.f;
        field<float>(screen, 0x48) = picture.height / 480.f;
        field<int>(screen, 0x4C) = picture.width;
        field<int>(screen, 0x50) = picture.height;
        uint8_t before[sizeof screen];
        memcpy(before, screen, sizeof screen);
        memset(part, 0, sizeof part);
        field<void*>(part, 0) = table;
        part[0x10] = 1;
        field<float>(part, 0x14) = -1;
        g_seen[0] = g_seen[1] = 0;
        method<int>(part, 5);  // update: the picture has changed, so it asks for a new layout
        CHECK(g_seen[0] == picture.seenWide && g_seen[1] == picture.seenTall);
        CHECK(g_seenScale[0] == picture.seenWide / 640.f && g_seenScale[1] == picture.seenTall / 480.f);
        CHECK(!memcmp(before, screen, sizeof screen));
        // A frame that touches the right and bottom edges of the picture the part sees.
        const float right = static_cast<float>(picture.seenWide), bottom = static_cast<float>(picture.seenTall);
        method<int>(drawing, 0xB8 / 4, part + 0x2C, right - 100, bottom - 50, 100.f, 50.f);
        g_draws.clear();
        method<int>(part, 4);
        CHECK(g_draws.size() == 1);
        if (g_draws.size() == 1) {
            const Draw& d = g_draws[0];
            const float scale = picture.mark / 32;
            CHECK(d.size == 0x1C && fabsf(d.x[1] - picture.width) < 0.01f && fabsf(d.y[2] - picture.height) < 0.01f);
            CHECK(fabsf(d.x[1] - d.x[0] - 100 * scale) < 0.01f && fabsf(d.y[2] - d.y[1] - 50 * scale) < 0.01f);
        }
        CHECK(field<float>(part, 0x2C) == right - 100);  // the part keeps its own numbers
        CHECK(!memcmp(before, screen, sizeof screen));
        // The same frame drawn by anything else stays as it is.
        g_draws.clear();
        field<int>(drawing, 0xC) = 1;
        method<int>(drawing, 0x5C / 4, part + 0x2C, 1);
        CHECK(g_draws.size() == 1 && g_draws[0].x[0] == right - 100);
        // So does a frame drawn by another thread while the part is at work.
        g_draws.clear();
        g_otherPart = part;
        g_otherDrawing = drawing;
        field<float>(part, 0x14) = -1;
        method<int>(part, 5);
        g_otherPart = nullptr;
        CHECK(g_draws.size() == 1 && g_draws[0].x[0] == right - 100);
        CHECK(!memcmp(before, screen, sizeof screen));

        g_draws.clear();
        field<float>(cross, 0x7C) = 1;
        reinterpret_cast<void(__fastcall*)(void*)>(code + 0x25629 + field<int32_t>(code, 0x25625))(cross);
        CHECK(g_draws.size() == 1 && g_draws[0].x[1] - g_draws[0].x[0] == 40);
        CHECK(*field<float*>(code, 0x25B01) == picture.mark && *field<float*>(code, 0x25B0B) == picture.mark);
    }
    // The loader notes the old size of an enlarged texture, and the engine's own interface reports it,
    // also when the pixels are gone: asking for the size may not load anything.
    static uint8_t texture[0x60], data[0x100];
    static Fake sizes{reinterpret_cast<void**>(0x587B38)};
    CHECK(sizes.table[6] == reinterpret_cast<void*>(0x4222E0));
    CHECK(field<uint8_t>(reinterpret_cast<void*>(0x465E41), 0) == 0xE8);
    struct { const char* text; uint32_t width, height; } const notes[] = {{"", 256, 128}, {"DetailTex 1", 256, 128}, {"Enlarged 4", 64, 32}, {"Enlarged 2", 128, 64}, {"Enlarged 0", 256, 128}};
    for (auto& note : notes) {
        strcpy_s(reinterpret_cast<char*>(data + 0x2C), 0x80, note.text);
        memset(texture, 0, sizeof texture);
        CHECK(runSizeNote(texture, data, 256, 128) == texture + 0x2C);
        field<uint16_t>(texture, 0x24) = 0x4000;  // size known
        uint32_t width = 0, height = 0;
        CHECK(reinterpret_cast<int(__stdcall*)(void*, uint32_t*, uint32_t*)>(sizes.table[6])(texture, &width, &height) == 0);
        CHECK(width == note.width && height == note.height);
        CHECK(!field<void*>(texture, 0));
    }
    printf("enlarged parts: %zu pictures\n", _countof(pictures));
}

// The upgrade screen: what is under the mouse has to be what is drawn there. The scene shows one unit
// as (half the picture / tan(half the view angle)) / 320 pixels.
static float g_angles[2];
static float __fastcall readVariable(void*, void*, uint32_t which) { return g_angles[which - 1]; }
// The objectives panel, placed by the game's own code: objectives, a line with the word for tasks, tasks.
// Every text of the game takes the place of an objective and of a task; nothing may touch its neighbour.
static void testObjectives(uint8_t* code, HMODULE cres, void* font) {
    static uint8_t panel[0x3000];
    const int values[][2] = {{0x2C, 10}, {0x30, 250}, {0x34, 250}, {0x38, 480}, {0x54, 8}, {0x74, 42},
                             {0x2438, 13}, {0x243C, 5}, {0x2440, 15}, {0x2444, 11}, {0x2850, 4}, {0x2854, 26}, {0x2858, 15}, {0x285C, 4}};
    for (auto& v : values) field<int>(panel, v[0]) = v[1];
    const int frame[9][4] = {{1, 128, 4, 153}, {6, 128, 101, 153}, {103, 128, 115, 153}, {1, 155, 4, 158}, {}, {},
                             {1, 160, 4, 163}, {6, 160, 101, 163}, {103, 160, 115, 163}};
    memcpy(panel + 0x564, frame, sizeof frame);
    field<int>(g_screen, 0x50) = 720;
    auto create = [&](const wchar_t* t, int size) { void* p = makeText(font, gb(t), 0, size); method<int>(p, 0x7C / 4, size); return p; };
    auto top = [](void* p) {
        float y = 1e9f;
        for (size_t i = 0; i < length(p); ++i) if (field<uint16_t*>(p, 0x14)[i] > ' ') y = (std::min)(y, field<Quad*>(p, 4)[i].v[0].y);
        return y;
    };
    auto bottom = [](void* p) {
        float y = -1e9f;
        for (size_t i = 0; i < length(p); ++i) if (field<uint16_t*>(p, 0x14)[i] > ' ') y = (std::max)(y, field<Quad*>(p, 4)[i].v[2].y);
        return y;
    };
    void *title = create(L"目标", 28), *divider = create(L"任务", 24), *objective = create(L"字", 24), *task = create(L"字", 24);
    field<void*>(panel, 0x1738) = title; field<void*>(panel, 0x173C) = divider;
    field<void*>(panel, 0x1740) = objective; field<void*>(panel, 0x1768) = task;
    field<int>(panel, 0x1C) = field<int>(panel, 0x24) = 1;
    auto place = reinterpret_cast<void(__fastcall*)(void*)>(code + 0x35D60);
    // The line has a hole from 19 of its 137 picture units left of the middle to 19 right of it, and the
    // word must stand in it with room on both sides, at the same height.
    float leftRoom = 0, rightRoom = 0, offMiddle = 0;
    auto wordTouches = [&] {
        struct Plain { struct { float x, y, z, u, v; } v[4]; uint32_t color; };  // one colour for all corners
        const Plain& line = field<Plain>(panel, 0x16E4);
        const float unit = (line.v[1].x - line.v[0].x) / 137, middle = line.v[0].x + 68.5f * unit;
        const Quad* word = field<Quad*>(divider, 4);
        const size_t n = length(divider);
        leftRoom = word[0].v[0].x - (middle - 19 * unit);
        rightRoom = middle + 19 * unit - word[n - 1].v[1].x;
        offMiddle = (line.v[0].y + line.v[2].y) / 2 - (top(divider) + 24 * 0.465f);
        return leftRoom < 3 || rightRoom < 3 || std::fabs(offMiddle) > 1;
    };
    int texts = 0, wrapped = 0, wrong = 0;
    for (UINT id = 1; id < 65535; ++id) {
        const wchar_t* line = nullptr;
        const int n = LoadStringW(cres, id, reinterpret_cast<LPWSTR>(&line), 0);
        if (n < 4 || n > 60) continue;
        const std::string s = gb(std::wstring(line, n).c_str());
        if (s.find('<') != std::string::npos || s.find('\n') != std::string::npos) continue;
        method<int>(objective, 0x0C / 4, s.c_str());
        method<int>(task, 0x0C / 4, s.c_str());
        place(panel);
        ++texts;
        wrapped += lineEnds(objective).size() > 1;
        // The bar of the title ends 7 units above the box, whose upper edge the frame keeps at +8.
        const float bar = static_cast<float>(field<int>(panel, 0x2818 + 8) - 33);
        const float inkTop = top(title) + 28 * 0.10f, inkBottom = top(title) + 28 * 0.83f;
        if (bottom(title) > top(objective) || bottom(objective) > top(divider) || bottom(divider) > top(task) ||
            bottom(task) > field<int>(panel, 0x2818 + 8) + field<int>(panel, 0x2818 + 0x10) ||
            inkTop < bar + 1 || inkBottom > bar + 25 || wordTouches()) {
            if (!wrong++) printf("FAIL objectives, text %u: title %g to %g, bar %g, objective %g to %g, divider %g to %g, task %g to %g\n", id, top(title),
                                 bottom(title), bar, top(objective), bottom(objective), top(divider), bottom(divider), top(task), bottom(task));
        }
    }
    g_failures += wrong;
    printf("divider: %g and %g units free beside the word, line %g below its middle\n", leftRoom, rightRoom, offMiddle);
    printf("objectives: %d texts placed, %d on two or more lines, %d wrong\n", texts, wrapped, wrong);
    CHECK(texts > 2000 && wrapped > 500);
}

template <class F> static F called(uint8_t* code, uint32_t site) {
    CHECK(code[site] == 0xE8 || code[site] == 0xE9);
    return reinterpret_cast<F>(code + site + 5 + field<int32_t>(code, site + 1));
}
static int __fastcall setColour(void*, void*, uint32_t) { return 0; }
static void testUpgradeScreen(uint8_t* code) {
    static uint8_t screen[0x100], rings[2][0x200], button[0x500], data[0x200], marks[0x200], panel[0x800];
    static void* engineTable[0xAC / 4];
    static void* engine = engineTable;
    engineTable[0xA8 / 4] = reinterpret_cast<void*>(readVariable);
    static void* titleTable[8];
    static void* title = titleTable;
    titleTable[7] = reinterpret_cast<void*>(setColour);
    field<void**>(panel, 0x768) = field<void**>(panel, 0x76C) = &title;
    uint8_t* const before = field<uint8_t*>(code, 0x271774);
    field<uint8_t*>(code, 0x271774) = screen;
    for (uint32_t i = 0; i < 2; ++i) {
        uint8_t* variable = code + (i ? 0x271B44 : 0x271B50);
        field<uint32_t>(variable, 0) = i + 1;
        field<void**>(variable, 4) = &engine;
    }
    typedef int(__thiscall* Place)(void*, int, int, float, float, int);
    typedef int(__thiscall* Point)(void*, int, int);
    typedef void(__thiscall* Plain)(void*);
    struct { int width, height; float angle; } const pictures[] = {
        {640, 480, 90}, {1600, 1200, 90}, {1280, 800, 100.4f}, {1920, 1080, 106}, {2560, 1440, 106}, {3840, 2160, 106}, {3840, 2160, 90}, {3440, 1440, 121}};
    int points = 0;
    for (auto& p : pictures) {
        field<float>(screen, 0x44) = p.width / 640.f;
        field<float>(screen, 0x48) = p.height / 480.f;
        field<int>(screen, 0x4C) = p.width;
        field<int>(screen, 0x50) = p.height;
        g_angles[0] = p.angle;
        g_angles[1] = 75;
        const float half = 3.14159265f / 360, ux = p.width / 2.f / tanf(p.angle * half) / 320, uy = p.height / 2.f / tanf(75 * half) / 320;
        const float mx = p.width / 2.f, my = p.height / 2.f;
        struct { uint32_t site; float inner, outer, seen; } const kinds[] = {{0x849BC, 118, 166, 177}, {0x9A050, 178, 226, 238}};
        for (int k = 0; k < 2; ++k) {
            uint8_t* ring = rings[k];
            auto& kind = kinds[k];
            memset(ring, 0, sizeof rings[k]);
            called<Place>(code, kind.site)(ring, 320, 240, kind.inner, kind.outer, 24);
            for (int again = 0; again < 2; ++again) {
                CHECK(abs(field<int>(ring, 0x3C) - p.width / 2) <= 1 && abs(field<int>(ring, 0x40) - p.height / 2) <= 1);  // the game cuts fractions
                CHECK(fabsf(field<float>(ring, 0x4C) - kind.inner * ux) < 0.1f && fabsf(field<float>(ring, 0x50) - kind.outer * ux) < 0.1f);
                called<Plain>(code, again ? 0x9A273 : 0x889EB)(ring);  // the picture has changed
            }
            field<int>(ring, 0x5C) = -1;
            for (int degrees = 5; degrees < 360; degrees += 30)
                for (float r : {kind.inner - 4, kind.inner + 4, 0.5f * (kind.inner + kind.seen), kind.seen - 4, kind.seen + 4}) {
                    const float a = degrees * 2 * half;
                    called<Point>(code, 0x224E)(ring, static_cast<int>(mx + r * ux * cosf(a)), static_cast<int>(my - r * uy * sinf(a)));
                    CHECK((ring[0x65] != 0) == (r > kind.inner && r < kind.seen));
                    if (ring[0x65]) CHECK(fabsf(field<float>(ring, 0x20) - a) < 0.02f);
                    ++points;
                }
        }
        // The round buttons as their data give them; in the scene 1.045 times as far out.
        for (auto& c : {std::pair<int, int>{146, 140}, {491, 140}, {320, 439}}) {
            memset(button, 0, sizeof button);
            field<int>(data, 0x48) = c.first;
            field<int>(data, 0x4C) = c.second;
            field<int>(data, 0x50) = 24;
            data[0x2C] = 1;
            field<uint8_t*>(button, 4) = data;
            called<Plain>(code, 0x88A4D)(button);
            CHECK(fabsf(field<int>(button, 0x10) - (mx + (c.first - 320) * ux * 1.045f)) <= 1);
            CHECK(fabsf(field<int>(button, 0x14) - (my + (c.second - 240) * uy * 1.045f)) <= 1);
            CHECK(fabsf(field<int>(button, 0x18) - 24 * ux * 1.045f) <= 1);
            data[0x2C] = 0;  // not available: no area at all
            called<Plain>(code, 0x88A4D)(button);
            CHECK(field<int>(button, 0x10) == 0 && field<int>(button, 0x18) == 0);
        }
        called<Plain>(code, 0x88A34)(marks);
        marks[0] = 1;
        for (float r : {-124.f, -113.f, -100.f, 100.f, 113.f, 124.f}) {
            reinterpret_cast<Point>(code + 0x53040)(marks, static_cast<int>(mx + r * ux), static_cast<int>(my));
            CHECK((marks[3] != 0) == (fabsf(r) == 113));
        }
        // The enlarged panel: it knows its rectangles in the picture it sees.
        const float scale = (std::max)(1.f, (std::min)(p.width / 1280.f, p.height / 720.f));
        const int r[] = {200, 150, 400, 500, 450, 150, 650, 500};
        memcpy(panel + 0x0C, r, sizeof r);
        panel[9] = 1;
        for (uint32_t site : {0x86646u, 0xA8536u, 0x87ED7u, 0xA8567u})
            for (int x : {190, 210, 390, 410, 440, 460, 640, 660}) {
                called<Point>(code, site)(panel, static_cast<int>(x * scale), static_cast<int>(300 * scale));
                CHECK((panel[0xA] != 0) == (x > 200 && x < 400) && (panel[0xB] != 0) == (x > 450 && x < 650));
                ++points;
            }
    }
    CHECK(**reinterpret_cast<float**>(code + 0x53D45) == 14 && **reinterpret_cast<float**>(code + 0x53AA5) == 14);
    // mov eax, [esi+48Ch] now calls a function that keeps the other registers.
    for (uint32_t site : {0x53E0Fu, 0x53AD5u}) {
        field<int>(button, 0x48C) = 873;
        field<int>(screen, 0x50) = 2160;
        void* own = called<void*>(code, site);
        int bottom, c, d;
        uint8_t* object = button;
        __asm {
            push esi
            mov esi, object
            mov ecx, 11h
            mov edx, 22h
            call own
            mov bottom, eax
            mov c, ecx
            mov d, edx
            pop esi
        }
        CHECK(bottom == 862 && c == 0x11 && d == 0x22 && code[site + 5] == 0x90);
    }
    memset(code + 0x271B44, 0, 8);
    memset(code + 0x271B50, 0, 8);
    field<uint8_t*>(code, 0x271774) = before;
    printf("upgrade screen: %d mouse positions\n", points);
}

// The engine's own notification (0x446DB0: an interface goes away, 0x446EB0: another one is there), with
// a holder that is there, an empty place and one whose module is no longer loaded.
static int g_told[2];
static void __fastcall toldGone(void*, int) { ++g_told[0]; }
static void __fastcall toldChanged(void*, int, void*) { ++g_told[1]; }
static void testHolders() {
    struct List { uint32_t count, room; void** items; };
    static void* table[] = {nullptr, reinterpret_cast<void*>(toldGone), reinterpret_cast<void*>(toldChanged)};
    static void* holder = table;
    void* unloaded = VirtualAlloc(nullptr, 0x1000, MEM_RESERVE, PAGE_NOACCESS);
    CHECK(unloaded != nullptr);
    void* holders[] = {&holder, unloaded, nullptr, &holder};
    int first = 0, second = 0;
    void* interfaces[] = {&first, &second};
    List known{2, 2, interfaces}, told{4, 4, holders}, waiting{0, 0, nullptr};
    static uint8_t entry[0x40];
    field<List*>(entry, 0x0C) = &known;
    field<List*>(entry, 0x10) = &told;
    field<List*>(entry, 0x18) = &waiting;
    auto change = reinterpret_cast<void(__fastcall*)(void*, int, void*)>(0x446EB0);
    auto remove = reinterpret_cast<void(__fastcall*)(void*, int, void*)>(0x446DB0);
    change(entry, 0, &first);
    CHECK(g_told[0] == 0 && g_told[1] == 2);
    remove(entry, 0, &first);  // the other one takes its place
    CHECK(g_told[0] == 0 && g_told[1] == 4 && field<void*>(entry, 0x14) == &second);
    remove(entry, 0, &second);  // none is left
    CHECK(g_told[0] == 2 && g_told[1] == 4 && !field<void*>(entry, 0x14));
    VirtualFree(unloaded, 0, MEM_RELEASE);
}

// The list of resolutions, made by the game's own code from modes like those of a wide display.
struct Mode { uint8_t names[0x104]; uint32_t width, height, depth; Mode* next; };
static Mode g_modes[7];
static Mode* __cdecl allModes() { return g_modes; }
static void __cdecl freeModes(Mode*) {}
static void testResolutions(uint8_t* code) {
    const uint32_t sizes[][3] = {{3840, 2160, 32}, {640, 480, 32}, {1920, 1080, 32}, {1920, 1080, 32}, {512, 384, 32}, {1920, 1200, 16}, {1024, 768, 32}};
    for (int i = 0; i < 7; ++i) {
        g_modes[i].names[0] = 1;
        g_modes[i].width = sizes[i][0]; g_modes[i].height = sizes[i][1]; g_modes[i].depth = sizes[i][2];
        g_modes[i].next = i < 6 ? &g_modes[i + 1] : nullptr;
    }
    static void* client[0x100];
    client[0x58 / 4] = reinterpret_cast<void*>(allModes);
    client[0x5C / 4] = reinterpret_cast<void*>(freeModes);
    void* before = field<void*>(code, 0x270178);
    field<void*>(code, 0x270178) = client;
    static uint8_t menu[0x1000];
    reinterpret_cast<void(__fastcall*)(void*)>(code + 0x5BE50)(menu);
    field<void*>(code, 0x270178) = before;
    const uint32_t want[][2] = {{640, 480}, {1024, 768}, {1920, 1080}, {3840, 2160}};
    const uint32_t count = field<uint32_t>(menu, 0xA04);
    CHECK(count == 4);
    auto list = field<uint32_t*>(menu, 0xA00);
    for (uint32_t i = 0; i < count && i < 4; ++i) CHECK(list[i * 3] == want[i][0] && list[i * 3 + 1] == want[i][1]);
    printf("resolutions: %u\n", count);
}

// The engine's own code that prepares the keyboard (0x4328C0), with 30 bound keys on a keyboard, or with
// other buttons. Offset 88 means F12 to the Steam overlay: it must be F12, no bound key; all keep their number.
struct KeyFormat { DWORD size, objectSize, flags, dataSize, count; struct { const GUID* type; DWORD offset, kind, flags; } * objects; };
static std::vector<DWORD> g_offsets, g_kinds;
struct KeyEvent { DWORD offset, data, time, sequence, extra; };
static HRESULT WINAPI keyEvents(void*, DWORD, KeyEvent* events, DWORD* count, DWORD) {
    const DWORD offsets[] = {84, 88, 89, 88, 92};
    for (DWORD i = 0; i < 5; ++i) events[i] = {offsets[i], 0x80, i, i, 0};
    *count = 5;
    return 0;
}
static HRESULT WINAPI keyDevice1(void*) { return 0; }
static HRESULT WINAPI keyDevice3(void*, DWORD, void*) { return 0; }
static HRESULT WINAPI keyFormat(void*, KeyFormat* format) {
    g_offsets.clear(); g_kinds.clear();
    for (DWORD i = 0; i < format->count; ++i) { g_offsets.push_back(format->objects[i].offset); g_kinds.push_back(format->objects[i].kind); }
    return 0;
}
static HRESULT WINAPI keyState(void*, DWORD size, uint8_t* state) {
    memset(state, 0, size);
    for (DWORD at : g_offsets) state[at] = 0x80;  // every key is held down
    return 0;
}
static void testKeys() {
    static void* table[0x20];
    for (auto& t : table) t = reinterpret_cast<void*>(missing);
    table[0x14 / 4] = table[0x18 / 4] = reinterpret_cast<void*>(keyDevice3);
    table[0x1C / 4] = table[0x20 / 4] = reinterpret_cast<void*>(keyDevice1);
    table[0x24 / 4] = reinterpret_cast<void*>(keyState);
    table[0x2C / 4] = reinterpret_cast<void*>(keyFormat);
    table[0x28 / 4] = reinterpret_cast<void*>(keyEvents);
    static void* device = table;
    static uint8_t input[0x400], keys[30][0x180];
    for (bool keyboard : {true, false}) {
        memset(input, 0, sizeof input);
        memset(keys, 0, sizeof keys);
        field<void*>(input, 0) = &device;
        field<uint8_t>(input, 0x80) = keyboard ? 0x13 : 0x12;
        field<void*>(input, 0x8C) = keys[0];
        for (int i = 0; i < 30; ++i) {
            field<void*>(keys[i], 0) = keys[(i + 29) % 30];
            field<void*>(keys[i], 4) = keys[(i + 1) % 30];
            sprintf_s(reinterpret_cast<char*>(keys[i] + 8), 0x40, "key %d", i);
            sprintf_s(reinterpret_cast<char*>(keys[i] + 0x6C), 0x40, "##%d", i);
            field<DWORD>(keys[i], 0xD0) = 0x0C;  // a button
            memcpy(keys[i] + 0xD4, reinterpret_cast<void*>(keyboard ? 0x58C3F0 : 0x58C400), 16);
        }
        CHECK((reinterpret_cast<int(__cdecl*)(void*)>(0x4328C0)(input) & 0xFF) == 1);
        CHECK(g_offsets.size() == (keyboard ? 31u : 30u));
        if (keyboard) CHECK(g_offsets[30] == 88 && g_kinds[30] == 0x580C);
        // The engine's two reads of the changes: those of F12 are left out, and only on the keyboard.
        for (uint32_t site : {0x432024u, 0x432061u}) {
            CHECK(*reinterpret_cast<uint8_t*>(site) == 0xE8);
            auto read = reinterpret_cast<HRESULT(WINAPI*)(void*, DWORD, KeyEvent*, DWORD*, DWORD)>(site + 5 + *reinterpret_cast<int32_t*>(site + 1));
            KeyEvent events[8]{};
            DWORD count = 8;
            CHECK(read(&device, sizeof(KeyEvent), events, &count, 0) == 0 && count == (keyboard ? 3u : 5u));
            if (keyboard) CHECK(events[0].offset == 84 && events[1].offset == 89 && events[1].sequence == 2 && events[2].offset == 92);
        }
        for (DWORD i = 0; i < 30; ++i) {
            CHECK(g_offsets[i] == i * 4 + (keyboard && i == 22));
            CHECK(field<void*>(input, 0x90 + g_offsets[i] / 4 * 4) == keys[i]);
            CHECK(field<float>(keys[i], 0xEC) == 128);
        }
    }
}

template <class... A> static HRESULT comCall(void* object, int index, A... args) {
    return (*reinterpret_cast<HRESULT(WINAPI***)(void*, A...)>(object))[index](object, args...);
}
// The same with the real DirectInput: it has to accept the format with F12 in it.
static void testRealKeyboard() {
    HMODULE lib = LoadLibraryA("dinput.dll");
    auto create = lib ? reinterpret_cast<HRESULT(WINAPI*)(HINSTANCE, DWORD, void**, void*)>(GetProcAddress(lib, "DirectInputCreateA")) : nullptr;
    void *input = nullptr, *device = nullptr;
    static const GUID kKeyboard = {0x6F1D2B61, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    if (!create || create(GetModuleHandleA("kernel32.dll"), 0x0700, &input, nullptr) < 0 ||
        comCall(input, 3, &kKeyboard, &device, static_cast<void*>(nullptr)) < 0) {
        printf("real keyboard: not available\n");
        return;
    }
    HWND window = CreateWindowA("STATIC", "", 0, 0, 0, 1, 1, nullptr, nullptr, nullptr, nullptr);
    CHECK(comCall(device, 13, window, 2 | 8) == 0);  // non-exclusive, background
    static uint8_t state0[0x400], keys[30][0x180];
    field<void*>(state0, 0) = device;
    field<uint8_t>(state0, 0x80) = 0x13;
    field<void*>(state0, 0x8C) = keys[0];
    for (int i = 0; i < 30; ++i) {
        field<void*>(keys[i], 0) = keys[(i + 29) % 30];
        field<void*>(keys[i], 4) = keys[(i + 1) % 30];
        sprintf_s(reinterpret_cast<char*>(keys[i] + 8), 0x40, "key %d", i);
        sprintf_s(reinterpret_cast<char*>(keys[i] + 0x6C), 0x40, "##%d", i);
        field<DWORD>(keys[i], 0xD0) = 0x0C | (i + 2) << 8;
        memcpy(keys[i] + 0xD4, reinterpret_cast<void*>(0x58C3F0), 16);
    }
    CHECK((reinterpret_cast<int(__cdecl*)(void*)>(0x4328C0)(state0) & 0xFF) == 1);
    uint8_t pressed[120];
    CHECK(comCall(device, 9, 120, pressed) == 0);
    printf("real keyboard: accepted\n");
}

// The music's file objects: after the last user has let go, the memory stays and answers "failed".
static void testStreams() {
    auto stream = static_cast<uint8_t*>(reinterpret_cast<void*(__cdecl*)(size_t)>(0x424710)(0x14));
    CHECK(stream);
    field<uint32_t>(stream, 0) = 0x588378; field<uint32_t>(stream, 4) = 0x588368;
    field<void*>(stream, 8) = nullptr; field<long>(stream, 0xC) = 1; field<void*>(stream, 0x10) = nullptr;
    char data[8];
    ULONG read = 0;
    CHECK(comCall(stream, 2) == 0);                                  // let go: the last user
    CHECK(field<uint32_t>(stream, 0) == 0x588378 && field<long>(stream, 0xC) > 1000);
    CHECK(static_cast<uint32_t>(comCall(stream, 3, data, 8, &read)) == 0x80004005);  // read
    CHECK(comCall(stream, 2) != 0 && field<uint32_t>(stream, 0) == 0x588378);       // and let go once more
    printf("music streams: kept after the last user\n");
}

// Every property of every level goes through the engine's own branch, with the plug-in's hook in it.
static uint32_t g_after;
__declspec(naked) static void __cdecl select(void*, uint32_t, uint32_t) {  // stack of the reader, type, address
    __asm {
        push ebp
        push ebx
        push esi
        push edi
        mov eax, [esp + 18h]
        mov ecx, [esp + 1Ch]
        mov edx, [esp + 14h]
        mov g_after, esp
        mov esp, edx
        jmp ecx
    }
}
__declspec(naked) static void selected() {
    __asm {
        mov esp, g_after
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret
    }
}
struct Value { std::string kind, name; uint32_t type; std::string raw; };
static std::vector<std::vector<Value>> readLevel(const std::string& path) {
    std::vector<std::vector<Value>> result;
    std::vector<uint8_t> d;
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") || !f) return result;
    fseek(f, 0, SEEK_END); d.resize(ftell(f)); rewind(f);
    if (fread(d.data(), 1, d.size(), f) != d.size()) d.clear();
    fclose(f);
    if (d.size() < 8 || field<uint32_t>(d.data(), 0) != 85) return result;
    size_t at = field<uint32_t>(d.data(), 4);
    auto text = [&] { size_t n = field<uint16_t>(d.data(), at); std::string s(reinterpret_cast<char*>(&d[at + 2]), n); at += 2 + n; return s; };
    result.resize(field<uint32_t>(d.data(), at)); at += 4;
    for (auto& object : result) {
        at += 2;
        std::string kind = text();
        object.resize(field<uint32_t>(d.data(), at)); at += 4;
        for (auto& v : object) {
            v.kind = kind; v.name = text(); v.type = d[at];
            size_t size = field<uint16_t>(d.data(), at + 5); at += 7;
            v.raw.assign(reinterpret_cast<char*>(&d[at]), size); at += size;
            if (!v.type) v.raw = v.raw.substr(2);
        }
    }
    return result;
}
static void testLevels(const std::string& folder) {
    auto table = reinterpret_cast<uint32_t*>(0x46EB1C);
    uint32_t kept[8];
    DWORD old;
    VirtualProtect(table, sizeof kept, PAGE_EXECUTE_READWRITE, &old);
    memcpy(kept, table, sizeof kept);
    for (int i = 0; i < 8; ++i) table[i] = reinterpret_cast<uint32_t>(selected);
    static uint8_t stack[0x10000 + 0x3000];
    uint8_t* frame = stack + 0x10000;
    auto resize = reinterpret_cast<void(__thiscall*)(void*, uint32_t, const uint8_t*)>(0x42FFD0);
    int levels = 0, changed = 0;
    size_t properties = 0;
    std::vector<std::string> folders = {folder};
    WIN32_FIND_DATAA find;
    for (size_t k = 0; k < folders.size(); ++k) {
        HANDLE h = FindFirstFileA((folders[k] + "\\*").c_str(), &find);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            std::string name = find.cFileName, path = folders[k] + "\\" + name;
            if (name[0] == '.') continue;
            if (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { folders.push_back(path); continue; }
            if (name.size() < 4 || _stricmp(name.c_str() + name.size() - 4, ".dat")) continue;
            auto level = readLevel(path);
            levels += !level.empty();
            for (size_t i = 0; i < level.size(); ++i)
                for (const Value& v : level[i]) {
                    ++properties;
                    const uint8_t zero = 0;
                    resize(frame + 0x28, static_cast<uint32_t>(v.raw.size()) + 1, &zero);
                    memcpy(field<uint8_t*>(frame, 0x28), v.raw.c_str(), v.raw.size() + 1);  // the engine ends a text with 0
                    field<uint32_t>(frame, 0x4C) = static_cast<uint32_t>(level.size());
                    field<uint32_t>(frame, 0x44) = static_cast<uint32_t>(i);
                    strcpy_s(reinterpret_cast<char*>(frame + 0x2F0), 0x100, v.name.c_str());
                    strcpy_s(reinterpret_cast<char*>(frame + 0x670), 0x100, v.kind.c_str());
                    select(frame, v.type, 0x46E493);
                    auto now = field<char*>(frame, 0x28);
                    std::string after = v.type ? std::string(now, v.raw.size()) : std::string(now);
                    std::string before = v.type ? v.raw : std::string(v.raw.c_str());
                    if (after != before) {
                        ++changed;
                        std::string shown = v.type ? std::to_string(field<float>(now, 0)) : after;
                        printf("  %s %zu %s %s = %s\n", name.c_str(), i, v.kind.c_str(), v.name.c_str(), shown.c_str());
                    }
                }
        } while (FindNextFileA(h, &find));
        FindClose(h);
    }
    memcpy(table, kept, sizeof kept);
    printf("levels: %d, properties: %zu, changed: %d\n", levels, properties, changed);
    CHECK(levels > 35 && changed == 37);
}

// The input line for names: the game's own code types, deletes and reads text in a made-up edit line.
static void __fastcall ignoreCall(void*, void*) {}
// A list of objects with a lamp in it, through the engine's RenderObjects, while the option for dynamic lights is off.
static bool __fastcall drawLamp(void*, void*, void* camera, int mode, void** objects, int count, float time) {
    CHECK(camera && mode == 2 && count == 1 && time == 0.5f);
    reinterpret_cast<void(__cdecl*)(void*)>(0x54D470)(objects[0]);  // what the engine does with a light it meets
    return true;
}
static bool __cdecl rendererReady() { return true; }
static void testLamps() {
    static uint8_t camera[0x400], lamp[0x400];
    camera[0xA8] = 5;
    void* objects[] = {lamp};
    int &option = *reinterpret_cast<int*>(0x5DAC2C), &lights = *reinterpret_cast<int*>(0x5DA164);
    void*& ready = *reinterpret_cast<void**>(0x5D5EC8);
    int& renderer = *reinterpret_cast<int*>(0x5D5E74);
    const int oldOption = option, oldLights = lights, oldRenderer = renderer;
    void* oldReady = ready;
    ready = reinterpret_cast<void*>(rendererReady);
    renderer = 1;
    auto body = reinterpret_cast<uint8_t*>(0x40F430);
    uint8_t kept[5];
    DWORD old;
    memcpy(kept, body, 5);
    VirtualProtect(body, 5, PAGE_EXECUTE_READWRITE, &old);
    body[0] = 0xE9;
    *reinterpret_cast<int32_t*>(body + 1) = static_cast<int32_t>(reinterpret_cast<uint8_t*>(drawLamp) - (body + 5));
    for (int value : {0, 1}) {
        option = value;
        lights = 0;
        CHECK(reinterpret_cast<int(__cdecl*)(void*, void**, int, float)>(0x4949A0)(camera, objects, 1, 0.5f) == 0);
        CHECK(lights == 1 && option == value);
        lights = 0;  // outside of a list the option decides
        reinterpret_cast<void(__cdecl*)(void*)>(0x54D470)(lamp);
        CHECK(lights == value);
    }
    memcpy(body, kept, 5);
    option = oldOption, lights = oldLights, renderer = oldRenderer, ready = oldReady;
    printf("lamps: count in lists of objects\n");
}

static void testNames(uint8_t* code, void* font) {
    static void* table[0x100 / 4];
    for (auto& entry : table) entry = reinterpret_cast<void*>(ignoreCall);
    static uint8_t edit[0x200], parent[4];
    static char stored[80];
    field<void*>(edit, 0) = table;
    field<float>(edit, 0x28) = 1;
    field<void*>(edit, 0x44) = field<void*>(edit, 0x48) = parent;
    field<uint8_t>(edit, 0x4C) = 16;
    field<void*>(edit, 0x54) = makeText(font, "", 0, 16);
    field<uint16_t>(edit, 0x58) = 39;
    field<void*>(edit, 0x5C) = stored;
    using Raw = struct { uint16_t *begin, *end, *limit; };
    auto read = [&] {  // the copy the dialog hands on, and the direct one; both take the low bytes
        Raw r{};
        reinterpret_cast<void*(__fastcall*)(void*, void*, Raw*)>(code + 0x1CBAD0)(edit, nullptr, &r);
        std::string out;
        for (uint16_t* c = r.begin; c < r.end; ++c) { CHECK(*c < 0x100); out += static_cast<char>(*c); }
        memset(stored, 0x55, sizeof stored);
        reinterpret_cast<int(__fastcall*)(void*, void*, int)>(code + 0x1CB520)(edit, nullptr, 1);
        CHECK(out == stored);
        return out;
    };
    auto type = [&](const std::string& s) { for (char c : s) reinterpret_cast<int(__fastcall*)(void*, void*, unsigned)>(code + 0x1CC060)(edit, nullptr, static_cast<uint8_t>(c)); };
    auto rub = [&] { reinterpret_cast<int(__fastcall*)(void*, void*, int, int)>(code + 0x1CBF50)(edit, nullptr, 8, 0); };
    auto set = [&](const std::string& s) {
        auto b = static_cast<uint16_t*>(calloc(64, 2));  // the game keeps it for its own small strings
        for (size_t i = 0; i <= s.size(); ++i) b[i] = static_cast<uint8_t>(s.c_str()[i]);
        reinterpret_cast<int(__fastcall*)(void*, void*, Raw)>(code + 0x1CB970)(edit, nullptr, Raw{b, b + s.size(), b + 64});
    };
    const std::string level = gb(L"程序整合");
    set(level);
    CHECK(read() == level && field<uint16_t>(edit, 0x5A) == 4);
    type(" 2");
    CHECK(read() == level + " 2" && field<uint16_t>(edit, 0x5A) == 6);
    rub(); rub(); rub();
    CHECK(read() == gb(L"程序整") && field<uint16_t>(edit, 0x5A) == 3);
    set("abc"); type("d"); rub(); rub();
    CHECK(read() == "ab" && field<uint16_t>(edit, 0x5A) == 2);
    auto system = [](const wchar_t* t) {  // as Windows sends it: in the code page of the system
        char out[128];
        BOOL lost = FALSE;
        WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, t, -1, out, sizeof out, nullptr, &lost);
        return lost ? std::string() : std::string(out);
    };
    if (!system(L"中文字一新").empty()) {
        set("");
        type(system(L"中文一"));
        CHECK(read() == gb(L"中文一") && field<uint16_t>(edit, 0x5A) == 3);
        field<uint16_t>(edit, 0x5A) = 1;  // in the middle
        type(system(L"新"));
        CHECK(read() == gb(L"中新文一") && field<uint16_t>(edit, 0x5A) == 2);
        rub();
        CHECK(read() == gb(L"中文一") && field<uint16_t>(edit, 0x5A) == 1);
        set("");
        type(system(std::wstring(30, L'字').c_str()));
        CHECK(read() == gb(std::wstring(19, L'字').c_str()));
        type("xyz");
        CHECK(read().size() == 39);
        printf("names: typed in code page %u\n", GetACP());
    } else printf("names: code page %u has no Chinese, typing not tested\n", GetACP());
    static int (__fastcall* typeAt)(void*, void*, unsigned) = reinterpret_cast<int(__fastcall*)(void*, void*, unsigned)>(code + 0xC0450);
    static uint8_t screens[0xF800];  // the interface with a dialog open that has a text box
    static void* editTable[0x100 / 4];
    for (auto& entry : editTable) entry = reinterpret_cast<void*>(ignoreCall);
    editTable[0x5C / 4] = code + 0x1CC060;
    field<void*>(edit, 0) = editTable;
    field<int>(screens, 0x614) = 1;
    field<int>(screens + 0x7C, 0x594) = 2;
    field<void*>(screens + 0x7C, 0x588) = edit;
    WNDCLASSA kind{};
    kind.lpszClassName = "names";
    kind.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_CHAR) return typeAt(screens, nullptr, static_cast<unsigned>(w)), 0;
        return DefWindowProcA(h, m, w, l);
    };
    RegisterClassA(&kind);
    HWND window = CreateWindowExA(WS_EX_TOOLWINDOW, "names", "", WS_POPUP, -900, -900, 9, 9, nullptr, nullptr, nullptr, nullptr);
    SetActiveWindow(window);
    set("");
    CHECK(reinterpret_cast<WNDPROC>(GetWindowLongA(window, GWL_WNDPROC)) != kind.lpfnWndProc);  // the plugin listens
    SendMessageA(window, WM_CHAR, 'a', 1);
    CHECK(read() == "a");
    if (!system(L"中").empty()) {
        for (char c : system(L"中")) SendMessageA(window, WM_CHAR, static_cast<uint8_t>(c), 1);
        CHECK(read() == "a" + gb(L"中"));
    }
    SendMessageA(window, WM_CHAR, 0x1B, 1);
    CHECK(field<uint16_t>(edit, 0x5A) == (system(L"中").empty() ? 1 : 2));
    DestroyWindow(window);
}

int main(int argc, char** argv) {
    if (argc < 5) return 2;
    if (!GetEnvironmentVariableA("ENGINE_HOST_CHILD", nullptr, 0)) return relaunch(argv[1]);
    SetConsoleOutputCP(65001);
    g_base = mapImage(argv[1]);
    if (!strcmp(argv[2], "--order")) {
        int r = resourceOrder(argv[3], argv + 4, argc - 4);
        fflush(stdout);
        TerminateProcess(GetCurrentProcess(), r);
    }
    void* host = nullptr;
    auto peb = reinterpret_cast<uint8_t*>(__readfsdword(0x30));
    host = field<void*>(peb, 8);
    field<void*>(peb, 8) = g_base;  // GetModuleHandle(NULL) now names the game
    HMODULE shell = argc > 5 ? LoadLibraryA(argv[5]) : nullptr;
    const bool chosen = GetEnvironmentVariableA("ENGINE_HOST_LIMIT", nullptr, 0) != 0;
    if (chosen) *reinterpret_cast<float*>(0x5D4470) = 60;  // the player's own MaxFPS
    HMODULE cres = g_cres = LoadLibraryA(argv[2]);
    if (!cres) { printf("cres did not load: %lu\n", GetLastError()); return 2; }
    printf("state: %s\n", reinterpret_cast<const char*(*)()>(GetProcAddress(cres, "LocalizationState"))());

    CHECK(*reinterpret_cast<float*>(0x5D4470) == (chosen ? 60 : 99));
    {   // the engine's own wait is replaced: a call, then a jump past it to 40DF32
        auto site = reinterpret_cast<uint8_t*>(0x40DE55);
        int32_t jump;
        memcpy(&jump, site + 6, 4);
        CHECK(site[0] == 0xE8 && site[5] == 0xE9 && 0x40DE5F + jump == 0x40DF32);
    }
    testHolders();
    testStreams();
    testKeys();
    testRealKeyboard();
    char worlds[MAX_PATH];
    if (GetEnvironmentVariableA("ENGINE_HOST_WORLDS", worlds, sizeof worlds)) testLevels(worlds);
    if (shell) {
        testResolutions(reinterpret_cast<uint8_t*>(shell));
        // The loading screen's thread no longer calls its frame directly.
        const uint8_t* call = reinterpret_cast<uint8_t*>(shell) + 0x157723;
        int32_t distance;
        memcpy(&distance, call + 1, 4);
        CHECK(call[0] == 0xE8 && call + 5 + distance != reinterpret_cast<uint8_t*>(shell) + 0x157750);
        CHECK(strstr(state(), " music=1 "));
        CHECK(strstr(state(), " loading=1 "));
        CHECK(strstr(state(), " lamps=1 "));
    }

    auto Padding = reinterpret_cast<int(*)(int, int, int)>(GetProcAddress(cres, "LocalizationPadding"));
    CHECK(Padding(1009, 1920, 1080) == 8 && Padding(1009, 1680, 1050) == 5 && Padding(1009, 1600, 1200) == 0);
    CHECK(Padding(22593, 1366, 768) == 14 && Padding(22593, 1280, 800) == 16 && Padding(22593, 1280, 1024) == 19);

    // --- strings through the game's own import slots
    for (uint8_t* module : {g_base, reinterpret_cast<uint8_t*>(shell)}) {
        if (!module) continue;
        auto load = importSlot(module, "LoadStringA"); auto format = importSlot(module, "FormatMessageA");
        CHECK(load && format);
        if (!load || !format) continue;
        auto LoadA = *reinterpret_cast<int(WINAPI**)(HINSTANCE, UINT, LPSTR, int)>(load);
        auto FormatA = *reinterpret_cast<DWORD(WINAPI**)(DWORD, LPCVOID, DWORD, DWORD, LPSTR, DWORD, va_list*)>(format);
        CHECK(reinterpret_cast<void*>(LoadA) != GetProcAddress(GetModuleHandleA("user32.dll"), "LoadStringA"));
        char b[1024];
        for (UINT id = 1, seen = 0; id < 65535 && seen < 20000; ++id) {
            const wchar_t* w = nullptr;
            int n = LoadStringW(cres, id, reinterpret_cast<LPWSTR>(&w), 0);
            if (n <= 0) continue;
            ++seen;
            BOOL lost = FALSE;
            WideCharToMultiByte(936, WC_NO_BEST_FIT_CHARS, w, n, nullptr, 0, nullptr, &lost);
            if (lost) continue;  // Latin-1 leftovers
            std::string want = gb(std::wstring(w, n).c_str());
            int pad = Padding(id, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
            want.insert(0, pad, '\n');
            char big[8192];
            int k = LoadA(cres, id, big, sizeof big);
            if (k != static_cast<int>(want.size()) || memcmp(big, want.data(), k)) { ++g_failures; printf("FAIL string %u\n", id); }
        }
        std::string f = gb(L"拾取%1!s!，数量%2!d!%%"), name = gb(L"数据盘");
        DWORD args[] = {reinterpret_cast<DWORD>(name.c_str()), 42};
        DWORD k = FormatA(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, f.c_str(), 0, 0, b, sizeof b, reinterpret_cast<va_list*>(args));
        CHECK(std::string(b, k) == gb(L"拾取数据盘，数量42%"));
        char* p = nullptr; va_list v = reinterpret_cast<va_list>(args);
        k = FormatA(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ALLOCATE_BUFFER, f.c_str(), 0, 0, reinterpret_cast<char*>(&p), 0x500, &v);
        CHECK(p && std::string(p, k) == gb(L"拾取数据盘，数量42%"));
        LocalFree(p);
        k = FormatA(FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ARGUMENT_ARRAY, f.c_str(), 0, 0, b, 4, reinterpret_cast<va_list*>(args));
        CHECK(k == 2);  // never half a character
    }

    // --- font
    for (auto t : {g_genTable, g_drawTable, g_texTable}) for (int i = 0; i < 128; ++i) t[i] = reinterpret_cast<void*>(missing);
    static Fake gen{g_genTable}, draw{g_drawTable}, tex{g_texTable};
    g_drawTable[0xBC / 4] = reinterpret_cast<void*>(setXYWH);
    g_genTable[0xCC / 4] = reinterpret_cast<void*>(setUV);
    g_genTable[0xD0 / 4] = reinterpret_cast<void*>(clearUV);
    g_genTable[0x100 / 4] = reinterpret_cast<void*>(setColor);
    g_texTable[2] = reinterpret_cast<void*>(findTexture);
    *reinterpret_cast<void**>(0x5E9A60) = &tex;
    *reinterpret_cast<void**>(0x5E9A94) = &draw;
    *reinterpret_cast<void**>(0x5E97DC) = &gen;
    static uint8_t font[0x2000];
    field<uint32_t>(font, 0) = 0x58DC88;
    StreamTable st{}; st.read = streamRead; st.pos = streamPos;
    Stream stream{&st, readFile(argv[3]), 0, 0};
    CHECK((method<int>(font, 0x40 / 4, &stream) & 0xFF) == 1);
    CHECK(stream.at == stream.data.size() && stream.missing == 1);
    printf("font: height %d, %zu textures, first %s\n", method<int>(font, 0x10 / 4) & 0xFFFF, g_textureNames.size(), g_textureNames[0].c_str());

    // --- text objects
    const int h = method<int>(font, 0x10 / 4) & 0xFFFF;
    void* p = makeText(font, "Hello world", 0, h);
    CHECK(length(p) == 11);
    p = makeText(font, gb(L"中文<color 255 0 0>红色</color>abc"), 0, h);
    printf("tagged length %zu\n", length(p));
    CHECK(field<uint16_t*>(p, 0x14)[0] == 0xD6D0);
    // A text object that has shown Chinese characters from several textures, then nothing: the engine
    // draws a text with one texture by its length (+24h set), otherwise from the lists of the old text.
    for (const wchar_t* t : {L"将难度设为简单，可随时更改。", L"Easy"})
        for (const char* empty : {"", "<color 255 0 0>"}) {
            p = makeText(font, gb(t), 0, h);
            method<int>(p, 0x0C / 4, empty);
            CHECK(length(p) == 0 && field<uint8_t>(p, 0x24) == 1);
            method<int>(p, 0x0C / 4, gb(t).c_str());
            CHECK(length(p) > 0);
        }
    Text w(gb(L"中文abc"));
    int width = method<int>(font, 0x38 / 4, &w.s);
    CHECK(width > 2 * h - 8);

    struct Case { const wchar_t* text; int wrap, height; } cases[] = {
        {L"欢迎来到ENCOM的数字世界，杰特·布拉德利。请立刻前往“存档终端”，下载权限（6级）；然后关闭防火墙！", 300, 25},
        {L"The quick brown fox jumps over the lazy dog near the I/O tower.", 300, 25},
        {L"中文与English混排时，长单词supercalifragilistic不能从中间断开，标点也不能放在行首。\n第二段：Ma3a已上线。", 260, 20},
        {L"<color 255 200 0>警告：</color>检测到<color 255 0 0>感染程序</color>，请使用磁盘原语清除它们，恢复系统。", 220, 25},
    };
    FILE* out = nullptr;
    if (fopen_s(&out, argv[4], "w") || !out) return 2;
    for (auto& t : g_textureNames) fprintf(out, "T %s\n", t.c_str());
    for (auto& c : cases) {
        p = makeText(font, gb(c.text), c.wrap, c.height);
        method<int>(p, 0x84 / 4); method<int>(p, 0x90 / 4, 0, -1);
        size_t n = length(p);
        auto text = field<uint16_t*>(p, 0x14);
        auto q = field<Quad*>(p, 4);
        auto ends = lineEnds(p);
        fprintf(out, "S %d %d\n", c.wrap, c.height);
        float right = 0;
        for (size_t i = 0; i < n; ++i) {
            if (text[i] <= ' ') continue;
            right = max(right, q[i].v[1].x);
            fprintf(out, "Q %g %g %g %g %g %g %g %g %g %08x\n", q[i].v[0].x, q[i].v[0].y, q[i].v[2].x, q[i].v[2].y,
                    q[i].v[2].z, q[i].v[0].u, q[i].v[0].v, q[i].v[1].u, q[i].v[1].v, q[i].v[0].color);
        }
        printf("wrap %d: %zu chars, %zu lines, right edge %.0f\n", c.wrap, n, ends.size(), right);
        CHECK(right <= c.wrap);
        CHECK(ends.size() > 1);
        const uint16_t bad[] = {0xA3AC, 0xA1A3, 0xA3A1, 0xA3BB, 0xA3A9, 0xA1B1, 0};
        for (int e : ends)
            if (e + 1 < static_cast<int>(n)) for (int i = 0; bad[i]; ++i) CHECK(text[e + 1] != bad[i]);
        for (size_t i = 0; i + 1 < n && c.text[0] == L'中'; ++i)
            for (int e : ends) if (static_cast<int>(i) == e) CHECK(!(isalpha(min(text[i], 255)) && text[i] < 256 && text[i + 1] < 256 && isalpha(text[i + 1])));
    }
    fclose(out);
    // Every subtitle, laid out the way the game does it: created empty, text, then
    // width. Each line has to sit in the middle of its box, also in a used object.
    for (int scale : {1, 3, 6}) {
        const int wrap = 320 * scale;
        void* used = nullptr;
        int lines = 0, wrapped = 0, lonely = 0, unread = 0;
        for (UINT id = 10000; id < 65535; ++id) {
            const wchar_t* line = nullptr;
            int n = LoadStringW(cres, id, reinterpret_cast<LPWSTR>(&line), 0);
            if (n <= 0) continue;
            std::string s = gb(std::wstring(line, n).c_str());
            for (int pass = 0; pass < 2; ++pass) {
                void* poly = used;
                if (!pass || !used) {
                    Text blank("");
                    uint8_t factory[8] = {0, 0, 0, 0, 1};
                    poly = reinterpret_cast<void*(__fastcall*)(void*, int, void*, WideString*, float, float, int)>(0x55DEF0)(factory, 0, font, &blank.s, 0.f, 0.f, 3);
                    method<int>(poly, 0x7C / 4, 16 * scale);
                    if (!used) used = poly;
                }
                method<int>(poly, 0x0C / 4, s.c_str());
                method<int>(poly, 0xAC / 4, wrap);
                method<int>(poly, 0x10 / 4, 0.f, 0.f);
                auto text = field<uint16_t*>(poly, 0x14);
                auto q = field<Quad*>(poly, 4);
                int first = 0, count = static_cast<int>(length(poly));
                auto ends = lineEnds(poly);
                if (!pass && ends.size() > 1) {
                    ++wrapped;
                    int start = ends[ends.size() - 2] + 1, shown = 0;
                    for (int i = start; i < count; ++i) shown += text[i] > ' ';
                    bool chinese = false;
                    for (int i = start; i < count; ++i) chinese |= text[i] > 0xFF;
                    if (chinese && start > 0 && text[start - 1] != '\n' && shown < 3) { ++lonely; printf("subtitle %u leaves %d characters on the last line\n", id, shown); }
                    if (ends.size() > 2) ++unread;
                    if (argc > 6 && scale == 1) {
                        FILE* list = nullptr;
                        if (!fopen_s(&list, argv[6], "ab") && list) {
                            fprintf(list, "%u|", id);
                            int from = 0;
                            for (int e : ends) {
                                for (int i = from; i <= e && i < count; ++i) {
                                    if (text[i] > 0xFF) fputc(text[i] >> 8, list);
                                    if (text[i] >= ' ') fputc(text[i] & 0xFF, list);
                                }
                                fputc('/', list);
                                from = e + 1;
                            }
                            fputc('\n', list);
                            fclose(list);
                        }
                    }
                }
                for (int e : ends) {
                    float left = 1e9f, right = -1e9f;
                    for (int i = first; i <= e && i < count; ++i)
                        if (text[i] > ' ') { left = min(left, q[i].v[0].x); right = max(right, q[i].v[1].x); }
                    first = e + 1;
                    if (right < left) continue;
                    ++lines;
                    float off = (left + right - wrap) / 2 / scale;
                    if (left < -1 || right > wrap + scale || off < -4 || off > 4) {
                        ++g_failures;
                        printf("FAIL subtitle %u, scale %d: %.0f to %.0f of %d\n", id, scale, left, right, wrap);
                    }
                }
            }
        }
        printf("subtitles at %dx: %d lines centred, %d texts wrap, %d have more than two lines\n", scale, lines, wrapped, unread);
        CHECK(lonely == 0);
        CHECK(lines > 4000);
    }
    if (shell) {
        auto code = reinterpret_cast<uint8_t*>(shell);
        CHECK(strstr(reinterpret_cast<const char*(*)()>(GetProcAddress(cres, "LocalizationState"))(), "subtitles=1 messages=1 prompts=1 elements=1"));
        CHECK(code[0xF3B00] == 3 && code[0xF3A83] == 0xE8 && code[0xF3A88] == 0x90);
        uint8_t subtitle[0x100] = {};
        field<int>(subtitle, 0x48) = field<int>(subtitle, 0x54) = 200;
        field<int>(subtitle, 0x4C) = 270; field<int>(subtitle, 0x58) = 300;
        field<uint16_t>(subtitle, 0x50) = 256; field<uint16_t>(subtitle, 0x5C) = 400;
        uint8_t* hook = code + 0xF3A88 + field<int32_t>(code, 0xF3A84);
        uint8_t* object = subtitle;
        int kept;
        __asm {
            push esi
            mov esi, object
            mov eax, 16
            call hook
            mov kept, eax
            pop esi
        }
        CHECK(kept == 16 && subtitle[0x34] == 16 && subtitle[0x35] == 16);
        CHECK(field<int>(subtitle, 0x48) == 160 && field<int>(subtitle, 0x54) == 120);
        CHECK(field<uint16_t>(subtitle, 0x50) == 320 && field<uint16_t>(subtitle, 0x5C) == 400);
        CHECK(field<int>(subtitle, 0x4C) == 270 && field<int>(subtitle, 0x58) == 300);

        for (int site : {0x153248, 0x1532B6, 0x153314, 0x153383}) CHECK(code[site] == 0x8B && code[site + 1] == 0x48 && code[site + 2] == 0x44);

        static uint8_t screen[0x100], prompts[0x500];
        *reinterpret_cast<uint8_t**>(code + 0x271774) = screen;
        hook = code + 0x33A51 + field<int32_t>(code, 0x33A4D);
        CHECK(code[0x33A4C] == 0xE8 && code[0x33A51] == 0x90);
        struct { int width, height, wide, tall; } const pictures[] = {
            {3840, 2160, 390, 195}, {1920, 1080, 195, 98}, {1280, 720, 130, 65}, {800, 600, 130, 65}, {3440, 1440, 260, 130}};
        for (auto& picture : pictures) {
            field<float>(screen, 0x44) = picture.width / 640.f;
            field<float>(screen, 0x48) = picture.height / 480.f;
            field<int>(prompts, 0x3FC) = 130;
            field<int>(prompts, 0x400) = 0;
            kept = runPromptHook(hook, prompts, 65);
            const int wide = field<int>(prompts, 0x3FC), tall = field<int>(prompts, 0x400);
            if (kept != 16 || wide != picture.wide || tall != picture.tall) { ++g_failures; printf("FAIL prompts at %dx%d: %dx%d, eax %d\n", picture.width, picture.height, wide, tall, kept); }
        }
    }
    AddVectoredExceptionHandler(1, crashed);
    if (shell) testElements(reinterpret_cast<uint8_t*>(shell));
    if (shell) testObjectives(reinterpret_cast<uint8_t*>(shell), cres, font);
    if (shell) testUpgradeScreen(reinterpret_cast<uint8_t*>(shell));
    testLamps();
    if (shell) { CHECK(strstr(state(), " names=1 ")); testNames(reinterpret_cast<uint8_t*>(shell), font); }
    // Long text is cut at 1022 characters by the engine; it must not crash.
    p = makeText(font, std::string(500, 'a') + gb(std::wstring(900, L'字').c_str()), 400, h);
    printf("long text keeps %zu characters\n", length(p));
    CHECK(length(p) == 1023);
    field<void*>(peb, 8) = host;
    printf(g_failures ? "%d FAILED\n" : "all checks passed\n", g_failures);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), g_failures ? 1 : 0);
}
