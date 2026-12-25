// Installing, updating and removing the add-on. No window code here, so tests can drive it.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct Payload {
    std::string version;
    std::string sha256;               // of the add-on archive
    std::string launcherSha256;       // of the launcher library
    std::string manualSha256[2];      // of the help files, in the order of kManuals in core.cpp
    std::vector<unsigned char> cab;   // holds all files
};

Payload readPayload(const std::string& info, std::vector<unsigned char> cab);  // info: payload.txt

enum class State {
    NoGame,        // the folder is not TRON 2.0
    NoPatch,       // the unofficial patch 1.042 is missing
    NoMod,         // Killer App Mod is missing
    PatchAfterMod, // the patch was installed after Killer App Mod and replaced its files
    WrongMod,      // Lithtech.exe is not the one from Killer App Mod 1.1b
    Ready,         // nothing installed yet
    Installed,     // this version is installed
    Incomplete,    // this version, but a part is missing or was undone, for example by a file check in Steam
    OtherVersion,  // another version that this installer wrote
    Foreign,       // a file with our name that the installer did not write, or that was changed later
};

// What has to be there before the add-on, for the window to show one by one.
struct Needs {
    bool game;          // the folder is TRON 2.0; the rest is only looked at then
    bool patch;         // the unofficial patch 1.042
    bool mod;           // Killer App Mod
    bool overwritten;   // the patch was installed after Killer App Mod
    bool engine;        // Lithtech.exe is the one that comes with Killer App Mod
    std::string modVersion;  // from the notes of its own uninstaller, such as "v1.1b"; empty when they are gone
};

struct Result { bool ok; std::wstring text; };

enum class Launcher {
    Original,  // TRON.exe from Killer App Mod 1.1b
    Changed,   // the same with our library named in its import table
    Other,     // anything else; never touched
};

void useUsers(HKEY users);  // for tests: another place than HKEY_USERS
bool worksWithoutAdministrator(const std::wstring& game);  // may an ordinary user write what the game writes?
bool asksForAdministrator(const std::wstring& game);
std::string sha256File(const std::wstring& path);  // empty when unreadable
Launcher launcher(const std::wstring& game);
Needs needs(const std::wstring& game);
State inspect(const std::wstring& game, const Payload& payload);
std::wstring describe(State state);
Result install(const std::wstring& game, const Payload& payload);
Result uninstall(const std::wstring& game, const Payload& payload);
std::wstring findGame();
