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
    NoMod,         // Killer App Mod is missing
    WrongMod,      // Lithtech.exe is not the one from Killer App Mod 1.1b
    Ready,         // nothing installed yet
    Installed,     // this version is installed
    Incomplete,    // this version, but a part is missing or was undone, for example by a file check in Steam
    OtherVersion,  // another version that this installer wrote
    Foreign,       // a file with our name that the installer did not write, or that was changed later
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
State inspect(const std::wstring& game, const Payload& payload);
std::wstring describe(State state);
bool wantsLevels(const std::wstring& game);  // the choice of the last installation; true when there is none
Result install(const std::wstring& game, const Payload& payload, bool levels = true);
Result uninstall(const std::wstring& game, const Payload& payload);
std::wstring findGame();
