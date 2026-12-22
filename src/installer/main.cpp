#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include "core.h"
#include "resource.h"

static Payload g_payload;
static HFONT g_title;

static std::vector<unsigned char> resource(int id) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    auto p = static_cast<const unsigned char*>(LockResource(LoadResource(nullptr, r)));
    return std::vector<unsigned char>(p, p + SizeofResource(nullptr, r));
}

static std::wstring folder(HWND w) {
    wchar_t b[1024];
    GetDlgItemTextW(w, IDC_FOLDER, b, 1024);
    std::wstring s = b;
    while (!s.empty() && (s.back() == L'\\' || s.back() == L' ')) s.pop_back();
    return s;
}

static void refresh(HWND w, const wchar_t* message = nullptr) {
    const State s = inspect(folder(w), g_payload);
    SetDlgItemTextW(w, IDC_STATUS, message ? message : describe(s).c_str());
    const bool can = s == State::Ready || s == State::Installed || s == State::Incomplete || s == State::OtherVersion;
    EnableWindow(GetDlgItem(w, IDC_INSTALL), can);
    SetDlgItemTextW(w, IDC_INSTALL, s == State::Installed || s == State::Incomplete ? L"修复(&I)" : s == State::OtherVersion ? L"更新(&I)" : L"安装(&I)");
    EnableWindow(GetDlgItem(w, IDC_REMOVE), s == State::Installed || s == State::Incomplete || s == State::OtherVersion);
}

static void browse(HWND w) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"选择《TRON 2.0》的安装目录");
    IShellItem* item = nullptr;
    wchar_t* path = nullptr;
    if (SUCCEEDED(d->Show(w)) && SUCCEEDED(d->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        SetDlgItemTextW(w, IDC_FOLDER, path);
    CoTaskMemFree(path);
    if (item) item->Release();
    d->Release();
}

static INT_PTR CALLBACK window(HWND w, UINT message, WPARAM wp, LPARAM) {
    switch (message) {
    case WM_INITDIALOG: {
        HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP));
        SendMessageW(w, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(w, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        LOGFONTW f{};
        GetObjectW(reinterpret_cast<HFONT>(SendMessageW(w, WM_GETFONT, 0, 0)), sizeof f, &f);
        f.lfHeight = f.lfHeight * 3 / 2;
        f.lfWeight = FW_SEMIBOLD;
        g_title = CreateFontIndirectW(&f);
        SendDlgItemMessageW(w, IDC_TITLE, WM_SETFONT, reinterpret_cast<WPARAM>(g_title), TRUE);
        SetDlgItemTextW(w, IDC_VERSION, (L"版本 " + std::wstring(g_payload.version.begin(), g_payload.version.end())).c_str());
        SetDlgItemTextW(w, IDC_FOLDER, findGame().c_str());
        refresh(w);
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_FOLDER:
            if (HIWORD(wp) == EN_CHANGE) refresh(w);
            return TRUE;
        case IDC_BROWSE:
            browse(w);
            return TRUE;
        case IDC_INSTALL:
        case IDC_REMOVE: {
            const bool add = LOWORD(wp) == IDC_INSTALL;
            HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
            const Result r = add ? install(folder(w), g_payload) : uninstall(folder(w), g_payload);
            SetCursor(old);
            refresh(w, r.text.c_str());
            MessageBoxW(w, r.text.c_str(), L"《TRON 2.0》简体中文汉化", r.ok ? MB_ICONINFORMATION : MB_ICONWARNING);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(w, 0);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        DeleteObject(g_title);
        break;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetDllDirectoryW(L"");
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    const auto info = resource(IDR_INFO);  // version, then the SHA-256 of the archive and of the launcher library
    const std::string text(info.begin(), info.end());
    const size_t line = text.find('\n');
    g_payload.version = text.substr(0, line);
    g_payload.sha256 = text.substr(line + 1, 64);
    g_payload.launcherSha256 = text.substr(line + 66, 64);
    g_payload.cab = resource(IDR_CAB);
    DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_MAIN), nullptr, window, 0);
    CoUninitialize();
    return 0;
}
