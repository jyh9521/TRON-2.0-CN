// Drives the installer's file operations on a disposable folder.
// usage: installer_test FOLDER LITHTECH_EXE TRON_EXE PAYLOAD_CAB PAYLOAD_TXT
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include "../src/installer/core.h"

static int g_failures;
#define CHECK(x) do { if (!(x)) { ++g_failures; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static std::vector<unsigned char> read(const std::wstring& p) {
    FILE* f = nullptr;
    std::vector<unsigned char> d;
    if (_wfopen_s(&f, p.c_str(), L"rb") || !f) return d;
    fseek(f, 0, SEEK_END); d.resize(ftell(f)); rewind(f);
    if (fread(d.data(), 1, d.size(), f) != d.size()) d.clear();
    fclose(f);
    return d;
}
static void write(const std::wstring& p, const std::string& s) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"wb") || !f) { printf("cannot write\n"); exit(2); }
    fwrite(s.data(), 1, s.size(), f);
    fclose(f);
}
static bool there(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

int wmain(int argc, wchar_t** argv) {
    if (argc < 6) return 2;
    const std::wstring game = argv[1], retail = game + L"\\Custom\\Mods\\Retail\\", addon = retail + L"Tron2_zh-CN.rez",
                       exe = game + L"\\TRON.exe", library = game + L"\\TRONC.dll";
    Payload p;
    p.cab = read(argv[4]);
    const auto info = read(argv[5]);
    const std::string text(info.begin(), info.end());
    p.version = "2";
    p.sha256 = text.substr(text.find('\n') + 1, 64);
    p.launcherSha256 = text.substr(text.find('\n') + 66, 64);

    CHECK(inspect(game, p) == State::NoGame);
    write(game + L"\\Game.rez", "x");
    write(game + L"\\Lithtech.exe", "x");
    CHECK(inspect(game, p) == State::NoMod && !install(game, p).ok);
    for (const wchar_t* d : {L"\\Custom", L"\\Custom\\Mods", L"\\Custom\\Mods\\Retail"}) CreateDirectoryW((game + d).c_str(), nullptr);
    write(retail + L"Killer_App_Mod.REZ", "");
    CHECK(inspect(game, p) == State::NoMod);
    write(retail + L"Killer_App_Mod.REZ", "mod");
    CHECK(inspect(game, p) == State::WrongMod && !install(game, p).ok && !there(addon));
    CopyFileW(argv[2], (game + L"\\Lithtech.exe").c_str(), FALSE);
    CHECK(inspect(game, p) == State::Ready);
    CopyFileW(argv[3], exe.c_str(), FALSE);
    const std::string original = sha256File(exe);
    CHECK(launcher(game) == Launcher::Original);

    // A damaged payload changes nothing.
    Payload bad = p;
    bad.cab[bad.cab.size() / 2] ^= 0x55;
    CHECK(!install(game, bad).ok && !there(addon) && !there(retail + L"Tron2_zh-CN.new") && !there(library) && !there(game + L"\\TRONC.dll.new") && sha256File(exe) == original);

    CHECK(install(game, p).ok && inspect(game, p) == State::Installed && sha256File(addon) == p.sha256);
    CHECK(launcher(game) == Launcher::Changed && sha256File(library) == p.launcherSha256 && !there(game + L"\\TRON.exe.new") && !there(game + L"\\TRONC.dll.new"));
    CHECK(install(game, p).ok);  // repeated
    CHECK(uninstall(game, p).ok && !there(addon) && !there(retail + L"Tron2_zh-CN.install") && inspect(game, p) == State::Ready);
    CHECK(sha256File(exe) == original && !there(library));
    CHECK(uninstall(game, p).ok);

    // Steam puts the original program back, or the library is lost: repaired.
    CHECK(install(game, p).ok);
    CopyFileW(argv[3], exe.c_str(), FALSE);
    CHECK(inspect(game, p) == State::Incomplete && install(game, p).ok && launcher(game) == Launcher::Changed);
    DeleteFileW(library.c_str());
    CHECK(inspect(game, p) == State::Incomplete && install(game, p).ok && there(library));
    CHECK(uninstall(game, p).ok && sha256File(exe) == original);

    // The launcher is in use: nothing changes.
    HANDLE busy = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(!install(game, p).ok && !there(addon) && !there(library) && sha256File(exe) == original);
    CloseHandle(busy);

    // An unknown launcher or a library of someone else stays as it is; the game itself is still translated.
    write(library, "not ours");
    CHECK(install(game, p).ok && sha256File(exe) == original && uninstall(game, p).ok && there(library));
    DeleteFileW(library.c_str());
    write(exe, "another launcher");
    CHECK(install(game, p).ok && inspect(game, p) == State::Installed && !there(library) && uninstall(game, p).ok);
    CHECK(sha256File(exe) != original && !there(addon));
    CopyFileW(argv[3], exe.c_str(), FALSE);

    // Update from a version this installer recorded.
    write(addon, "old version");
    write(retail + L"Tron2_zh-CN.install", "1\n" + sha256File(addon) + "\n");
    CHECK(inspect(game, p) == State::OtherVersion);
    HANDLE locked = CreateFileW(addon.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(!install(game, p).ok && inspect(game, p) == State::OtherVersion && !there(retail + L"Tron2_zh-CN.new"));
    CloseHandle(locked);
    CHECK(install(game, p).ok && inspect(game, p) == State::Installed);

    // Changed after installation: reported and kept.
    write(addon, "edited by someone");
    CHECK(inspect(game, p) == State::Foreign && !install(game, p).ok && !uninstall(game, p).ok && there(addon));

    const auto mod = read(retail + L"Killer_App_Mod.REZ");
    CHECK(std::string(mod.begin(), mod.end()) == "mod");
    printf(g_failures ? "%d FAILED\n" : "all checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
