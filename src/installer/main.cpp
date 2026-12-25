#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <objidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <memory>
#include <thread>
#pragma warning(push, 3)
namespace Gdiplus { using std::max; using std::min; }
#include <gdiplus.h>
#pragma warning(pop)
#include "core.h"
#include "resource.h"

using Gdiplus::Color;
using Gdiplus::PointF;
using Gdiplus::REAL;

enum class Tone { Plain, Busy, Good, Bad };

const UINT WM_DONE = WM_APP + 1;  // lp: the Result, to be deleted
const COLORREF kField = RGB(3, 16, 34)  /* also in draw_installer.py */;

const wchar_t kHome[] = L"https://blog.blfy.cc/";

static Payload g_payload;
static HFONT g_text;
static HBITMAP g_page;      // the picture behind everything, in the size of the window
static HBRUSH g_field;
static double g_scale = 1;  // pixels of the window per pixel in resource.h
static std::unique_ptr<Gdiplus::PrivateFontCollection> g_labels;
static Tone g_tone = Tone::Plain;
static Tone g_patch = Tone::Plain, g_mod = Tone::Plain;
static ULONGLONG g_since;   // when the work began
static HWND g_hot;          // the button under the mouse

struct Box { int x, y, w, h; };
static Box scaled(Box b) {
    const auto s = [](int v) { return static_cast<int>(v * g_scale + 0.5); };
    return {s(b.x), s(b.y), s(b.w), s(b.h)};
}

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

// The picture is a PNG of three times the size.
static void loadPage() {
    const auto png = resource(IDR_PAGE);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, png.size());
    if (!memory) return;
    memcpy(GlobalLock(memory), png.data(), png.size());
    GlobalUnlock(memory);
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &stream))) return;
    {
        Gdiplus::Bitmap picture(stream);
        const Box b = scaled({R_WINDOW});
        Gdiplus::Bitmap page(b.w, b.h, PixelFormat32bppRGB);
        Gdiplus::Graphics g(&page);
        Gdiplus::ImageAttributes edges;
        edges.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        g.DrawImage(&picture, Gdiplus::Rect(0, 0, b.w, b.h), 0, 0, picture.GetWidth(), picture.GetHeight(), Gdiplus::UnitPixel, &edges);
        page.GetHBITMAP(Color(0, 0, 0), &g_page);
    }
    stream->Release();
}

static void paintPage(HDC to, int x, int y) {  // x, y: where the window begins, seen from `to`
    HDC from = CreateCompatibleDC(to);
    HGDIOBJ old = SelectObject(from, g_page);
    const Box b = scaled({R_WINDOW});
    BitBlt(to, x, y, b.w, b.h, from, 0, 0, SRCCOPY);
    SelectObject(from, old);
    DeleteDC(from);
}

static Color with(Color c, int alpha) { return Color(static_cast<BYTE>(alpha), c.GetR(), c.GetG(), c.GetB()); }

// Light around a line: wide and faint strokes below narrow and bright ones.
static void glow(Gdiplus::Graphics& g, const Gdiplus::GraphicsPath& path, Color c, REAL reach, int strength) {
    for (int i = 6; i > 0; --i) {
        Gdiplus::Pen pen(with(c, strength / 6), reach * i / 3);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        g.DrawPath(&pen, &path);
    }
}

static void paintButton(Gdiplus::Graphics& g, const DRAWITEMSTRUCT& d) {
    using namespace Gdiplus;
    const REAL s = static_cast<REAL>(g_scale), width = static_cast<REAL>(d.rcItem.right), height = static_cast<REAL>(d.rcItem.bottom);
    const bool off = (d.itemState & ODS_DISABLED) != 0, down = (d.itemState & ODS_SELECTED) != 0, hot = !off && g_hot == d.hwndItem;
    const Color cyan(70, 205, 255), orange(255, 130, 40), white(240, 252, 255);
    if (d.CtlID == IDC_MINIMIZE || d.CtlID == IDC_EXIT) {
        const REAL x = width / 2, y = height / 2, r = 5 * s;
        Pen pen(off ? Color(60, 90, 110) : hot ? (d.CtlID == IDC_EXIT ? orange : white) : cyan, 1.6f * s);
        if (d.CtlID == IDC_EXIT) { g.DrawLine(&pen, x - r, y - r, x + r, y + r); g.DrawLine(&pen, x - r, y + r, x + r, y - r); }
        else g.DrawLine(&pen, x - r, y + r, x + r, y + r);
        return;
    }
    const REAL in = 5 * s, cut = 11 * s, r = width - in, b = height - in;  // the space around it is for the light
    const PointF corners[] = {{in + cut, in}, {r, in}, {r, b - cut}, {r - cut, b}, {in, b}, {in, in + cut}};
    GraphicsPath shape;
    shape.AddPolygon(corners, 6);
    const bool main = d.CtlID == IDC_INSTALL;
    const Color light = off ? Color(48, 78, 98) : d.CtlID == IDC_REMOVE ? orange : cyan;
    if (!off) glow(g, shape, light, 1.5f * s, hot ? 200 : main ? 130 : 60);
    const auto mix = [&](double part) { return Color(static_cast<BYTE>(light.GetR() * part), static_cast<BYTE>(8 + light.GetG() * part * 0.8), static_cast<BYTE>(18 + light.GetB() * part * 0.9)); };
    const double base = off ? 0.08 : down ? 0.75 : hot ? 0.55 : main ? 0.42 : 0.12;
    LinearGradientBrush face(PointF(0, in - 1), PointF(0, b + 1), mix(base), mix(base * 0.45));
    g.FillPath(&face, &shape);
    Pen edge(light, 1.4f * s);
    g.DrawPath(&edge, &shape);
    if ((d.itemState & ODS_FOCUS) && !(d.itemState & ODS_NOFOCUSRECT)) {
        const REAL n = in + 4 * s, c = cut - 1.5f * s, nr = width - n, nb = height - n;
        const PointF inner[] = {{n + c, n}, {nr, n}, {nr, nb - c}, {nr - c, nb}, {n, nb}, {n, n + c}};
        Pen mark(with(white, 190), s);
        g.DrawPolygon(&mark, inner, 6);
    }
    wchar_t text[32];
    GetWindowTextW(d.hwndItem, text, 32);
    std::wstring label = text;
    label = label.substr(0, label.find(L'('));  // the letter for the keyboard is not drawn
    FontFamily family;
    int found = 0;
    if (g_labels) g_labels->GetFamilies(1, &family, &found);
    StringFormat middle;
    middle.SetAlignment(StringAlignmentCenter);
    middle.SetLineAlignment(StringAlignmentCenter);
    GraphicsPath letters;
    letters.AddString(label.c_str(), -1, found ? &family : FontFamily::GenericSansSerif(), FontStyleRegular, 21 * s, RectF(0, 0, width, height), &middle);
    // The font sits low in its line, so the letters are centred by their own shape.
    RectF bounds;
    letters.GetBounds(&bounds);
    Matrix move;
    move.Translate((width - bounds.Width) / 2 - bounds.X, (height - bounds.Height) / 2 - bounds.Y);
    letters.Transform(&move);
    if (!off) glow(g, letters, light, 1.2f * s, main || hot ? 130 : 60);
    SolidBrush brush(off ? Color(92, 122, 140) : white);
    g.FillPath(&brush, &letters);
}

// A line that a light trail runs along while files are written; it stays lit when the work is done.
static void paintTrack(Gdiplus::Graphics& g, const RECT& r) {
    using namespace Gdiplus;
    const REAL s = static_cast<REAL>(g_scale), y = r.bottom / 2.0f, a = 4 * s, b = r.right - 4 * s;
    Pen rail(Color(150, 30, 96, 136), s);
    g.DrawLine(&rail, a, y, b, y);
    if (g_tone == Tone::Plain) return;
    const Color light = g_tone == Tone::Bad ? Color(255, 130, 40) : Color(70, 205, 255);
    REAL from = a, to = b;
    if (g_tone == Tone::Busy) {
        const REAL tail = (b - a) * 0.4f;
        const double at = static_cast<double>((GetTickCount64() - g_since) % 1500) / 1500;
        to = a + static_cast<REAL>((b - a + tail) * at);
        from = to - tail;
        g.SetClip(RectF(a, 0, b - a, static_cast<REAL>(r.bottom)));
    }
    for (int i = 10; i >= 0; --i) {
        const Color c = i ? with(light, 34 - 3 * i) : Color(235, 251, 255);
        LinearGradientBrush fade(PointF(from - 1, 0), PointF(to + 1, 0), g_tone == Tone::Busy ? with(c, 0) : c, c);
        Pen pen(&fade, (i ? 1.2f * i : 1.6f) * s);
        g.DrawLine(&pen, from, y, to, y);
    }
}

static void paintText(HDC dc, const DRAWITEMSTRUCT& d) {
    wchar_t text[1024];
    GetWindowTextW(d.hwndItem, text, 1024);
    RECT r = d.rcItem;
    HGDIOBJ old = SelectObject(dc, g_text);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, d.CtlID == IDC_VERSION ? RGB(120, 190, 225) : g_tone == Tone::Bad ? RGB(255, 170, 105) : g_tone == Tone::Good ? RGB(225, 250, 255) : RGB(165, 222, 250));
    DrawTextW(dc, text, -1, &r, DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    SelectObject(dc, old);
}

// A mark, the name and, behind the tab, what was found.
static void paintNeed(HDC dc, const DRAWITEMSTRUCT& d) {
    const Tone tone = d.CtlID == IDC_PATCH ? g_patch : g_mod;
    const COLORREF found = tone == Tone::Bad ? RGB(255, 170, 105) : tone == Tone::Good ? RGB(90, 215, 255) : RGB(95, 130, 155);
    wchar_t b[256];
    GetWindowTextW(d.hwndItem, b, 256);
    const std::wstring all = b;
    const size_t tab = all.find(L'\t');
    const auto s = [](int v) { return static_cast<int>(v * g_scale + 0.5); };
    RECT mark{0, 0, s(7), s(7)}, name = d.rcItem, state = d.rcItem;
    OffsetRect(&mark, s(1), (d.rcItem.bottom - mark.bottom) / 2);
    HBRUSH brush = CreateSolidBrush(found);
    FillRect(dc, &mark, brush);
    DeleteObject(brush);
    name.left = s(18);
    state.left = s(180);
    HGDIOBJ old = SelectObject(dc, g_text);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(165, 222, 250));
    DrawTextW(dc, all.substr(0, tab).c_str(), -1, &name, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SetTextColor(dc, found);
    if (tab != std::wstring::npos) DrawTextW(dc, all.c_str() + tab + 1, -1, &state, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old);
}

static void paintLink(HDC dc, const DRAWITEMSTRUCT& d) {
    wchar_t text[32];
    GetWindowTextW(d.hwndItem, text, 32);
    const auto s = [](int v) { return static_cast<int>(v * g_scale + 0.5); };
    const COLORREF color = g_hot == d.hwndItem ? RGB(240, 252, 255) : RGB(90, 215, 255);
    RECT r = d.rcItem;
    r.left = s(4);
    HGDIOBJ old = SelectObject(dc, g_text);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    DrawTextW(dc, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_CALCRECT);
    SelectObject(dc, old);
    const RECT line{r.left, d.rcItem.bottom - s(2), r.right, d.rcItem.bottom - s(2) + (std::max)(1, s(1))};
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &line, brush);
    if ((d.itemState & ODS_FOCUS) && !(d.itemState & ODS_NOFOCUSRECT)) FrameRect(dc, &d.rcItem, brush);
    DeleteObject(brush);
}

static void paintItem(HWND w, const DRAWITEMSTRUCT& d) {
    const int width = d.rcItem.right, height = d.rcItem.bottom;
    HDC memory = CreateCompatibleDC(d.hDC);
    HBITMAP bitmap = CreateCompatibleBitmap(d.hDC, width, height);
    HGDIOBJ old = SelectObject(memory, bitmap);
    RECT place;
    GetWindowRect(d.hwndItem, &place);
    MapWindowPoints(nullptr, w, reinterpret_cast<POINT*>(&place), 2);
    paintPage(memory, -place.left, -place.top);
    if (d.CtlID == IDC_STATUS || d.CtlID == IDC_VERSION) paintText(memory, d);
    else if (d.CtlID == IDC_PATCH || d.CtlID == IDC_MOD) paintNeed(memory, d);
    else if (d.CtlID == IDC_HOME) paintLink(memory, d);
    else {
        Gdiplus::Graphics g(memory);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        if (d.CtlID == IDC_TRACK) paintTrack(g, d.rcItem);
        else paintButton(g, d);
    }
    BitBlt(d.hDC, 0, 0, width, height, memory, 0, 0, SRCCOPY);
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

static LRESULT CALLBACK button(HWND b, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (message == WM_MOUSEMOVE && g_hot != b) {
        HWND before = g_hot;
        g_hot = b;
        if (before) InvalidateRect(before, nullptr, FALSE);
        InvalidateRect(b, nullptr, FALSE);
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, b, 0};
        TrackMouseEvent(&t);
    } else if (message == WM_MOUSELEAVE && g_hot == b) {
        g_hot = nullptr;
        InvalidateRect(b, nullptr, FALSE);
    } else if (message == WM_SETCURSOR && GetDlgCtrlID(b) == IDC_HOME) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    } else if (message == WM_ERASEBKGND) return 1;
    return DefSubclassProc(b, message, wp, lp);
}

static void arrange(HWND w) {
    HDC screen = GetDC(nullptr);
    g_scale = GetDeviceCaps(screen, LOGPIXELSX) / 96.0;
    ReleaseDC(nullptr, screen);
    RECT area;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    const Box whole{R_WINDOW};
    g_scale = (std::min)({g_scale, (area.right - area.left) / double(whole.w), (area.bottom - area.top) / double(whole.h)});
    const Box b = scaled(whole);
    SetWindowPos(w, nullptr, (area.left + area.right - b.w) / 2, (area.top + area.bottom - b.h) / 2, b.w, b.h, SWP_NOZORDER | SWP_FRAMECHANGED);
    const struct { int id; Box box; } places[] = {{IDC_VERSION, {R_VERSION}}, {IDC_FOLDER, {R_FOLDER}}, {IDC_BROWSE, {R_BROWSE}}, {IDC_PATCH, {R_PATCH}}, {IDC_MOD, {R_MOD}}, {IDC_STATUS, {R_STATUS}},
                                                 {IDC_TRACK, {R_TRACK}}, {IDC_HOME, {R_HOME}}, {IDC_INSTALL, {R_INSTALL}}, {IDC_REMOVE, {R_REMOVE}}, {IDCANCEL, {R_CLOSE}},
                                                 {IDC_MINIMIZE, {R_MINIMIZE}}, {IDC_EXIT, {R_EXIT}}};
    for (const auto& p : places) {
        const Box at = scaled(p.box);
        MoveWindow(GetDlgItem(w, p.id), at.x, at.y, at.w, at.h, FALSE);
    }
    for (int id : {IDC_BROWSE, IDC_HOME, IDC_INSTALL, IDC_REMOVE, IDCANCEL, IDC_MINIMIZE, IDC_EXIT}) SetWindowSubclass(GetDlgItem(w, id), button, 1, 0);
}

static void say(HWND w, const std::wstring& text, Tone tone) {
    g_tone = tone;
    SetDlgItemTextW(w, IDC_STATUS, text.c_str());
    InvalidateRect(GetDlgItem(w, IDC_STATUS), nullptr, FALSE);
    InvalidateRect(GetDlgItem(w, IDC_TRACK), nullptr, FALSE);
}

static void showNeeds(HWND w) {
    const Needs n = needs(folder(w));
    const std::wstring version(n.modVersion.begin(), n.modVersion.end());
    g_patch = !n.game ? Tone::Plain : n.patch ? Tone::Good : Tone::Bad;
    g_mod = !n.game ? Tone::Plain : n.mod && n.engine && !n.overwritten ? Tone::Good : Tone::Bad;
    const std::wstring patch = !n.game ? L"未检测" : n.patch ? L"已安装" : L"没有安装";
    const std::wstring mod = !n.game ? L"未检测" : !n.mod ? L"没有安装，需要 1.1b" : n.overwritten ? L"被 1.042 盖掉了一部分，需要重新安装" : !n.engine ? L"引擎文件不符，需要重新安装" :
        version.empty() ? L"已安装，没有找到版本记录，推荐用 1.1b" : L"已安装 " + version + (version == L"v1.1b" ? L"" : L"，推荐用 1.1b");
    SetDlgItemTextW(w, IDC_PATCH, (L"非官方补丁 1.042\t" + patch).c_str());
    SetDlgItemTextW(w, IDC_MOD, (L"Killer App Mod\t" + mod).c_str());
    for (int id : {IDC_PATCH, IDC_MOD}) InvalidateRect(GetDlgItem(w, id), nullptr, FALSE);
}

static void refresh(HWND w, const Result* result = nullptr) {
    showNeeds(w);
    const State s = inspect(folder(w), g_payload);
    const bool can = s == State::Ready || s == State::Installed || s == State::Incomplete || s == State::OtherVersion;
    if (result) say(w, result->text, result->ok ? Tone::Good : Tone::Bad);
    else say(w, describe(s), s == State::Installed ? Tone::Good : can ? Tone::Plain : Tone::Bad);
    EnableWindow(GetDlgItem(w, IDC_INSTALL), can);
    SetDlgItemTextW(w, IDC_INSTALL, s == State::Installed ? L"重新安装(&I)" : s == State::Incomplete ? L"修复(&I)" : s == State::OtherVersion ? L"更新(&I)" : L"安装(&I)");
    EnableWindow(GetDlgItem(w, IDC_REMOVE), s == State::Installed || s == State::Incomplete || s == State::OtherVersion);
}

static void enable(HWND w, bool on) {
    for (int id : {IDC_FOLDER, IDC_BROWSE, IDC_INSTALL, IDC_REMOVE, IDCANCEL, IDC_EXIT}) EnableWindow(GetDlgItem(w, id), on);
}

static void begin(HWND w, bool add) {
    say(w, add ? L"正在安装，请稍候" : L"正在卸载，请稍候", Tone::Busy);
    enable(w, false);
    g_since = GetTickCount64();
    SetTimer(w, 1, 15, nullptr);
    std::thread([w, add, game = folder(w)] {
        auto r = std::make_unique<Result>(add ? install(game, g_payload) : uninstall(game, g_payload));
        if (PostMessageW(w, WM_DONE, add, reinterpret_cast<LPARAM>(r.get()))) r.release();
    }).detach();
}

static void browse(HWND w) {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"选择游戏的安装目录");
    IShellItem* item = nullptr;
    wchar_t* path = nullptr;
    if (SUCCEEDED(d->Show(w)) && SUCCEEDED(d->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        SetDlgItemTextW(w, IDC_FOLDER, path);
    CoTaskMemFree(path);
    if (item) item->Release();
    d->Release();
}

// Explorer hands the address to the browser with the rights of the desktop, not with those of this program.
static void openHome(HWND w) {
    wchar_t explorer[MAX_PATH];
    if (!GetWindowsDirectoryW(explorer, MAX_PATH - 20)) return;
    wcscat_s(explorer, L"\\explorer.exe");
    ShellExecuteW(w, L"open", explorer, kHome, nullptr, SW_SHOWNORMAL);
}

static INT_PTR CALLBACK window(HWND w, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
    case WM_INITDIALOG: {
        HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP));
        SendMessageW(w, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(w, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
        // The resource compiler gives every window with a title a caption.
        SetWindowLongPtrW(w, GWL_STYLE, GetWindowLongPtrW(w, GWL_STYLE) & ~static_cast<LONG_PTR>(WS_CAPTION));
        arrange(w);
        loadPage();
        g_field = CreateSolidBrush(kField);
        g_text = CreateFontW(-static_cast<int>(15 * g_scale + 0.5), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
        SendDlgItemMessageW(w, IDC_FOLDER, WM_SETFONT, reinterpret_cast<WPARAM>(g_text), FALSE);
        SetDlgItemTextW(w, IDC_FOLDER, findGame().c_str());
        refresh(w);
        HWND first = GetDlgItem(w, IDC_INSTALL);
        SetFocus(IsWindowEnabled(first) ? first : GetDlgItem(w, IDC_BROWSE));
        return FALSE;
    }
    case WM_ERASEBKGND:
        paintPage(reinterpret_cast<HDC>(wp), 0, 0);
        SetWindowLongPtrW(w, DWLP_MSGRESULT, 1);
        return TRUE;
    case WM_NCHITTEST: {  // the picture above the panel moves the window
        POINT p{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        ScreenToClient(w, &p);
        const Box panel = scaled({R_PANEL});
        SetWindowLongPtrW(w, DWLP_MSGRESULT, p.y < panel.y ? HTCAPTION : HTCLIENT);
        return TRUE;
    }
    case WM_NCLBUTTONDBLCLK:
        return TRUE;  // no maximizing
    case WM_CTLCOLORSTATIC:  // the folder while it is disabled
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wp), RGB(215, 244, 255));
        SetBkColor(reinterpret_cast<HDC>(wp), kField);
        return reinterpret_cast<INT_PTR>(g_field);
    case WM_DRAWITEM:
        paintItem(w, *reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_TIMER:
        InvalidateRect(GetDlgItem(w, IDC_TRACK), nullptr, FALSE);
        return TRUE;
    case WM_DONE: {
        std::unique_ptr<Result> r(reinterpret_cast<Result*>(lp));
        KillTimer(w, 1);
        enable(w, true);
        refresh(w, r.get());
        MessageBeep(r->ok ? MB_ICONINFORMATION : MB_ICONWARNING);
        SetFocus(GetDlgItem(w, r->ok ? IDCANCEL : IDC_BROWSE));
        return TRUE;
    }
    case WM_COMMAND:
        if (g_tone == Tone::Busy && LOWORD(wp) != IDC_MINIMIZE && LOWORD(wp) != IDC_HOME) return TRUE;
        switch (LOWORD(wp)) {
        case IDOK: {  // Enter presses the button that has the focus
            HWND at = GetFocus();
            const int id = GetDlgCtrlID(at);
            if (id == IDC_BROWSE || id == IDC_HOME || id == IDC_INSTALL || id == IDC_REMOVE || id == IDCANCEL) SendMessageW(at, BM_CLICK, 0, 0);
            return TRUE;
        }
        case IDC_FOLDER:
            if (HIWORD(wp) == EN_CHANGE) refresh(w);
            return TRUE;
        case IDC_BROWSE:
            browse(w);
            return TRUE;
        case IDC_INSTALL:
        case IDC_REMOVE:
            begin(w, LOWORD(wp) == IDC_INSTALL);
            return TRUE;
        case IDC_HOME:
            openHome(w);
            return TRUE;
        case IDC_MINIMIZE:
            ShowWindow(w, SW_MINIMIZE);
            return TRUE;
        case IDC_EXIT:
        case IDCANCEL:
            EndDialog(w, 0);
            return TRUE;
        }
        break;
    case WM_DESTROY:
        DeleteObject(g_text);
        DeleteObject(g_page);
        DeleteObject(g_field);
        break;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetDllDirectoryW(L"");
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    const auto info = resource(IDR_INFO);
    g_payload = readPayload(std::string(info.begin(), info.end()), resource(IDR_CAB));
    ULONG_PTR drawing = 0;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&drawing, &input, nullptr) != Gdiplus::Ok) return 1;
    const auto font = resource(IDR_LABELS);
    g_labels = std::make_unique<Gdiplus::PrivateFontCollection>();
    g_labels->AddMemoryFont(font.data(), static_cast<int>(font.size()));
    DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_MAIN), nullptr, window, 0);
    g_labels.reset();
    Gdiplus::GdiplusShutdown(drawing);
    CoUninitialize();
    return 0;
}
