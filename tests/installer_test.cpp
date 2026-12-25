// Drives the installer's file operations on a disposable folder.
// usage: installer_test FOLDER LITHTECH_EXE TRON_EXE PAYLOAD_CAB PAYLOAD_TXT TRON_CHM EXPANSION_CHM STARTER_EXE [GAMEP6_OF_THE_PATCH]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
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

static std::string text(const std::wstring& p) {
    const auto d = read(p);
    return std::string(d.begin(), d.end());
}
static void write(const std::wstring& p, const std::string& s) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"wb") || !f) { printf("cannot write\n"); exit(2); }
    fwrite(s.data(), 1, s.size(), f);
    fclose(f);
}
static bool there(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

int wmain(int argc, wchar_t** argv) {
    if (argc < 9) return 2;
    // A registry file of its own stands in for the settings of the users.
    HKEY users = nullptr;
    const std::wstring hive = std::wstring(argv[1]) + L"\\users.hiv";
    if (RegLoadAppKeyW(hive.c_str(), &users, KEY_ALL_ACCESS, 0, 0)) { printf("cannot create the registry file\n"); return 2; }
    useUsers(users);
    const std::wstring game = argv[1], retail = game + L"\\Custom\\Mods\\Retail\\", addon = retail + L"Tron2_zh-CN.rez",
                       exe = game + L"\\TRON.exe", library = game + L"\\TRONC.dll",
                       manuals[] = {game + L"\\Tron.chm", game + L"\\Multiplayer_Expansion_Patch_Help.chm"};
    const std::string english[] = {sha256File(argv[6]), sha256File(argv[7])};
    const auto manualsAre = [&](const std::string& a, const std::string& b) { return sha256File(manuals[0]) == a && sha256File(manuals[1]) == b; };
    const auto kept = [&](int i) { return there(manuals[i] + L".en"); };
    const auto info = read(argv[5]);
    Payload p = readPayload(std::string(info.begin(), info.end()), read(argv[4]));
    p.version = "2";
    for (const std::string& s : {p.sha256, p.launcherSha256, p.manualSha256[0], p.manualSha256[1]}) CHECK(s.size() == 64);

    CHECK(inspect(game, p) == State::NoGame);
    write(game + L"\\Game.rez", "x");
    write(game + L"\\Lithtech.exe", "x");
    CHECK(inspect(game, p) == State::NoPatch && !install(game, p).ok);
    write(game + L"\\gamep5.rez", "patch");
    CHECK(inspect(game, p) == State::NoPatch);
    write(game + L"\\gamep6.rez", "of the mod");
    CHECK(inspect(game, p) == State::NoMod && !install(game, p).ok);
    for (const wchar_t* d : {L"\\Custom", L"\\Custom\\Mods", L"\\Custom\\Mods\\Retail"}) CreateDirectoryW((game + d).c_str(), nullptr);
    write(retail + L"Killer_App_Mod.REZ", "");
    CHECK(inspect(game, p) == State::NoMod);
    write(retail + L"Killer_App_Mod.REZ", "mod");
    CHECK(inspect(game, p) == State::WrongMod && !install(game, p).ok && !there(addon));
    CopyFileW(argv[2], (game + L"\\Lithtech.exe").c_str(), FALSE);
    CHECK(inspect(game, p) == State::Ready && needs(game).modVersion.empty());
    // The version is only shown: any version, or none, leaves the add-on installable.
    CreateDirectoryW((retail + L"Uninstall").c_str(), nullptr);
    const std::wstring notes = retail + L"Uninstall\\uninstall.xml";
    for (const char* version : {"v1.1b", "v1.1a"}) {
        write(notes, std::string("<Var>\r\n<Name>%ProductVer%</Name>\r\n<Value>") + version + "</Value>\r\n</Var>");
        CHECK(needs(game).modVersion == version && inspect(game, p) == State::Ready);
    }
    write(notes, "<Name>%ProductVer%</Name><Value>much longer than a version</Value>");
    CHECK(needs(game).modVersion.empty());
    write(notes, "<Name>%ProductVer%</Name><Value>v1");
    CHECK(needs(game).modVersion == "v1" && inspect(game, p) == State::Ready);
    // The patch installed once more, over Killer App Mod.
    if (argc > 9) {
        CopyFileW(argv[9], (game + L"\\gamep6.rez").c_str(), FALSE);
        CHECK(needs(game).overwritten && inspect(game, p) == State::PatchAfterMod && !install(game, p).ok && !there(addon));
        write(game + L"\\gamep6.rez", "of the mod");
    } else printf("not tested: the patch installed after Killer App Mod\n");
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
    // Without the patch nothing is written any more, but the add-on can still be removed.
    DeleteFileW((game + L"\\gamep5.rez").c_str());
    CHECK(!needs(game).patch && inspect(game, p) == State::Installed && !install(game, p).ok && uninstall(game, p).ok && inspect(game, p) == State::NoPatch);
    write(game + L"\\gamep5.rez", "patch");
    CHECK(install(game, p).ok);
    // The record of 0.4.0 has one more line, the choice about the levels.
    const std::string record = text(retail + L"Tron2_zh-CN.install");
    write(retail + L"Tron2_zh-CN.install", record + "-\n");
    CHECK(inspect(game, p) == State::Installed && install(game, p).ok && text(retail + L"Tron2_zh-CN.install") == record);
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
    DeleteFileW(addon.c_str());
    uninstall(game, p);

    // Help files: replaced, kept, repaired and put back.
    for (int i = 0; i < 2; ++i) CopyFileW(argv[6 + i], manuals[i].c_str(), FALSE);
    CHECK(!install(game, bad).ok && manualsAre(english[0], english[1]) && !kept(0) && !there(manuals[0] + L".new"));
    CHECK(install(game, p).ok && inspect(game, p) == State::Installed && manualsAre(p.manualSha256[0], p.manualSha256[1]));
    CHECK(sha256File(manuals[0] + L".en") == english[0] && sha256File(manuals[1] + L".en") == english[1] && !there(manuals[1] + L".new"));
    CHECK(install(game, p).ok && sha256File(manuals[0] + L".en") == english[0]);
    CopyFileW(argv[6], manuals[0].c_str(), FALSE);
    CHECK(inspect(game, p) == State::Incomplete && install(game, p).ok && manualsAre(p.manualSha256[0], p.manualSha256[1]));
    HANDLE open = CreateFileW(manuals[1].c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(!uninstall(game, p).ok && there(addon));
    CloseHandle(open);
    CHECK(uninstall(game, p).ok && manualsAre(english[0], english[1]) && !kept(0) && !kept(1) && sha256File(exe) == original);
    open = CreateFileW(manuals[0].c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(!install(game, p).ok && !there(addon) && manualsAre(english[0], english[1]));
    CloseHandle(open);
    CHECK(uninstall(game, p).ok && sha256File(exe) == original && manualsAre(english[0], english[1]));

    // An older Chinese help file from the record is updated; the backup stays the English one.
    CHECK(install(game, p).ok);
    write(manuals[0], "older help");
    write(retail + L"Tron2_zh-CN.install", "1\n" + p.sha256 + "\n" + p.launcherSha256 + "\n" + sha256File(manuals[0]) + "\n" + p.manualSha256[1] + "\n");
    CHECK(inspect(game, p) == State::Incomplete && install(game, p).ok && manualsAre(p.manualSha256[0], p.manualSha256[1]));
    // Without a backup the Chinese file is better than none. A file of someone else is left alone.
    DeleteFileW((manuals[0] + L".en").c_str());
    CHECK(uninstall(game, p).ok && manualsAre(p.manualSha256[0], english[1]));
    write(manuals[0], "another help");
    const std::string other = sha256File(manuals[0]);
    CHECK(install(game, p).ok && inspect(game, p) == State::Installed && manualsAre(other, p.manualSha256[1]) && !kept(0));
    CHECK(uninstall(game, p).ok && manualsAre(other, english[1]));

    // Administrator rights: taken away for every user, other settings stay, all of it comes back.
    const std::wstring layers = L"\\Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers", starter = game + L"\\TronLauncher.exe";
    const auto set = [&](const wchar_t* user, const std::wstring& name, const wchar_t* value) {
        HKEY k = nullptr;
        RegCreateKeyExW(users, (user + layers).c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &k, nullptr);
        if (value) RegSetValueExW(k, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(value), static_cast<DWORD>((wcslen(value) + 1) * 2));
        else RegDeleteValueW(k, name.c_str());
        RegCloseKey(k);
    };
    const auto flags = [&](const wchar_t* user, const std::wstring& name) {
        wchar_t b[200] = L"";
        DWORD n = sizeof b;
        return RegGetValueW(users, (user + layers).c_str(), name.c_str(), RRF_RT_REG_SZ, nullptr, b, &n) ? std::wstring() : std::wstring(b);
    };
    const std::wstring engine = game + L"\\LITHTECH.exe", server = game + L"\\TRONSrv.exe", mark = L"~ RUNASADMIN WINXPSP2";
    set(L"S-1", exe, mark.c_str());
    set(L"S-1", engine, L"~ RUNASADMIN WINXPSP2 HIGHDPIAWARE");
    set(L"S-1", server, mark.c_str());
    set(L"S-1", L"C:\\Other\\TRON.exe", mark.c_str());
    set(L"S-2", exe, L"~ HIGHDPIAWARE");
    CopyFileW(argv[8], starter.c_str(), FALSE);
    const std::string starterOriginal = sha256File(starter);
    CHECK(asksForAdministrator(game) && install(game, p).ok && !asksForAdministrator(game) && inspect(game, p) == State::Installed);
    CHECK(flags(L"S-1", exe).empty() && flags(L"S-1", engine) == L"~ HIGHDPIAWARE" && flags(L"S-2", exe) == L"~ HIGHDPIAWARE");
    CHECK(flags(L"S-1", server) == mark && flags(L"S-1", L"C:\\Other\\TRON.exe") == mark);
    CHECK(sha256File(starter) != starterOriginal && !there(starter + L".new"));
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};  // never runs: only shows that it may start without administrator rights
    CHECK(CreateProcessW(starter.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi));
    if (pi.hProcess) { TerminateProcess(pi.hProcess, 0); WaitForSingleObject(pi.hProcess, 5000); CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    CopyFileW(argv[8], starter.c_str(), FALSE);  // a file check in Steam
    set(L"S-1", exe, mark.c_str());              // Killer App Mod installed again
    CHECK(inspect(game, p) == State::Incomplete && install(game, p).ok && inspect(game, p) == State::Installed);
    CHECK(uninstall(game, p).ok && sha256File(starter) == starterOriginal && !there(retail + L"Tron2_zh-CN.rights"));
    CHECK(flags(L"S-1", exe) == mark && flags(L"S-1", engine) == L"~ RUNASADMIN WINXPSP2 HIGHDPIAWARE" && flags(L"S-2", exe) == L"~ HIGHDPIAWARE");
    // Where an ordinary user may not write, the game keeps its administrator rights.
    const auto protect = [&](const std::wstring& path, const wchar_t* sddl) {
        PSECURITY_DESCRIPTOR d = nullptr;
        CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &d, nullptr));
        CHECK(SetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, d));
        LocalFree(d);
    };
    const std::wstring profiles = game + L"\\Profiles", player = profiles + L"\\Player.txt";
    CreateDirectoryW(profiles.c_str(), nullptr);
    write(player, "x");
    CHECK(worksWithoutAdministrator(game));
    protect(player, L"D:P(A;;FA;;;BA)(A;;FR;;;BU)(A;;WDSD;;;WD)");  // the test itself may still undo it
    CHECK(!worksWithoutAdministrator(game));
    CHECK(install(game, p).ok && sha256File(starter) == starterOriginal && flags(L"S-1", exe) == mark && !there(retail + L"Tron2_zh-CN.rights"));
    CHECK(inspect(game, p) == State::Installed);
    protect(player, L"D:P(A;;FA;;;WD)");
    CHECK(worksWithoutAdministrator(game) && inspect(game, p) == State::Incomplete);
    CHECK(install(game, p).ok && !asksForAdministrator(game) && uninstall(game, p).ok && flags(L"S-1", exe) == mark);
    write(starter, "another program");
    CHECK(install(game, p).ok && inspect(game, p) == State::Installed && uninstall(game, p).ok && read(starter).size() == 15);
    RegCloseKey(users);

    printf(g_failures ? "%d FAILED\n" : "all checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
