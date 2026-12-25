// Test only: loaded into the running game by load_loop. Starts one level after another on the game's own
// thread and tells load_loop through shared memory how far it got. Nothing of this is installed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

struct Shared {
    volatile LONG beat;      // GetTickCount of the last message the game's thread handled for the probe
    volatile LONG loads;     // levels started
    volatile LONG state;     // 0 waiting for the game, 1 running
    volatile LONG lastLoadMs;
    char level[128];
    // Uses of the engine's list of loaded textures: load one, release one, release all that are on the
    // graphics card; by the game's first thread and by any other. overlaps: one thread came in while
    // the other was inside.
    volatile LONG first[3], other[3], overlaps;
};

namespace {
Shared* g_shared;
HWND g_window;
WNDPROC g_previous;
uint8_t* g_shell;
std::vector<std::string> g_levels;
DWORD g_smoothSince, g_lastTick, g_started;
DWORD g_stay = 4000, g_need = 10000;
bool g_active;
constexpr UINT kSetUp = WM_APP + 0x3A7;
constexpr UINT kLoad = WM_APP + 0x3A9;
constexpr UINT_PTR kTimer = 0x7E57;
bool g_remote;  // TRON2_PROBE_REMOTE: nothing happens by itself, kLoad loads the line of the list given in wParam

void startNext() {
    if (g_levels.empty()) return;
    const std::string& name = g_levels[g_shared->loads % g_levels.size()];
    strcpy_s(g_shared->level, name.c_str());
    // As the game's own menu does: 1006C0C8.
    void* profile = *reinterpret_cast<void**>(g_shell + 0x27291C);
    void* missions = *reinterpret_cast<void**>(g_shell + 0x272928);
    if (!profile || !missions) return;
    reinterpret_cast<void(__thiscall*)(void*)>(g_shell + 0xDDCD0)(profile);
    InterlockedIncrement(&g_shared->loads);
    g_started = GetTickCount();
    // A line of the list is a level, or one of the menu's ways to load a saved game.
    if (name == "@continue") reinterpret_cast<char(__thiscall*)(void*)>(g_shell + 0xE1D30)(missions);
    else if (name == "@quick") reinterpret_cast<char(__thiscall*)(void*)>(g_shell + 0xE1C80)(missions);
    else if (!name.compare(0, 5, "@slot")) reinterpret_cast<char(__thiscall*)(void*, int)>(g_shell + 0xE1D90)(missions, atoi(name.c_str() + 5));
    else reinterpret_cast<char(__thiscall*)(void*, const char*)>(g_shell + 0xE1AD0)(missions, name.c_str());
}

DWORD g_play, g_menu;
bool g_playing, g_inMenu;

// TRON2_PROBE_PHASE: the music is read by a thread of Windows every half second. The next load starts at
// a chosen moment of that rhythm, a few milliseconds later every time, so that after some loads the end
// of the level's music has met every moment of it.
DWORD g_phaseStep;
volatile LONG g_lastMusicRead;
using StreamRead = HRESULT(WINAPI*)(void*, void*, ULONG, ULONG*);
StreamRead g_streamReadBefore;
DWORD g_firstThreadForRead;
HRESULT WINAPI noteMusicRead(void* stream, void* to, ULONG size, ULONG* read) {
    if (GetCurrentThreadId() != g_firstThreadForRead) g_lastMusicRead = static_cast<LONG>(GetTickCount());
    return g_streamReadBefore(stream, to, size, read);
}
void waitForPhase() {
    static DWORD turn;
    auto slot = reinterpret_cast<StreamRead*>(0x588384);
    if (!g_streamReadBefore) {
        g_firstThreadForRead = GetCurrentThreadId();
        g_streamReadBefore = *slot;
        DWORD old;
        VirtualProtect(slot, 4, PAGE_READWRITE, &old);
        *slot = noteMusicRead;
        VirtualProtect(slot, 4, old, &old);
        return;
    }
    const DWORD wanted = (turn++ * g_phaseStep) % 500, start = GetTickCount();
    if (start - static_cast<DWORD>(g_lastMusicRead) > 1500) return;  // no music is being read
    while (GetTickCount() - start < 700 && (GetTickCount() - static_cast<DWORD>(g_lastMusicRead)) % 500 != wanted) Sleep(0);
}
LRESULT CALLBACK probeProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == kSetUp) {
        SetTimer(window, kTimer, 100, nullptr);
        return 0;
    }
    if (message == kLoad && g_remote) {
        g_shared->loads = static_cast<LONG>(w);
        startNext();
        return 0;
    }
    if (message == WM_TIMER && w == kTimer) {
        const DWORD now = GetTickCount();
        g_shared->beat = static_cast<LONG>(now);
        g_shared->state = 1;
        if (g_remote) return 0;
        if (now - g_lastTick > 400) {  // the thread was busy: a level was loading
            if (g_started && g_lastTick && !g_shared->lastLoadMs) g_shared->lastLoadMs = static_cast<LONG>(now - g_started);
            g_smoothSince = now;
        }
        g_lastTick = now;
        if (now - g_smoothSince >= g_need) {
            g_smoothSince = now;
            if (g_play && !g_playing && g_shared->loads) {  // leave the screen "press any key" and let the level run
                g_playing = true;
                g_inMenu = false;
                g_need = g_play;
                PostMessageA(window, WM_KEYDOWN, VK_SPACE, 0x00390001);
                PostMessageA(window, WM_KEYUP, VK_SPACE, 0xC0390001);
                return 0;
            }
            if (g_menu && g_playing && !g_inMenu) {  // as a player does: Esc opens the menu, which pauses game and music
                g_inMenu = true;
                g_need = g_menu;
                PostMessageA(window, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
                PostMessageA(window, WM_KEYUP, VK_ESCAPE, 0xC0010001);
                return 0;
            }
            g_playing = false;
            g_need = g_stay;
            g_shared->lastLoadMs = 0;
            if (g_phaseStep) waitForPhase();
            startNext();
            g_lastTick = GetTickCount();
        }
        return 0;
    }
    return CallWindowProcA(g_previous, window, message, w, l);
}

// Writes down where the game crashed: the engine ends itself without a report otherwise.
char g_out[MAX_PATH];
volatile LONG g_faults;
LONG CALLBACK onFault(EXCEPTION_POINTERS* info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&g_faults) > 4 || !g_out[0]) return EXCEPTION_CONTINUE_SEARCH;
    FILE* f = fopen(g_out, "a");
    if (!f) return EXCEPTION_CONTINUE_SEARCH;
    const CONTEXT& c = *info->ContextRecord;
    auto place = [&](uintptr_t address) {
        static char text[MAX_PATH + 32];
        MEMORY_BASIC_INFORMATION m;
        text[0] = 0;
        if (VirtualQuery(reinterpret_cast<void*>(address), &m, sizeof m) && m.Type == MEM_IMAGE && m.AllocationBase) {
            char name[MAX_PATH] = "";
            GetModuleFileNameA(static_cast<HMODULE>(m.AllocationBase), name, sizeof name);
            const char* base = strrchr(name, '\\');
            sprintf_s(text, "%s+%X", base ? base + 1 : name, static_cast<unsigned>(address - reinterpret_cast<uintptr_t>(m.AllocationBase)));
        }
        return text;
    };
    fprintf(f, "fault %08lX thread %lu at %08lX %s, address %08lX (%lu)\n", code, GetCurrentThreadId(), c.Eip, place(c.Eip),
            static_cast<unsigned long>(info->ExceptionRecord->ExceptionInformation[1]), static_cast<unsigned long>(info->ExceptionRecord->ExceptionInformation[0]));
    fprintf(f, "  eax %08lX ecx %08lX edx %08lX ebx %08lX esi %08lX edi %08lX ebp %08lX esp %08lX\n", c.Eax, c.Ecx, c.Edx, c.Ebx, c.Esi, c.Edi, c.Ebp, c.Esp);
    auto stack = reinterpret_cast<const uintptr_t*>(c.Esp);
    for (int i = 0, shown = 0; i < 0x600 && shown < 60; ++i) {
        MEMORY_BASIC_INFORMATION m;
        if (!(i & 0x3FF) && (!VirtualQuery(stack + i, &m, sizeof m) || m.State != MEM_COMMIT)) break;
        if (IsBadReadPtr(stack + i, 4)) break;
        const char* text = place(stack[i]);
        if (text[0]) { fprintf(f, "  +%04X %08X %s\n", i * 4, static_cast<unsigned>(stack[i]), text); ++shown; }
    }
    fclose(f);
    return EXCEPTION_CONTINUE_SEARCH;
}

// The test runs behind the user's windows. The engine stops drawing and minimizes itself when it loses the
// focus, so its window procedure never hears of that.
WNDPROC g_engineProc;
LRESULT CALLBACK focusedProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if ((message == WM_ACTIVATEAPP && !w) || (message == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) || (message == WM_NCACTIVATE && !w) || message == WM_KILLFOCUS)
        return DefWindowProcA(window, message, w, l);
    return CallWindowProcA(g_engineProc, window, message, w, l);
}
ATOM WINAPI registerFocused(const WNDCLASSA* kind) {
    WNDCLASSA own = *kind;
    if (!g_engineProc && own.lpfnWndProc) { g_engineProc = own.lpfnWndProc; own.lpfnWndProc = focusedProc; }
    return RegisterClassA(&own);
}
ATOM WINAPI registerFocusedEx(const WNDCLASSEXA* kind) {
    WNDCLASSEXA own = *kind;
    if (!g_engineProc && own.lpfnWndProc) { g_engineProc = own.lpfnWndProc; own.lpfnWndProc = focusedProc; }
    return RegisterClassExA(&own);
}
void keepFocus() {
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleA(nullptr));
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    HMODULE user = GetModuleHandleA("user32.dll");
    void* const wanted[][2] = {{reinterpret_cast<void*>(GetProcAddress(user, "RegisterClassA")), reinterpret_cast<void*>(registerFocused)},
                               {reinterpret_cast<void*>(GetProcAddress(user, "RegisterClassExA")), reinterpret_cast<void*>(registerFocusedEx)}};
    for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), "user32.dll")) continue;
        for (auto slot = reinterpret_cast<void**>(base + imp->FirstThunk); *slot; ++slot)
            for (auto& w : wanted)
                if (*slot == w[0]) {
                    DWORD old;
                    VirtualProtect(slot, 4, PAGE_READWRITE, &old);
                    *slot = w[1];
                    VirtualProtect(slot, 4, old, &old);
                }
    }
}

// Counts who uses the engine's texture list, which has no lock.
DWORD g_firstThread;
volatile LONG g_firstInside, g_otherInside;
thread_local struct { void* back[16]; int kind[16]; int depth; } g_calls;
uint8_t* g_resume[3];
void __cdecl enterList(int kind, void* back) {
    const bool first = GetCurrentThreadId() == g_firstThread;
    if (g_shared) {
        InterlockedIncrement(first ? &g_shared->first[kind] : &g_shared->other[kind]);
        if ((first ? g_otherInside : g_firstInside) > 0) InterlockedIncrement(&g_shared->overlaps);
    }
    InterlockedIncrement(first ? &g_firstInside : &g_otherInside);
    g_calls.back[g_calls.depth] = back;
    g_calls.kind[g_calls.depth++] = kind;
}
void* __cdecl leaveList() {
    InterlockedDecrement(GetCurrentThreadId() == g_firstThread ? &g_firstInside : &g_otherInside);
    return g_calls.back[--g_calls.depth];
}
__declspec(naked) void listDone() {
    __asm {
        push eax
        push eax
        push ecx
        push edx
        call leaveList
        mov [esp + 0Ch], eax
        pop edx
        pop ecx
        pop eax
        ret
    }
}
#define LIST_HOOK(name, kind)                          \
    __declspec(naked) void name() {                    \
        __asm { pushad }                               \
        __asm { push dword ptr [esp + 32] }            \
        __asm { push kind }                            \
        __asm { call enterList }                       \
        __asm { add esp, 8 }                           \
        __asm { popad }                                \
        __asm { mov dword ptr [esp], offset listDone } \
        __asm { jmp dword ptr [g_resume + kind * 4] }  \
    }
LIST_HOOK(hookLoadOne, 0)
LIST_HOOK(hookFreeOne, 1)
LIST_HOOK(hookFreeBound, 2)
void watchList() {
    struct { uintptr_t at; uint8_t first[5]; void (*hook)(); } const sites[] = {
        {0x465D80, {0xB8, 0x20, 0x15, 0x00, 0x00}, hookLoadOne},
        {0x4665D0, {0x8B, 0x44, 0x24, 0x04, 0x56}, hookFreeOne},
        {0x466250, {0xA1, 0xE0, 0x5D, 0x5D, 0x00}, hookFreeBound},
    };
    auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    for (int i = 0; i < 3; ++i) {
        auto site = reinterpret_cast<uint8_t*>(sites[i].at);
        if (memcmp(site, sites[i].first, 5)) return;
    }
    for (int i = 0; i < 3; ++i) {
        auto site = reinterpret_cast<uint8_t*>(sites[i].at);
        uint8_t* resume = code + i * 16;
        memcpy(resume, site, 5);
        resume[5] = 0xE9;
        int32_t distance = static_cast<int32_t>(site + 5 - (resume + 10));
        memcpy(resume + 6, &distance, 4);
        g_resume[i] = resume;
        DWORD old;
        VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old);
        distance = static_cast<int32_t>(reinterpret_cast<uint8_t*>(sites[i].hook) - (site + 5));
        site[0] = 0xE9;
        memcpy(site + 1, &distance, 4);
        VirtualProtect(site, 5, old, &old);
    }
}

// The engine's music code can tell what it does: it formats a line for the console when its level of
// detail (005AE6C4) allows. Every such line is written to a file here, with the time and the thread.
FILE* g_musicLog;
CRITICAL_SECTION g_musicLock;
int (__cdecl* g_format)(char*, size_t, const char*, va_list);
int __cdecl musicFormat(char* buffer, size_t size, const char* format, va_list arguments) {
    const int n = g_format(buffer, size, format, arguments);
    if (g_musicLog && (!strncmp(format, "CLTD", 4) || !strncmp(format, "LTDirect", 8) || !strncmp(format, "ERROR", 5) || !strncmp(format, "WARNING", 7))) {
        EnterCriticalSection(&g_musicLock);
        fprintf(g_musicLog, "%lu %5lu %.*s\n", GetTickCount(), GetCurrentThreadId(), static_cast<int>(strcspn(buffer, "\r\n")), buffer);
        fflush(g_musicLog);
        LeaveCriticalSection(&g_musicLock);
    }
    return n;
}
void logMusic(const char* path) {
    auto slot = reinterpret_cast<void**>(0x587160);
    auto level = reinterpret_cast<int*>(0x5AE6C4);
    g_musicLog = fopen(path, "w");
    if (!g_musicLog) return;
    InitializeCriticalSection(&g_musicLock);
    g_format = reinterpret_cast<decltype(g_format)>(*slot);
    DWORD old;
    VirtualProtect(slot, 4, PAGE_READWRITE, &old);
    *slot = reinterpret_cast<void*>(musicFormat);
    VirtualProtect(slot, 4, old, &old);
    *level = 6;
}

// Writes who enters some functions of the music file streams: the object, the thread and the caller.
const char* const kEntryNames[] = {"release", "read", "close all", "delete all", "clone", "addref", "destroy"};
void __cdecl logEntry(int kind, void* back, void* argument, void* object) {
    if (!g_musicLog) return;
    if (kind == 1 && GetCurrentThreadId() == g_firstThread) return;  // reads by the game itself are many and not the question
    EnterCriticalSection(&g_musicLock);
    fprintf(g_musicLog, "%lu %5lu   %s stream %p (ecx %p) from %p\n", GetTickCount(), GetCurrentThreadId(), kEntryNames[kind], argument, object, back);
    fflush(g_musicLog);
    LeaveCriticalSection(&g_musicLock);
}
void watchStreams() {
    struct { uintptr_t at; size_t size; } const sites[] = {{0x441260, 5}, {0x4413E0, 6}, {0x440DF0, 5}, {0x441700, 7}, {0x441590, 8}, {0x441220, 7}, {0x441030, 6}};
    auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x400, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    int kind = 0;
    for (auto& site : sites) {
        auto at = reinterpret_cast<uint8_t*>(site.at);
        uint8_t* start = code;
        auto put = [&](std::initializer_list<uint8_t> bytes) { for (uint8_t b : bytes) *code++ = b; };
        auto put32 = [&](uint32_t value) { memcpy(code, &value, 4); code += 4; };
        put({0x60});                          // pushad
        put({0x51});                          // push ecx
        put({0xFF, 0x74, 0x24, 0x28});        // push [esp+28h]: the first argument
        put({0xFF, 0x74, 0x24, 0x28});        // push [esp+28h]: the return address
        put({0x68}); put32(kind++);           // push kind
        put({0xE8}); put32(static_cast<uint32_t>(reinterpret_cast<uint8_t*>(logEntry) - (code + 4)));
        put({0x83, 0xC4, 0x10});              // add esp, 16
        put({0x61});                          // popad
        memcpy(code, at, site.size); code += site.size;
        put({0xE9}); put32(static_cast<uint32_t>(at + site.size - (code + 4)));
        DWORD old;
        VirtualProtect(at, site.size, PAGE_EXECUTE_READWRITE, &old);
        at[0] = 0xE9;
        const int32_t distance = static_cast<int32_t>(start - (at + 5));
        memcpy(at + 1, &distance, 4);
        memset(at + 5, 0x90, site.size - 5);
        VirtualProtect(at, site.size, old, &old);
    }
}

// Counts how often the two threads are between "start drawing" and "end drawing" at the same time. The
// engine counts these calls in plain variables (005D5E7C, 005D5E80) and loops on them, without a lock.
volatile LONG g_firstDrawing, g_otherDrawing;
void __cdecl noteDraw(int kind, void*, void*, void*) {
    const bool first = GetCurrentThreadId() == g_firstThread;
    volatile LONG& mine = first ? g_firstDrawing : g_otherDrawing;
    if (kind == 0) {
        InterlockedIncrement(first ? &g_shared->first[0] : &g_shared->other[0]);
        // Second number: a start within 120 ms of one by the other thread, so both draw in the same stretch of time.
        static volatile LONG lastFirst, lastOther;
        const LONG now = static_cast<LONG>(GetTickCount());
        if (now - (first ? lastOther : lastFirst) < 120) InterlockedIncrement(first ? &g_shared->first[1] : &g_shared->other[1]);
        (first ? lastFirst : lastOther) = now;
        if ((first ? g_otherDrawing : g_firstDrawing) > 0) InterlockedIncrement(&g_shared->overlaps);
        InterlockedIncrement(&mine);
    } else if (mine > 0) {
        InterlockedDecrement(&mine);
        if ((first ? g_otherDrawing : g_firstDrawing) > 0) InterlockedIncrement(&g_shared->overlaps);
    }
}
void watchDrawing() {
    const uintptr_t sites[] = {0x494760, 0x494D90};  // both begin with the five bytes of "mov eax, [5D5E74h]"
    auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x100, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    int kind = 0;
    for (uintptr_t site : sites) {
        auto at = reinterpret_cast<uint8_t*>(site);
        if (at[0] != 0xA1) return;
        uint8_t* start = code;
        auto put = [&](std::initializer_list<uint8_t> bytes) { for (uint8_t b : bytes) *code++ = b; };
        auto put32 = [&](uint32_t value) { memcpy(code, &value, 4); code += 4; };
        put({0x60, 0x51, 0x51, 0x51});
        put({0x68}); put32(kind++);
        put({0xE8}); put32(static_cast<uint32_t>(reinterpret_cast<uint8_t*>(noteDraw) - (code + 4)));
        put({0x83, 0xC4, 0x10, 0x61});
        memcpy(code, at, 5); code += 5;
        put({0xE9}); put32(static_cast<uint32_t>(at + 5 - (code + 4)));
        DWORD old;
        VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old);
        at[0] = 0xE9;
        const int32_t distance = static_cast<int32_t>(start - (at + 5));
        memcpy(at + 1, &distance, 4);
        VirtualProtect(at, 5, old, &old);
    }
}

// TRON2_PROBE_FRAMES: counts the frames of the loading screen (CSHELL.DLL +157750h) by thread, in the
// third number of each group.
void __cdecl noteFrame() {
    InterlockedIncrement(GetCurrentThreadId() == g_firstThread ? &g_shared->first[2] : &g_shared->other[2]);
}
void watchFrames() {
    auto at = reinterpret_cast<uint8_t*>(g_shell) + 0x157750;
    static const uint8_t kStart[] = {0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x30};  // push esi; mov esi, ecx; mov eax, [esi+30h]
    if (memcmp(at, kStart, sizeof kStart)) return;
    auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x40, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    uint8_t* start = code;
    *code++ = 0x60;
    *code++ = 0xE8;
    int32_t distance = static_cast<int32_t>(reinterpret_cast<uint8_t*>(noteFrame) - (code + 4));
    memcpy(code, &distance, 4); code += 4;
    *code++ = 0x61;
    memcpy(code, kStart, sizeof kStart); code += sizeof kStart;
    *code++ = 0xE9;
    distance = static_cast<int32_t>(at + 6 - (code + 4));
    memcpy(code, &distance, 4);
    DWORD old;
    VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old);
    at[0] = 0xE9;
    distance = static_cast<int32_t>(start - (at + 5));
    memcpy(at + 1, &distance, 4);
    at[5] = 0x90;
    VirtualProtect(at, 6, old, &old);
}

BOOL CALLBACK findWindow(HWND window, LPARAM) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    char kind[64] = "";
    GetClassNameA(window, kind, sizeof kind);
    if (process != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) || !strcmp(kind, "IME")) return TRUE;
    g_window = window;
    return FALSE;
}

DWORD WINAPI worker(void*) {
    char path[MAX_PATH] = "", stay[16] = "";
    if (!g_shared) return 1;
    GetEnvironmentVariableA("TRON2_PROBE_LEVELS", path, sizeof path);
    g_remote = GetEnvironmentVariableA("TRON2_PROBE_REMOTE", nullptr, 0) != 0;
    g_active = GetEnvironmentVariableA("TRON2_PROBE_ACTIVE", nullptr, 0) != 0;
    if (GetEnvironmentVariableA("TRON2_PROBE_STAY", stay, sizeof stay)) g_stay = strtoul(stay, nullptr, 10);
    if (GetEnvironmentVariableA("TRON2_PROBE_PLAY", stay, sizeof stay)) g_play = strtoul(stay, nullptr, 10);
    if (GetEnvironmentVariableA("TRON2_PROBE_MENU", stay, sizeof stay)) g_menu = strtoul(stay, nullptr, 10);
    if (GetEnvironmentVariableA("TRON2_PROBE_PHASE", stay, sizeof stay)) g_phaseStep = strtoul(stay, nullptr, 10);
    if (FILE* f = fopen(path, "r")) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            std::string s = line;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
            if (!s.empty()) g_levels.push_back(s);
        }
        fclose(f);
    }
    for (;;) {
        g_shell = reinterpret_cast<uint8_t*>(GetModuleHandleA("cshell.dll"));
        EnumWindows(findWindow, 0);
        if (g_shell && g_window) break;
        Sleep(500);
    }
    if (g_musicLog) *reinterpret_cast<int*>(0x5AE6C4) = 6;  // the engine has set its own level by now
    if (g_out[0]) {
        // Where the engine's functions for the game are: the table of the client interface.
        if (FILE* f = fopen(g_out, "a")) {
            auto client = *reinterpret_cast<void* const* const* const*>(g_shell + 0x270178);
            fprintf(f, "client interface %p, table %p:", static_cast<const void*>(client), client ? static_cast<const void*>(*client) : nullptr);
            for (int i = 0; client && i < 0x120 / 4; ++i) fprintf(f, " %X:%p", i * 4, static_cast<const void*>(client[i]));
            fprintf(f, "\n");
            fclose(f);
        }
    }
    if (GetEnvironmentVariableA("TRON2_PROBE_FRAMES", nullptr, 0)) watchFrames();
    // The loading screen's thread draws a picture, waits 100 ms and draws the next. Without the wait it
    // draws all the time, and whatever goes wrong between the two threads goes wrong far more often.
    char wait[16] = "";
    if (GetEnvironmentVariableA("TRON2_PROBE_WAIT", wait, sizeof wait) && g_shell[0x157728] == 0x6A && g_shell[0x157729] == 0x64) {
        DWORD old;
        VirtualProtect(g_shell + 0x157729, 1, PAGE_EXECUTE_READWRITE, &old);
        g_shell[0x157729] = static_cast<uint8_t>(atoi(wait));
        VirtualProtect(g_shell + 0x157729, 1, old, &old);
    }
    Sleep(3000);
    g_smoothSince = g_lastTick = GetTickCount();
    g_previous = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(probeProc)));
    PostMessageA(g_window, kSetUp, 0, 0);
    return 0;
}
}  // namespace

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        GetEnvironmentVariableA("TRON2_PROBE_OUT", g_out, sizeof g_out);
        char name[64];
        sprintf_s(name, "Tron2LoadProbe_%lu", GetCurrentProcessId());
        HANDLE map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name);
        g_shared = static_cast<Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
        AddVectoredExceptionHandler(1, onFault);
        if (GetEnvironmentVariableA("TRON2_PROBE_ACTIVE", nullptr, 0)) keepFocus();
        char music[MAX_PATH];
        if (GetEnvironmentVariableA("TRON2_PROBE_MUSIC", music, sizeof music)) {
            logMusic(music);
            if (g_musicLog) watchStreams();
        }
        if (GetEnvironmentVariableA("TRON2_PROBE_WATCH", nullptr, 0)) {
            // The game's first thread is the oldest one.
            HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            THREADENTRY32 entry{sizeof entry};
            FILETIME oldest{};
            for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry))
                if (entry.th32OwnerProcessID == GetCurrentProcessId()) {
                    HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
                    FILETIME made, ended, kernel, user;
                    if (thread && GetThreadTimes(thread, &made, &ended, &kernel, &user) && (!g_firstThread || CompareFileTime(&made, &oldest) < 0)) {
                        oldest = made;
                        g_firstThread = entry.th32ThreadID;
                    }
                    if (thread) CloseHandle(thread);
                }
            CloseHandle(all);
            if (g_firstThread && GetEnvironmentVariableA("TRON2_PROBE_DRAW", nullptr, 0)) watchDrawing();
            else if (g_firstThread) watchList();
        }
        CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    }
    return TRUE;
}
