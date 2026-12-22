// Installing, updating and removing the add-on. No window code here, so tests can drive it.
#pragma once
#include <string>
#include <vector>

struct Payload {
    std::string version;
    std::string sha256;               // of the add-on archive
    std::vector<unsigned char> cab;   // holds the archive
};

enum class State {
    NoGame,        // the folder is not TRON 2.0
    NoMod,         // Killer App Mod is missing
    WrongMod,      // Lithtech.exe is not the one from Killer App Mod 1.1b
    Ready,         // nothing installed yet
    Installed,     // this version is installed
    OtherVersion,  // another version that this installer wrote
    Foreign,       // a file with our name that the installer did not write, or that was changed later
};

struct Result { bool ok; std::wstring text; };

std::string sha256File(const std::wstring& path);  // empty when unreadable
State inspect(const std::wstring& game, const Payload& payload);
std::wstring describe(State state);
Result install(const std::wstring& game, const Payload& payload);
Result uninstall(const std::wstring& game, const Payload& payload);
std::wstring findGame();
