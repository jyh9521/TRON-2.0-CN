// Test only: runs the installed game, lets load_probe start one level after another and watches for a
// level that never finishes loading. When that happens it writes down where every thread is, saves a
// dump of the process and ends the game.
//
// usage: load_loop GAME_DIR PROBE_DLL LEVELS_TXT OUT_DIR LOADS [extra arguments for the game]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

struct Shared {
    volatile LONG beat, loads, state, lastLoadMs;
    char level[128];
    volatile LONG first[3], other[3], overlaps;
};

static std::string readAll(const std::string& path) {
    std::string out;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        char block[4096];
        size_t n;
        while ((n = fread(block, 1, sizeof block, f)) > 0) out.append(block, n);
        fclose(f);
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    return out;
}

struct Module { uintptr_t base, size; std::string name; };
static std::vector<Module> modules(HANDLE process) {
    std::vector<Module> out;
    HMODULE list[1024];
    DWORD bytes = 0;
    if (!EnumProcessModules(process, list, sizeof list, &bytes)) return out;
    for (DWORD i = 0; i < bytes / sizeof(HMODULE); ++i) {
        MODULEINFO info{};
        char name[MAX_PATH] = "";
        GetModuleInformation(process, list[i], &info, sizeof info);
        GetModuleBaseNameA(process, list[i], name, sizeof name);
        out.push_back({reinterpret_cast<uintptr_t>(info.lpBaseOfDll), info.SizeOfImage, name});
    }
    return out;
}
static std::string where(const std::vector<Module>& mods, uintptr_t address) {
    char text[300];
    for (auto& m : mods)
        if (address >= m.base && address < m.base + m.size) {
            sprintf_s(text, "%s+%X", m.name.c_str(), static_cast<unsigned>(address - m.base));
            return text;
        }
    return "";
}

static std::vector<DWORD> threadsOf(DWORD process) {
    std::vector<DWORD> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{sizeof entry};
    for (BOOL ok = Thread32First(snap, &entry); ok; ok = Thread32Next(snap, &entry))
        if (entry.th32OwnerProcessID == process) out.push_back(entry.th32ThreadID);
    CloseHandle(snap);
    return out;
}

static void report(HANDLE process, DWORD pid, const std::string& folder) {
    FILE* out = fopen((folder + "\\hang.txt").c_str(), "w");
    if (!out) return;
    auto mods = modules(process);
    for (auto& m : mods) fprintf(out, "module %08X %08X %s\n", static_cast<unsigned>(m.base), static_cast<unsigned>(m.size), m.name.c_str());
    auto ids = threadsOf(pid);
    // Where each thread is, twenty times: a thread in a loop shows the same few places.
    for (int round = 0; round < 20; ++round) {
        for (DWORD id : ids) {
            HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
            if (!thread) continue;
            SuspendThread(thread);
            CONTEXT c{};
            c.ContextFlags = CONTEXT_FULL;
            FILETIME a, b, kernel, user;
            GetThreadTimes(thread, &a, &b, &kernel, &user);
            if (GetThreadContext(thread, &c))
                fprintf(out, "round %d thread %lu user %lu ms kernel %lu ms eip %08lX %s esp %08lX ebp %08lX eax %08lX ecx %08lX edx %08lX ebx %08lX esi %08lX edi %08lX\n",
                        round, id, user.dwLowDateTime / 10000, kernel.dwLowDateTime / 10000, c.Eip, where(mods, c.Eip).c_str(), c.Esp, c.Ebp, c.Eax, c.Ecx, c.Edx, c.Ebx, c.Esi, c.Edi);
            ResumeThread(thread);
            CloseHandle(thread);
        }
        Sleep(50);
    }
    // The stacks, with everything stopped.
    std::vector<HANDLE> stopped;
    for (DWORD id : ids)
        if (HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, id)) {
            SuspendThread(thread);
            stopped.push_back(thread);
        }
    for (size_t i = 0; i < stopped.size(); ++i) {
        CONTEXT c{};
        c.ContextFlags = CONTEXT_FULL;
        if (!GetThreadContext(stopped[i], &c)) continue;
        fprintf(out, "\nstack of thread %lu, eip %08lX %s\n", ids[i], c.Eip, where(mods, c.Eip).c_str());
        uint32_t words[0x800];
        SIZE_T got = 0;
        ReadProcessMemory(process, reinterpret_cast<void*>(c.Esp), words, sizeof words, &got);
        for (size_t k = 0; k < got / 4; ++k) {
            std::string place = where(mods, words[k]);
            if (!place.empty()) fprintf(out, "  +%04X %08X %s\n", static_cast<unsigned>(k * 4), words[k], place.c_str());
        }
    }
    fflush(out);
    HANDLE file = CreateFileA((folder + "\\hang.dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        BOOL ok = MiniDumpWriteDump(process, pid, file, static_cast<MINIDUMP_TYPE>(MiniDumpWithFullMemory | MiniDumpWithHandleData | MiniDumpWithThreadInfo), nullptr, nullptr, nullptr);
        fprintf(out, "\ndump: %s\n", ok ? "written" : "failed");
        CloseHandle(file);
    }
    fclose(out);
    for (HANDLE thread : stopped) CloseHandle(thread);
}

// With LOAD_LOOP_PROFILE set: where the game's first thread is while a level loads, counted over many samples.
#include <map>
static std::map<uint32_t, unsigned> g_seen, g_at;
static unsigned g_samples;
static void sample(HANDLE process, HANDLE thread) {
    SuspendThread(thread);
    CONTEXT c{};
    c.ContextFlags = CONTEXT_CONTROL;
    uint32_t words[0x600];
    SIZE_T got = 0;
    if (GetThreadContext(thread, &c) && ReadProcessMemory(process, reinterpret_cast<void*>(c.Esp), words, sizeof words, &got)) {
        ++g_samples;
        ++g_at[c.Eip];
        std::map<uint32_t, bool> once;
        for (size_t k = 0; k < got / 4; ++k)
            if (words[k] >= 0x401000 && words[k] < 0x587000 && !once[words[k]]) { once[words[k]] = true; ++g_seen[words[k]]; }
    }
    ResumeThread(thread);
}

int main(int argc, char** argv) {
    if (argc < 6) return 2;
    const std::string game = argv[1], probe = argv[2], levels = argv[3], folder = argv[4];
    const long wanted = atol(argv[5]);
    char number[32] = "";
    const DWORD patience = GetEnvironmentVariableA("LOAD_LOOP_PATIENCE", number, sizeof number) ? strtoul(number, nullptr, 10) : 90;
    // The launcher's own way: the arguments are in a file in the game folder. Ours adds what the test needs.
    const std::string own = "loadloop_cmds.txt";
    char other[MAX_PATH] = "";  // LOAD_LOOP_CMDS: a file with other arguments, for example without the plugin
    GetEnvironmentVariableA("LOAD_LOOP_CMDS", other, sizeof other);
    std::string arguments = readAll(other[0] ? other : game + "\\launchcmds.txt");
    for (int i = 6; i < argc; ++i) arguments += std::string(" ") + argv[i];
    if (FILE* f = fopen((game + "\\" + own).c_str(), "wb")) { fwrite(arguments.data(), 1, arguments.size(), f); fclose(f); }
    std::string command = "lithtech.exe -cmdfile " + own;
    SetEnvironmentVariableA("TRON2_PROBE_LEVELS", levels.c_str());
    SetEnvironmentVariableA("TRON2_PROBE_OUT", (folder + "\\fault.txt").c_str());
    STARTUPINFOA start{sizeof start};
    PROCESS_INFORMATION game_{};
    std::vector<char> line(command.begin(), command.end());
    line.push_back(0);
    if (!CreateProcessA((game + "\\Lithtech.exe").c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, game.c_str(), &start, &game_)) {
        printf("could not start the game: %lu\n", GetLastError());
        return 2;
    }
    void* remote = VirtualAllocEx(game_.hProcess, nullptr, MAX_PATH, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    WriteProcessMemory(game_.hProcess, remote, probe.c_str(), probe.size() + 1, nullptr);
    HANDLE loader = CreateRemoteThread(game_.hProcess, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA")), remote, 0, nullptr);
    if (!loader) { printf("could not load the probe: %lu\n", GetLastError()); TerminateProcess(game_.hProcess, 3); return 2; }
    WaitForSingleObject(loader, 10000);
    ResumeThread(game_.hThread);

    char name[64];
    sprintf_s(name, "Tron2LoadProbe_%lu", game_.dwProcessId);
    Shared* shared = nullptr;
    for (int i = 0; i < 60 && !shared; ++i) {
        if (HANDLE map = OpenFileMappingA(FILE_MAP_READ, FALSE, name)) shared = static_cast<Shared*>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(Shared)));
        if (!shared) Sleep(500);
    }
    if (!shared) { printf("the probe does not answer\n"); TerminateProcess(game_.hProcess, 3); return 2; }

    if (GetEnvironmentVariableA("LOAD_LOOP_START_ONLY", nullptr, 0)) { printf("%lu\n", game_.dwProcessId); return 0; }  // another program does the rest
    const bool profile = GetEnvironmentVariableA("LOAD_LOOP_PROFILE", nullptr, 0) != 0;
    FILE* log = fopen((folder + "\\loads.txt").c_str(), "a");
    long seen = 0, slowest = 0;
    const DWORD begun = GetTickCount();
    DWORD lastChange = begun;
    LONG lastBeat = 0;
    int result = 0;
    for (;;) {
        if (profile && shared->state && GetTickCount() - static_cast<DWORD>(shared->beat) > 250) sample(game_.hProcess, game_.hThread);
        if (WaitForSingleObject(game_.hProcess, profile ? 3 : 500) == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(game_.hProcess, &code);
            printf("the game ended by itself after %ld loads, code %08lX\n", seen, code);
            result = 3;
            break;
        }
        const DWORD now = GetTickCount();
        const LONG beat = shared->beat, loads = shared->loads, took = shared->lastLoadMs;
        if (beat != lastBeat) { lastBeat = beat; lastChange = now; }
        if (took > slowest) slowest = took;
        if (loads != seen) {
            seen = loads;
            if (log) { fprintf(log, "%lu %ld %s\n", now - begun, loads, shared->level); fflush(log); }
            if (seen % 10 == 0) {
                printf("%ld loads, %lu s, slowest %ld ms; counts: first thread %ld/%ld/%ld, others %ld/%ld/%ld, overlaps %ld\n", seen, (now - begun) / 1000, slowest,
                       shared->first[0], shared->first[1], shared->first[2], shared->other[0], shared->other[1], shared->other[2], shared->overlaps);
                fflush(stdout);
            }
        }
        if (shared->state && now - lastChange > patience * 1000) {
            printf("STUCK after %ld loads (%lu s), level %s\n", seen, (now - begun) / 1000, shared->level);
            fflush(stdout);
            report(game_.hProcess, game_.dwProcessId, folder);
            result = 1;
            break;
        }
        if (!shared->state && now - begun > 120000) { printf("the game never became ready\n"); result = 2; break; }
        if (seen > wanted) { printf("%ld loads without getting stuck, %lu s, slowest %ld ms\n", seen - 1, (now - begun) / 1000, slowest); break; }
    }
    if (profile)
        if (FILE* f = fopen((folder + "\\profile.txt").c_str(), "w")) {
            fprintf(f, "samples %u\n", g_samples);
            for (auto& [address, count] : g_seen) if (count * 50 >= g_samples) fprintf(f, "stack %08X %u\n", address, count);
            for (auto& [address, count] : g_at) if (count * 400 >= g_samples) fprintf(f, "at %08X %u\n", address, count);
            fclose(f);
        }
    if (log) fclose(log);
    TerminateProcess(game_.hProcess, 0);
    DeleteFileA((game + "\\" + own).c_str());
    return result;
}
