// Checks TRONC.dll without the launcher.
// launcher_host prepare       copies itself to launcher_test.exe and adds the strings of TRON.exe
// launcher_test MFC42_DLL     draws all lines through the redirected functions; writes launcher_text.bmp
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <vector>

static int g_failures;
#define CHECK(x) do { if (!(x)) { ++g_failures; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static int prepare() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!CopyFileW(self, L"launcher_test.exe", FALSE)) return 2;
    HANDLE u = BeginUpdateResourceW(L"launcher_test.exe", FALSE);
    for (int i = 1; i < 6; ++i) {
        char name[32];
        sprintf_s(name, "strings_%d.bin", i);
        FILE* f = nullptr;
        if (fopen_s(&f, name, "rb") || !f) return 2;
        std::vector<char> d(1 << 16);
        d.resize(fread(d.data(), 1, d.size(), f));
        fclose(f);
        if (!UpdateResourceW(u, MAKEINTRESOURCEW(6), MAKEINTRESOURCEW(i), 1033, d.data(), static_cast<DWORD>(d.size()))) return 2;
    }
    return EndUpdateResourceW(u, FALSE) ? 0 : 2;
}

static bool save(HDC dc, HBITMAP bitmap, int w, int h, const char* path) {
    BITMAPINFOHEADER i{sizeof i, w, h, 1, 24, BI_RGB};
    std::vector<char> d(((w * 3 + 3) & ~3) * h);
    GetDIBits(dc, bitmap, 0, h, d.data(), reinterpret_cast<BITMAPINFO*>(&i), DIB_RGB_COLORS);
    BITMAPFILEHEADER b{0x4D42, static_cast<DWORD>(sizeof b + sizeof i + d.size()), 0, 0, sizeof b + sizeof i};
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") || !f) return false;
    fwrite(&b, sizeof b, 1, f); fwrite(&i, sizeof i, 1, f); fwrite(d.data(), 1, d.size(), f);
    fclose(f);
    return true;
}

static bool hasChinese(HWND w) {
    wchar_t b[1024];
    InternalGetWindowText(w, b, 1024);  // the stored text; WM_GETTEXT would go through the code page
    for (wchar_t* c = b; *c; ++c) if (*c >= 0x4E00 && *c < 0xA000) return wcschr(b, L'?') == nullptr;
    return false;
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    if (!strcmp(argv[1], "prepare")) return prepare();
    HMODULE mfc = LoadLibraryA(argv[1]);
    CHECK(mfc != nullptr);
    HMODULE lib = LoadLibraryA("TRONC.dll");
    CHECK(lib && GetProcAddress(lib, "PlaySoundA") && GetProcAddress(lib, "timeGetTime"));

    // The functions that MFC imports by name now lead into the library.
    int redirected = 0;
    auto base = reinterpret_cast<BYTE*>(mfc);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto iat = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT];
    for (DWORD at = 0; at < iat.Size; at += 4) {
        HMODULE owner = nullptr;
        const DWORD to = *reinterpret_cast<DWORD*>(base + iat.VirtualAddress + at);
        if (to && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(to), &owner) && owner == lib) ++redirected;
    }
    CHECK(redirected == 7);

    LOGFONTA f{};
    f.lfHeight = -13;
    lstrcpyA(f.lfFaceName, "Arial Narrow");
    HFONT font = CreateFontIndirectA(&f);
    const int width = 1000, height = 1720;
    HWND parent = CreateWindowExA(0, "Static", "", WS_POPUP, 0, 0, width, height, nullptr, nullptr, nullptr, nullptr);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
    SelectObject(dc, bitmap);
    RECT all{0, 0, width, height};
    FillRect(dc, &all, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    HGDIOBJ old = SelectObject(dc, font);
    char face[64] = "";
    GetTextFaceA(dc, 64, face);
    CHECK(!strcmp(face, "Tron2 Launcher CN"));
    int lines = 0, y = 4;
    for (UINT id = 1; id < 80; ++id) {
        char s[1024];
        const int n = LoadStringA(GetModuleHandleW(nullptr), id, s, sizeof s);
        if (!n) continue;
        HWND label = CreateWindowExA(0, "Static", "", WS_CHILD, 0, 0, 430, 72, parent, nullptr, nullptr, nullptr);
        SendMessageA(label, WM_SETFONT, reinterpret_cast<WPARAM>(font), 0);
        SetWindowTextA(label, s);
        if (hasChinese(label)) {
            ++lines;
            POINT was;
            SetViewportOrgEx(dc, lines % 2 ? 4 : 504, y, &was);
            SendMessageA(label, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
            SetViewportOrgEx(dc, was.x, was.y, nullptr);
            SelectObject(dc, font);
            SIZE size{};
            CHECK(GetTextExtentPoint32A(dc, s, n, &size) && size.cx > 13);
            if (n < 60) TextOutA(dc, (lines % 2 ? 4 : 504) + 250, y, s, n);
            if (lines % 2 == 0) y += 56;
        } else {
            char back[1024];
            GetWindowTextA(label, back, 1024);
            CHECK(!strcmp(back, s));  // everything else is left alone
        }
        DestroyWindow(label);
    }
    printf("%d lines\n", lines);
    CHECK(lines == LINES);

    // Check boxes measure their label with an untouched device context, then draw it in the semibold
    // default font, 24 pixels from the edge of a control that is 22 pixels wider than the label.
    LOGFONTA gui{};
    GetObjectA(GetStockObject(DEFAULT_GUI_FONT), sizeof gui, &gui);
    gui.lfWeight = FW_SEMIBOLD;
    HFONT bold = CreateFontIndirectA(&gui);
    HDC fresh = CreateCompatibleDC(screen);
    SelectObject(dc, bold);
    y = height - 200;
    struct { UINT id; int left, room; } const boxes[] = {  // left edge and distance to the next control
        {37, 28, 138}, {38, 28, 138}, {39, 28, 138}, {45, 28, 138}, {44, 25, 143}, {46, 42, 260},
        {42, 166, 140}, {41, 168, 138}, {43, 168, 138}, {54, 168, 138}, {55, 168, 138}};
    for (auto& box : boxes) {
        char s[256];
        const int n = LoadStringA(GetModuleHandleW(nullptr), box.id, s, sizeof s);
        SIZE asked{}, drawn{};
        CHECK(n && GetTextExtentPoint32A(fresh, s, n, &asked) && GetTextExtentPoint32A(dc, s, n, &drawn));
        printf("check box %u: %ld wide, %ld needed, %d available\n", box.id, asked.cx + 22, drawn.cx + 24, box.room);
        CHECK(asked.cx + 22 >= drawn.cx + 24 && asked.cx + 22 <= box.room);
        RECT clip{box.left, y, box.left + 22 + asked.cx, y + 18};
        FrameRect(dc, &clip, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        TextOutA(dc, box.left + 24, y, s, n);
        y += 18;
    }
    DeleteDC(fresh);
    SelectObject(dc, old);
    CHECK(save(dc, bitmap, width, height, "launcher_text.bmp"));

    HBITMAP play = LoadBitmapA(GetModuleHandleW(nullptr), "PLAYU"), page = static_cast<HBITMAP>(LoadImageA(GetModuleHandleW(nullptr), MAKEINTRESOURCEA(164), IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION));
    BITMAP b{};
    CHECK(play && GetObjectA(play, sizeof b, &b) && b.bmWidth == 100 && b.bmHeight == 30);
    CHECK(page && GetObjectA(page, sizeof b, &b) && b.bmWidth == 456 && b.bmHeight == 480);
    CHECK(!LoadBitmapA(GetModuleHandleW(nullptr), "CLOSEU"));  // not ours, and this program has none
    printf(g_failures ? "%d FAILED\n" : "all checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}
