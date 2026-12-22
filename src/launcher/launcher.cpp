// Chinese text, font and pictures for the launcher of Killer App Mod 1.1b.
// TRON.exe loads this library in place of winmm, whose two functions are passed on. The program keeps
// its English strings, also as keys and commands; they are only replaced where they are drawn.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstring>

#pragma comment(linker, "/EXPORT:PlaySoundA=winmm.PlaySoundA")
#pragma comment(linker, "/EXPORT:timeGetTime=winmm.timeGetTime")

namespace {

struct Line { UINT id; const wchar_t* text; };
const Line kLines[] = {
#include "launcher_text.inc"
};
const size_t kCount = sizeof kLines / sizeof *kLines;
const wchar_t kFace[] = L"Tron2 Launcher CN";
const int kFontResource = 1;

HINSTANCE g_self;
HANDLE g_font;
char* g_source[kCount];  // the English line of the program for every entry

void readSource() {
    static bool done;
    if (done) return;
    done = true;
    char b[1024];
    for (size_t i = 0; i < kCount; ++i) {
        const int n = LoadStringA(GetModuleHandleW(nullptr), kLines[i].id, b, sizeof b);
        if (n > 0 && (g_source[i] = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, n + 1))) != nullptr) memcpy(g_source[i], b, n + 1);
    }
}

const wchar_t* chinese(const char* s, int length = -1) {
    if (!s) return nullptr;
    readSource();
    const size_t n = length < 0 ? strlen(s) : static_cast<size_t>(length);
    for (size_t i = 0; i < kCount; ++i)
        if (g_source[i] && strlen(g_source[i]) == n && !memcmp(g_source[i], s, n)) return kLines[i].text;
    return nullptr;
}

// The windows are ANSI ones, where text passes through the system code page. The class procedure
// of a label takes Unicode text directly.
BOOL setText(HWND w, const wchar_t* text) {
    wchar_t name[16];
    WNDCLASSW c;
    if (GetClassNameW(w, name, 16) && !lstrcmpiW(name, L"Static") && GetClassInfoW(nullptr, L"Static", &c))
        return CallWindowProcW(c.lpfnWndProc, w, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text)) != 0;
    return SetWindowTextW(w, text);
}

BOOL WINAPI SetWindowTextHook(HWND w, LPCSTR s) {
    const wchar_t* t = chinese(s);
    return t ? setText(w, t) : SetWindowTextA(w, s);
}

BOOL WINAPI SetDlgItemTextHook(HWND w, int id, LPCSTR s) {
    const wchar_t* t = chinese(s);
    return t ? setText(GetDlgItem(w, id), t) : SetDlgItemTextA(w, id, s);
}

int WINAPI MessageBoxHook(HWND w, LPCSTR s, LPCSTR caption, UINT type) {
    const wchar_t* t = chinese(s);
    if (!t) return MessageBoxA(w, s, caption, type);
    return MessageBoxW(w, t, L"TRON 2.0", type);
}

BOOL WINAPI TextOutHook(HDC dc, int x, int y, LPCSTR s, int n) {
    const wchar_t* t = chinese(s, n);
    return t ? TextOutW(dc, x, y, t, lstrlenW(t)) : TextOutA(dc, x, y, s, n);
}

// The check boxes write in the semibold variant of the system's default font.
bool isCheckBoxFont(const LOGFONTA& f) {
    LOGFONTA gui;
    return f.lfWeight == FW_SEMIBOLD && GetObjectA(GetStockObject(DEFAULT_GUI_FONT), sizeof gui, &gui) &&
           !lstrcmpiA(f.lfFaceName, gui.lfFaceName);
}

HFONT WINAPI FontHook(const LOGFONTA* f) {
    if (!f || !g_font || (lstrcmpiA(f->lfFaceName, "Arial Narrow") && !isCheckBoxFont(*f))) return CreateFontIndirectA(f);
    LOGFONTW w;
    memcpy(&w, f, FIELD_OFFSET(LOGFONTA, lfFaceName));
    w.lfCharSet = GB2312_CHARSET;
    w.lfQuality = CLEARTYPE_QUALITY;
    lstrcpyW(w.lfFaceName, kFace);
    return CreateFontIndirectW(&w);
}

// A check box asks for the width of its label before it selects a font, and starts the label two
// pixels behind the picture without counting them. Both cut off the end of the label.
BOOL WINAPI TextExtentHook(HDC dc, LPCSTR s, int n, LPSIZE size) {
    const wchar_t* t = chinese(s, n);
    if (!t) return GetTextExtentPoint32A(dc, s, n, size);
    wchar_t face[LF_FACESIZE] = L"";
    GetTextFaceW(dc, LF_FACESIZE, face);
    LOGFONTA f;
    if (!g_font || !lstrcmpiW(face, kFace) || !GetObjectA(GetStockObject(DEFAULT_GUI_FONT), sizeof f, &f))
        return GetTextExtentPoint32W(dc, t, lstrlenW(t), size);
    f.lfWeight = FW_SEMIBOLD;
    HFONT font = FontHook(&f);
    HGDIOBJ old = SelectObject(dc, font);
    const BOOL done = GetTextExtentPoint32W(dc, t, lstrlenW(t), size);
    size->cx += 4;
    SelectObject(dc, old);
    DeleteObject(font);
    return done;
}

HINSTANCE owner(HINSTANCE from, LPCSTR name) { return FindResourceA(g_self, name, MAKEINTRESOURCEA(2)) ? g_self : from; }

HBITMAP WINAPI BitmapHook(HINSTANCE from, LPCSTR name) { return LoadBitmapA(from ? owner(from, name) : from, name); }

HANDLE WINAPI ImageHook(HINSTANCE from, LPCSTR name, UINT type, int cx, int cy, UINT flags) {
    if (from && type == IMAGE_BITMAP && !(flags & LR_LOADFROMFILE)) from = owner(from, name);
    return LoadImageA(from, name, type, cx, cy, flags);
}

struct Hook { const char* name; void* to; };
const Hook kHooks[] = {
    {"SetWindowTextA", reinterpret_cast<void*>(SetWindowTextHook)}, {"SetDlgItemTextA", reinterpret_cast<void*>(SetDlgItemTextHook)},
    {"MessageBoxA", reinterpret_cast<void*>(MessageBoxHook)}, {"TextOutA", reinterpret_cast<void*>(TextOutHook)},
    {"GetTextExtentPoint32A", reinterpret_cast<void*>(TextExtentHook)}, {"CreateFontIndirectA", reinterpret_cast<void*>(FontHook)},
    {"LoadBitmapA", reinterpret_cast<void*>(BitmapHook)}, {"LoadImageA", reinterpret_cast<void*>(ImageHook)},
};

void redirect(HMODULE module) {
    if (!module) return;
    auto base = reinterpret_cast<BYTE*>(module);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const DWORD at = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!at) return;
    for (auto d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + at); d->Name; ++d) {
        if (!d->OriginalFirstThunk) continue;
        auto name = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->OriginalFirstThunk);
        auto entry = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->FirstThunk);
        for (; name->u1.AddressOfData; ++name, ++entry) {
            if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal)) continue;
            const char* s = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + name->u1.AddressOfData)->Name;
            for (const Hook& h : kHooks) {
                DWORD old;
                if (strcmp(s, h.name) || !VirtualProtect(entry, sizeof *entry, PAGE_READWRITE, &old)) continue;
                entry->u1.Function = reinterpret_cast<DWORD>(h.to);
                VirtualProtect(entry, sizeof *entry, old, &old);
            }
        }
    }
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    g_self = self;
    DisableThreadLibraryCalls(self);
    HRSRC r = FindResourceW(self, MAKEINTRESOURCEW(kFontResource), MAKEINTRESOURCEW(10));
    DWORD count = 0;
    if (r) g_font = AddFontMemResourceEx(LockResource(LoadResource(self, r)), SizeofResource(self, r), nullptr, &count);
    redirect(GetModuleHandleW(nullptr));
    redirect(GetModuleHandleW(L"mfc42.dll"));
    return TRUE;
}
