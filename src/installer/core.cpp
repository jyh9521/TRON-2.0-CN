#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <setupapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include "core.h"

using std::string;
using std::wstring;

namespace {

const wchar_t kFolder[] = L"\\Custom\\Mods\\Retail\\";
const wchar_t kMod[] = L"Killer_App_Mod.REZ";
const wchar_t kAddon[] = L"Tron2_zh-CN.rez";
// Version, then the SHA-256 of the add-on, the launcher library and the help files; "-" for a part left alone.
const wchar_t kRecord[] = L"Tron2_zh-CN.install";
const wchar_t kStaged[] = L"Tron2_zh-CN.new";
const wchar_t kLauncher[] = L"\\TRON.exe";
const wchar_t kLauncherStaged[] = L"\\TRON.exe.new";
const wchar_t kLibrary[] = L"\\TRONC.dll";
const wchar_t kLibraryStaged[] = L"\\TRONC.dll.new";
// The only change to TRON.exe: the name of an imported library.
const size_t kNameAt = 0x12e70;
const char kNameOld[] = "WINMM", kNameNew[] = "TRONC";
const char kLauncherOld[] = "803cb895837395517e3aecfa19939669c5f0c0d2188d9371b6a91cfcbbdf61eb";
const char kLauncherNew[] = "aba244b56a06ea31ffa9dcc7aacc5ba8c6011bda8b11aad2e479076c7f6646dd";
// The program that Steam starts asks for administrator rights in its manifest. The game does not need them,
// and Steam, running without them, could not show its overlay or take screenshots.
const wchar_t kStarter[] = L"\\TronLauncher.exe";
const wchar_t kStarterStaged[] = L"\\TronLauncher.exe.new";
const size_t kLevelAt = 0x1ff4;
const char kLevelOld[] = "\"requireAdministrator\"", kLevelNew[] = "\"asInvoker\"           ";
const char kStarterOld[] = "e62a52aa11336d4b9f20b8b9332f04f78c4b82de8ecb5475dcdda5c7051a5ce5";
const char kStarterNew[] = "469e891c8eaf0a193aac5c2fc555728a60ec633e86565df90ffcc887f1f44f05";
// Killer App Mod marks these programs, for the user who installs it, to run as administrator and in the
// Windows XP mode, which asks for the same rights. What was taken away is noted here for the removal.
const wchar_t* const kMarked[] = {L"TRON.exe", L"Lithtech.exe"};
const wchar_t kLayers[] = L"\\Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers";
const wchar_t kRights[] = L"Tron2_zh-CN.rights";
HKEY g_users = HKEY_USERS;
// The English help files stay beside the Chinese ones under another name.
struct Manual { const wchar_t* name; const wchar_t* kept; const char* original; };
const Manual kManuals[2] = {
    {L"\\Tron.chm", L"\\Tron.chm.en", "51ac271efee5a14d843a27c456d3fdb7aceccf1ba47ffab8db373611a212eedf"},
    {L"\\Multiplayer_Expansion_Patch_Help.chm", L"\\Multiplayer_Expansion_Patch_Help.chm.en",
     "e8a17626222d1d0d6ee75b0d9054742df8921ac3c918b1996e61ec618925fc35"}};
const wchar_t kNew[] = L".new";
const int kParts = 4;  // add-on, launcher library, help files
const wchar_t* const kPacked[kParts] = {L"addon.rez", L"launcher.dll", L"manual1.chm", L"manual2.chm"};
// The patch 1.042 brings both, and Killer App Mod asks for them too. It replaces the second with its own.
const wchar_t kPatch[] = L"\\gamep5.rez";
const wchar_t kShared[] = L"\\gamep6.rez";
const char kSharedOfPatch[] = "6b8c7bbdc3d1746dc622cf88486e847b0e6102f348449246a7b821659aae6ddc";
const wchar_t kModNotes[] = L"Uninstall\\uninstall.xml";
const char kEngine[] = "63abeda1d8a003538811f12cecec91ef31ace229b95bb35e02042be24592a9ca";

bool exists(const wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

ULONGLONG sizeOf(const wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return 0;
    return static_cast<ULONGLONG>(d.nFileSizeHigh) << 32 | d.nFileSizeLow;
}

wstring reason(const wchar_t* what) {
    DWORD e = GetLastError();
    wchar_t* text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0,
                   reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    wstring r = wstring(what) + L"（错误 " + std::to_wstring(e) + L"）\n" + (text ? text : L"");
    LocalFree(text);
    return r;
}

bool writeAll(const wstring& path, const void* data, size_t size) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD done = 0;
    bool ok = WriteFile(f, data, static_cast<DWORD>(size), &done, nullptr) && done == size && FlushFileBuffers(f);
    DWORD e = GetLastError();
    CloseHandle(f);
    if (!ok) { DeleteFileW(path.c_str()); SetLastError(e); }
    return ok;
}

string readRecord(const wstring& path, int line = 1) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    char b[1024];
    DWORD n = 0;
    ReadFile(f, b, sizeof b, &n, nullptr);
    CloseHandle(f);
    string s(b, n);
    size_t at = 0;
    for (; line; --line) {
        at = s.find('\n', at);
        if (at++ == string::npos) return {};
    }
    s = s.substr(at, s.find('\n', at) - at);
    return s.size() == 64 ? s : string();
}

// The version that the uninstaller of Killer App Mod has noted.
string modVersion(const wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    string s(static_cast<size_t>((std::min)(sizeOf(path), 4ull << 20)), 0);
    DWORD n = 0;
    ReadFile(f, &s[0], static_cast<DWORD>(s.size()), &n, nullptr);
    CloseHandle(f);
    s.resize(n);
    size_t at = s.find("%ProductVer%</Name>");
    if (at == string::npos || (at = s.find("<Value>", at)) == string::npos) return {};
    s = s.substr(at + 7, 13);
    s.resize((std::min)(s.find('<'), s.size()));
    if (s.empty() || s.size() > 12) return {};
    for (char c : s) if (c < '!' || c > '~') return {};
    return s;
}

bool gameRunning() {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W p{sizeof p};
    bool found = false;
    for (BOOL ok = Process32FirstW(s, &p); ok && !found; ok = Process32NextW(s, &p)) found = !_wcsicmp(p.szExeFile, L"lithtech.exe") || !_wcsicmp(p.szExeFile, L"tron.exe");
    CloseHandle(s);
    return found;
}

UINT CALLBACK extractOne(PVOID context, UINT message, UINT_PTR p1, UINT_PTR) {
    if (message == SPFILENOTIFY_FILEINCABINET) {
        auto info = reinterpret_cast<FILE_IN_CABINET_INFO_W*>(p1);
        const auto targets = static_cast<const wstring*>(context);  // in the order of kPacked
        for (int i = 0; i < kParts; ++i)
            if (!_wcsicmp(info->NameInCabinet, kPacked[i])) {
                wcscpy_s(info->FullTargetName, targets[i].c_str());
                return FILEOP_DOIT;
            }
        return FILEOP_SKIP;
    }
    if (message == SPFILENOTIFY_FILEEXTRACTED) return reinterpret_cast<FILEPATHS_W*>(p1)->Win32Error;
    return NO_ERROR;
}

bool replace(const wstring& from, const wstring& to) {
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

// Writes the program with other bytes at one place and checks the result before it takes the place of the old file.
bool patch(const wstring& program, const wstring& staged, size_t at, const char* from, const char* to, const char* expected) {
    const size_t size = strlen(from);
    HANDLE f = CreateFileW(program.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::vector<char> d(GetFileSize(f, nullptr));
    DWORD n = 0;
    const bool read = ReadFile(f, d.data(), static_cast<DWORD>(d.size()), &n, nullptr) && n == d.size();
    CloseHandle(f);
    if (!read || d.size() < at + size || memcmp(&d[at], from, size)) { SetLastError(ERROR_INVALID_DATA); return false; }
    memcpy(&d[at], to, size);
    if (!writeAll(staged, d.data(), d.size())) return false;
    bool ok = sha256File(staged) == expected;
    if (!ok) SetLastError(ERROR_INVALID_DATA);
    ok = ok && replace(staged, program);
    if (!ok) {
        const DWORD e = GetLastError();
        DeleteFileW(staged.c_str());
        SetLastError(e);
    }
    return ok;
}

bool renameImport(const wstring& game, const char* from, const char* to, const char* expected) {
    return patch(game + kLauncher, game + kLauncherStaged, kNameAt, from, to, expected);
}

wstring registry(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t b[MAX_PATH * 2];
    DWORD size = sizeof b;
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, b, &size)) return {};
    return b;
}

struct Mark { wstring user, program, flags; };

// Splits the flags of a program into those that ask for administrator rights and the others.
void sortFlags(const wstring& flags, wstring& raising, wstring& others) {
    for (size_t at = 0; at < flags.size();) {
        size_t end = flags.find(L' ', at);
        if (end == wstring::npos) end = flags.size();
        const wstring flag = flags.substr(at, end - at);
        at = end + 1;
        if (flag.empty() || flag == L"~") continue;
        wstring& to = !_wcsicmp(flag.c_str(), L"RUNASADMIN") || !_wcsnicmp(flag.c_str(), L"WINXP", 5) ? raising : others;
        to += (to.empty() ? L"" : L" ") + flag;
    }
}

bool setFlags(const Mark& m, const wstring& game, const wstring& flags) {
    HKEY k;
    LSTATUS e = RegOpenKeyExW(g_users, (m.user + kLayers).c_str(), 0, KEY_SET_VALUE, &k);
    if (e) { SetLastError(e); return false; }
    const wstring name = game + L"\\" + m.program, value = L"~ " + flags;
    e = flags.empty() ? RegDeleteValueW(k, name.c_str())
                      : RegSetValueExW(k, name.c_str(), 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(k);
    SetLastError(e);
    return !e;
}

// The flags of the game's programs for every user who is signed in; the installer may run as another one.
std::vector<Mark> marks(const wstring& game) {
    std::vector<Mark> all;
    wchar_t user[256];
    for (DWORD i = 0, n = 256; !RegEnumKeyExW(g_users, i, user, &n, nullptr, nullptr, nullptr, nullptr); ++i, n = 256)
        for (const wchar_t* program : kMarked) {
            const wstring flags = registry(g_users, (wstring(user) + kLayers).c_str(), (game + L"\\" + program).c_str());
            if (!flags.empty()) all.push_back({user, program, flags});
        }
    return all;
}

// One line for each program: user, name and the flags taken away, separated by tabs. All of it is ASCII.
std::vector<Mark> readRights(const wstring& path) {
    std::vector<Mark> all;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return all;
    string s(GetFileSize(f, nullptr), 0);
    DWORD n = 0;
    ReadFile(f, &s[0], static_cast<DWORD>(s.size()), &n, nullptr);
    CloseHandle(f);
    for (size_t at = 0, end; (end = s.find('\n', at)) != string::npos; at = end + 1) {
        const string line = s.substr(at, end - at);
        const size_t a = line.find('\t'), b = a == string::npos ? a : line.find('\t', a + 1);
        if (b == string::npos) continue;
        const wstring w(line.begin(), line.end());
        all.push_back({w.substr(0, a), w.substr(a + 1, b - a - 1), w.substr(b + 1)});
    }
    return all;
}

// Whether the user of this token, without the rights of an administrator, may change a file or folder.
bool writable(HANDLE token, const wstring& path) {
    const SECURITY_INFORMATION parts = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    DWORD size = 0;
    GetFileSecurityW(path.c_str(), parts, nullptr, 0, &size);
    std::vector<BYTE> descriptor(size);
    if (!size || !GetFileSecurityW(path.c_str(), parts, descriptor.data(), size, &size)) return false;
    GENERIC_MAPPING map{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
    PRIVILEGE_SET privileges;
    DWORD length = sizeof privileges, granted = 0;
    BOOL allowed = FALSE;
    return AccessCheck(descriptor.data(), token, FILE_GENERIC_READ | FILE_GENERIC_WRITE | DELETE, &map, &privileges, &length, &granted, &allowed) && allowed;
}

// Notes the flags first, then takes them away.
bool dropRights(const wstring& game) {
    const wstring path = game + kFolder + kRights;
    std::vector<Mark> noted = readRights(path), found;
    for (Mark& m : marks(game)) {
        wstring raising, others;
        sortFlags(m.flags, raising, others);
        if (raising.empty()) continue;
        found.push_back({m.user, m.program, others});
        size_t i = 0;
        while (i < noted.size() && (noted[i].user != m.user || noted[i].program != m.program)) ++i;
        if (i == noted.size()) noted.push_back({m.user, m.program, raising});
        else noted[i].flags = raising;
    }
    if (!found.empty()) {
        string s;
        for (const Mark& m : noted)
            for (const wchar_t c : m.user + L"\t" + m.program + L"\t" + m.flags + L"\n") s += static_cast<char>(c);
        if (!writeAll(path, s.data(), s.size())) return false;
        for (const Mark& m : found)
            if (!setFlags(m, game, m.flags)) return false;
    }
    return sha256File(game + kStarter) != kStarterOld ||
           patch(game + kStarter, game + kStarterStaged, kLevelAt, kLevelOld, kLevelNew, kStarterNew);
}

bool restoreRights(const wstring& game) {
    const wstring path = game + kFolder + kRights;
    if (sha256File(game + kStarter) == kStarterNew && !patch(game + kStarter, game + kStarterStaged, kLevelAt, kLevelNew, kLevelOld, kStarterOld)) return false;
    const std::vector<Mark> now = marks(game);
    for (const Mark& m : readRights(path)) {
        wstring raising, others;
        for (const Mark& n : now)
            if (n.user == m.user && n.program == m.program) sortFlags(n.flags, raising, others);
        // A user who is not signed in now keeps the settings without the flags.
        if (raising.empty()) setFlags(m, game, m.flags + (others.empty() ? L"" : L" ") + others);
    }
    DeleteFileW(path.c_str());
    return true;
}

enum class Help { Original, Ours, Missing, Other };

Help help(const wstring& game, const Payload& payload, int i) {
    const wstring path = game + kManuals[i].name;
    const string now = sha256File(path);
    if (now.empty()) return exists(path) ? Help::Other : Help::Missing;
    if (now == kManuals[i].original) return Help::Original;
    return now == payload.manualSha256[i] || now == readRecord(game + kFolder + kRecord, 3 + i) ? Help::Ours : Help::Other;
}

// Keeps the English file under its other name and puts the staged one in its place.
bool replaceHelp(const wstring& game, const Payload& payload, int i, const wstring& staged) {
    const wstring path = game + kManuals[i].name, kept = game + kManuals[i].kept;
    const Help h = help(game, payload, i);
    if (h != Help::Original && h != Help::Ours) return true;
    if (h == Help::Ours) return replace(staged, path);
    if (exists(kept) && sha256File(kept) != kManuals[i].original) { SetLastError(ERROR_FILE_EXISTS); return false; }
    if (!replace(path, kept)) return false;
    if (replace(staged, path)) return true;
    const DWORD e = GetLastError();
    replace(kept, path);
    SetLastError(e);
    return false;
}

}  // namespace

void useUsers(HKEY users) { g_users = users; }

bool worksWithoutAdministrator(const wstring& game) {
    // The launcher saves its options below HKEY_LOCAL_MACHINE, which only this feature of Windows allows then.
    DWORD on = 1, size = sizeof on;
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System", L"EnableVirtualization",
                      RRF_RT_REG_DWORD, nullptr, &on, &size) && !on) return false;
    HANDLE own = nullptr, limited = nullptr, token = nullptr;
    BYTE sid[SECURITY_MAX_SID_SIZE];
    DWORD length = sizeof sid;
    SID_AND_ATTRIBUTES administrators{sid, 0};
    bool ok = OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &own) &&
              CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sid, &length) &&
              CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 1, &administrators, 0, nullptr, 0, nullptr, &limited) &&
              DuplicateTokenEx(limited, TOKEN_QUERY, nullptr, SecurityIdentification, TokenImpersonation, &token);
    ok = ok && writable(token, game);
    for (const wchar_t* name : {L"\\autoexec.cfg", L"\\display.cfg", L"\\launchcmds.txt", L"\\Profiles", L"\\Save", L"\\Custom"})
        ok = ok && (GetFileAttributesW((game + name).c_str()) == INVALID_FILE_ATTRIBUTES || writable(token, game + name));
    for (const wchar_t* folder : {L"\\Profiles\\", L"\\Save\\"}) {
        WIN32_FIND_DATAW d;
        HANDLE f = ok ? FindFirstFileW((game + folder + L"*").c_str(), &d) : INVALID_HANDLE_VALUE;
        if (f == INVALID_HANDLE_VALUE) continue;
        do ok = !wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..") || writable(token, game + folder + d.cFileName);
        while (ok && FindNextFileW(f, &d));
        FindClose(f);
    }
    for (HANDLE h : {own, limited, token}) if (h) CloseHandle(h);
    return ok;
}

bool asksForAdministrator(const wstring& game) {
    for (const Mark& m : marks(game)) {
        wstring raising, others;
        sortFlags(m.flags, raising, others);
        if (!raising.empty()) return true;
    }
    return sha256File(game + kStarter) == kStarterOld;
}

string sha256File(const wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    string out;
    if (!BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) && !BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0)) {
        std::vector<unsigned char> b(1 << 20);
        DWORD n = 0;
        BOOL ok;
        while ((ok = ReadFile(f, b.data(), static_cast<DWORD>(b.size()), &n, nullptr)) != FALSE && n) BCryptHashData(hash, b.data(), n, 0);
        unsigned char d[32];
        if (ok && !BCryptFinishHash(hash, d, 32, 0))
            for (unsigned char c : d) { out += "0123456789abcdef"[c >> 4]; out += "0123456789abcdef"[c & 15]; }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    return out;
}

Payload readPayload(const string& info, std::vector<unsigned char> cab) {
    string line[5];
    size_t at = 0;
    for (string& l : line) {
        const size_t end = info.find('\n', at);
        if (end == string::npos) break;
        l = info.substr(at, end - at);
        at = end + 1;
    }
    return {line[0], line[1], line[2], {line[3], line[4]}, std::move(cab)};
}

Launcher launcher(const wstring& game) {
    const string now = sha256File(game + kLauncher);
    return now == kLauncherOld ? Launcher::Original : now == kLauncherNew ? Launcher::Changed : Launcher::Other;
}

Needs needs(const wstring& game) {
    Needs n{};
    n.game = !game.empty() && exists(game + L"\\Game.rez") && exists(game + L"\\Lithtech.exe");
    if (!n.game) return n;
    n.patch = sizeOf(game + kPatch) && sizeOf(game + kShared);
    n.mod = sizeOf(game + kFolder + kMod) != 0;
    n.overwritten = n.mod && sha256File(game + kShared) == kSharedOfPatch;
    n.engine = sha256File(game + L"\\Lithtech.exe") == kEngine;
    if (n.mod) n.modVersion = modVersion(game + kFolder + kModNotes);
    return n;
}

// Why the add-on cannot be installed here, or Ready.
static State missing(const Needs& n) {
    return !n.game ? State::NoGame : !n.patch ? State::NoPatch : !n.mod ? State::NoMod : n.overwritten ? State::PatchAfterMod : n.engine ? State::Ready : State::WrongMod;
}

State inspect(const wstring& game, const Payload& payload) {
    const Needs n = needs(game);
    if (!n.game) return State::NoGame;
    const wstring folder = game + kFolder;
    if (exists(folder + kAddon)) {
        const string now = sha256File(folder + kAddon);
        if (now == payload.sha256) {
            const Launcher l = launcher(game);
            bool whole = l == Launcher::Other || (l == Launcher::Changed && sha256File(game + kLibrary) == payload.launcherSha256);
            for (int i = 0; i < 2; ++i) {
                const Help h = help(game, payload, i);
                whole = whole && (h == Help::Missing || h == Help::Other || (h == Help::Ours && sha256File(game + kManuals[i].name) == payload.manualSha256[i]));
            }
            return whole && (!asksForAdministrator(game) || !worksWithoutAdministrator(game)) ? State::Installed : State::Incomplete;
        }
        return !now.empty() && now == readRecord(folder + kRecord) ? State::OtherVersion : State::Foreign;
    }
    return missing(n);
}

wstring describe(State state) {
    switch (state) {
    case State::NoGame: return L"这个目录里没有找到游戏，请选择游戏的安装目录";
    case State::NoPatch: return L"没有找到非官方补丁 1.042，请先安装它，再安装 Killer App Mod 1.1b";
    case State::NoMod: return L"没有找到 Killer App Mod，请先安装 Killer App Mod 1.1b";
    case State::PatchAfterMod: return L"1.042 装在了 Killer App Mod 之后，盖掉了它的文件。请重新安装 Killer App Mod 1.1b";
    case State::WrongMod: return L"Lithtech.exe 不是 Killer App Mod 1.1b 的版本，请先安装 Killer App Mod 1.1b";
    case State::Ready: return L"可以安装";
    case State::Installed: return L"已安装这个版本";
    case State::Incomplete: return L"有部分内容缺失或已被还原，点“修复”补上";
    case State::OtherVersion: return L"已安装其他版本，点“更新”换成这个版本";
    case State::Foreign: return L"Custom\\Mods\\Retail 里已有内容不明的 Tron2_zh-CN.rez，请先把它移走";
    }
    return {};
}

Result install(const wstring& game, const Payload& payload) {
    const State state = inspect(game, payload);
    if (state == State::Foreign) return {false, describe(state)};
    if (const State lacks = missing(needs(game)); lacks != State::Ready) return {false, describe(lacks)};
    if (gameRunning()) return {false, L"请先退出游戏和启动器"};
    const wstring folder = game + kFolder;
    const wstring staged[kParts] = {folder + kStaged, game + kLibraryStaged, game + kManuals[0].name + kNew, game + kManuals[1].name + kNew};
    const Launcher l = launcher(game);
    const string library = sha256File(game + kLibrary);
    const bool ours = library.empty() ? !exists(game + kLibrary) : library == payload.launcherSha256 || library == readRecord(folder + kRecord, 2);
    const bool withLauncher = l != Launcher::Other && (l == Launcher::Changed || ours);
    if (state != State::Installed) {
        wchar_t temp[MAX_PATH], cab[MAX_PATH];
        if (!GetTempPathW(MAX_PATH, temp) || !GetTempFileNameW(temp, L"t2z", 0, cab)) return {false, reason(L"无法创建临时文件")};
        wstring error;
        if (!writeAll(cab, payload.cab.data(), payload.cab.size())) error = reason(L"无法写入临时文件");
        else if (!SetupIterateCabinetW(cab, 0, extractOne, const_cast<wstring*>(staged))) error = reason(L"无法写入游戏目录");
        else if (sha256File(staged[0]) != payload.sha256 || sha256File(staged[1]) != payload.launcherSha256 ||
                 sha256File(staged[2]) != payload.manualSha256[0] || sha256File(staged[3]) != payload.manualSha256[1]) error = L"解出的文件校验失败，安装程序可能已损坏";
        else if (withLauncher && !replace(staged[1], game + kLibrary)) error = reason(L"无法写入启动器组件，请确认启动器已经退出");
        else if (withLauncher && l == Launcher::Original && !renameImport(game, kNameOld, kNameNew, kLauncherNew)) {
            error = reason(L"无法修改 TRON.exe，请确认启动器已经退出");
            DeleteFileW((game + kLibrary).c_str());
        } else if (!replaceHelp(game, payload, 0, staged[2]) || !replaceHelp(game, payload, 1, staged[3])) {
            error = reason(L"无法替换帮助手册，请先关闭帮助窗口");
        } else if (!replace(staged[0], folder + kAddon)) error = reason(L"无法替换原有的插件文件，请确认游戏已经退出");
        DeleteFileW(cab);
        for (const wstring& s : staged) DeleteFileW(s.c_str());
        if (!error.empty()) return {false, error};
    }
    string record = payload.version + "\n" + payload.sha256 + "\n" + (withLauncher ? payload.launcherSha256 : "-") + "\n";
    for (int i = 0; i < 2; ++i) record += (sha256File(game + kManuals[i].name) == payload.manualSha256[i] ? payload.manualSha256[i] : "-") + "\n";
    if (!writeAll(folder + kRecord, record.data(), record.size())) return {false, reason(L"无法写入安装记录")};
    if (sha256File(folder + kAddon) != payload.sha256) return {false, L"写入后的文件校验失败，请重新安装"};
    if (asksForAdministrator(game) && !worksWithoutAdministrator(game))
        return {true, L"安装完成，请从启动器开始游戏。普通权限不能写入游戏目录，所以游戏仍以管理员身份运行，Steam 的截图和游戏内界面不可用"};
    if (!dropRights(game)) return {true, reason(L"汉化安装完成，但没能去掉游戏的管理员权限要求，Steam 的截图和游戏内界面可能不可用")};
    if (!withLauncher) return {true, L"游戏汉化安装完成。TRON.exe 不是 Killer App Mod 1.1b 的版本，启动器保持原样"};
    return {true, L"安装完成，请从启动器开始游戏"};
}

Result uninstall(const wstring& game, const Payload& payload) {
    const wstring folder = game + kFolder;
    const Launcher l = launcher(game);
    const bool addon = exists(folder + kAddon);
    const bool manuals[] = {help(game, payload, 0) == Help::Ours, help(game, payload, 1) == Help::Ours};
    const bool rights = exists(folder + kRights) || sha256File(game + kStarter) == kStarterNew;
    if (!addon && l != Launcher::Changed && !manuals[0] && !manuals[1] && !rights) {
        DeleteFileW((folder + kRecord).c_str());
        return {true, L"没有安装汉化"};
    }
    if (gameRunning()) return {false, L"请先退出游戏和启动器"};
    if (addon) {
        const string now = sha256File(folder + kAddon);
        if (now.empty()) return {false, reason(L"无法读取插件文件")};
        if (now != payload.sha256 && now != readRecord(folder + kRecord))
            return {false, L"Tron2_zh-CN.rez 的内容在安装后被改过，没有删除"};
    }
    if (!restoreRights(game)) return {false, reason(L"无法还原 TronLauncher.exe，请确认游戏已经退出")};
    bool kept = true;
    for (int i = 0; i < 2; ++i) {
        if (!manuals[i]) continue;
        const wstring original = game + kManuals[i].kept;
        if (sha256File(original) != kManuals[i].original) kept = false;  // rather the Chinese file than none
        else if (!replace(original, game + kManuals[i].name)) return {false, reason(L"无法还原帮助手册，请先关闭帮助窗口")};
    }
    if (l == Launcher::Changed && !renameImport(game, kNameNew, kNameOld, kLauncherOld)) return {false, reason(L"无法还原 TRON.exe，请确认启动器已经退出")};
    // A TRON.exe that is not ours and not the original may still name the library, so it stays then.
    const string library = sha256File(game + kLibrary);
    if (l != Launcher::Other && !library.empty() && (l == Launcher::Changed || library == payload.launcherSha256 || library == readRecord(folder + kRecord, 2)))
        DeleteFileW((game + kLibrary).c_str());
    if (addon && !DeleteFileW((folder + kAddon).c_str())) return {false, reason(L"无法删除插件文件，请确认游戏已经退出")};
    DeleteFileW((folder + kRecord).c_str());
    DeleteFileW((folder + kStaged).c_str());
    if (!kept) return {true, L"汉化已卸载。没有找到英文帮助手册的备份，中文手册留在原处，可以用 Steam 验证文件来还原"};
    return {true, L"汉化已卸载"};
}

wstring findGame() {
    std::vector<wstring> places = {registry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Monolith Productions\\Tron 2.0\\1.0", L"installdir")};
    wstring steam = registry(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    for (wchar_t& c : steam) if (c == L'/') c = L'\\';
    if (!steam.empty()) {
        places.push_back(steam + L"\\steamapps\\common\\Tron 2.0");
        HANDLE f = CreateFileW((steam + L"\\steamapps\\libraryfolders.vdf").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            string text(GetFileSize(f, nullptr), 0);
            DWORD n = 0;
            ReadFile(f, &text[0], static_cast<DWORD>(text.size()), &n, nullptr);
            CloseHandle(f);
            for (size_t at = 0; (at = text.find("\"path\"", at)) != string::npos;) {
                size_t a = text.find('"', at + 6), b = a == string::npos ? a : text.find('"', a + 1);
                if (b == string::npos) break;
                string p;
                for (size_t i = a + 1; i < b; ++i) { if (text[i] == '\\' && i + 1 < b) ++i; p += text[i]; }
                int len = MultiByteToWideChar(CP_UTF8, 0, p.data(), static_cast<int>(p.size()), nullptr, 0);
                wstring w(len, 0);
                MultiByteToWideChar(CP_UTF8, 0, p.data(), static_cast<int>(p.size()), &w[0], len);
                places.push_back(w + L"\\steamapps\\common\\Tron 2.0");
                at = b;
            }
        }
    }
    for (wstring& p : places) {
        while (!p.empty() && p.back() == L'\\') p.pop_back();
        if (!p.empty() && exists(p + L"\\Game.rez")) return p;
    }
    return {};
}
