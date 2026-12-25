// CRES.DLL replacement: carries the translated string table and teaches the
// LithTech engine to accept two-byte GB2312 text. Nothing on disk is patched;
// every hook is installed in memory after its original bytes were checked.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <imm.h>
#include <mmsystem.h>
#include <psapi.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr UINT kCodePage = 936;  // only the GB2312 part (both bytes >= 0xA1) is used
HMODULE g_self = nullptr;
char g_state[512] = "not started";

bool isLead(unsigned c) { return c >= 0xA1 && c <= 0xF7; }
bool isTrail(unsigned c) { return c >= 0xA1 && c <= 0xFE; }

// ---------------------------------------------------------------- strings

// Lines that the interface pushes below its scaled layout with leading newlines.
// The mod ships one string table per picture shape; one table serves all here.
struct Padding { UINT id; uint8_t wide, tall, normal; };  // 16:9, 16:10, 4:3
constexpr Padding kPadding[] = {{1009, 8, 5, 0}, {1019, 8, 5, 0}, {22593, 14, 16, 19}};

int paddingFor(const Padding& p, int width, int height) {
    if (width <= 0 || height <= 0) return p.wide;
    double shape = static_cast<double>(width) / height;
    return shape > 1.69 ? p.wide : shape > 1.45 ? p.tall : p.normal;
}

int leadingNewlines(UINT id) {
    for (auto& p : kPadding) {
        if (p.id != id) continue;
        RECT area{};
        DWORD process = 0;
        HWND window = GetForegroundWindow();
        if (window) GetWindowThreadProcessId(window, &process);
        if (process != GetCurrentProcessId() || !GetClientRect(window, &area) || area.bottom < 200)
            area = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        return paddingFor(p, area.right, area.bottom);
    }
    return 0;
}

std::string resourceString(UINT id, bool* found) {
    const wchar_t* text = nullptr;
    int n = LoadStringW(g_self, id, reinterpret_cast<LPWSTR>(&text), 0);
    *found = n > 0;
    std::string out;
    if (n <= 0) return out;
    out.reserve(n * 2);
    out.assign(leadingNewlines(id), '\n');
    for (int i = 0; i < n; ++i) {
        if (text[i] < 0x80) {
            out.push_back(static_cast<char>(text[i]));
            continue;
        }
        char b[4];
        BOOL lost = FALSE;
        int k = WideCharToMultiByte(kCodePage, WC_NO_BEST_FIT_CHARS, text + i, 1, b, 4, nullptr, &lost);
        if (k == 2 && !lost && isLead(static_cast<uint8_t>(b[0])) && isTrail(static_cast<uint8_t>(b[1])))
            out.append(b, 2);
        else if (text[i] < 0x100)
            out.push_back(static_cast<char>(text[i]));  // Latin-1, as the engine font expects
        else
            out.push_back('?');
    }
    return out;
}

// Largest length <= limit that does not cut a two-byte character.
size_t safeCut(const char* s, size_t length, size_t limit) {
    if (length <= limit) return length;
    size_t i = 0;
    while (i < limit) {
        size_t step = isLead(static_cast<uint8_t>(s[i])) && i + 1 < length &&
                      isTrail(static_cast<uint8_t>(s[i + 1])) ? 2 : 1;
        if (i + step > limit) break;
        i += step;
    }
    return i;
}

int WINAPI hookLoadStringA(HINSTANCE module, UINT id, LPSTR buffer, int size) {
    if (module != g_self || !buffer || size <= 0) return LoadStringA(module, id, buffer, size);
    bool found;
    std::string s = resourceString(id, &found);
    size_t n = safeCut(s.data(), s.size(), static_cast<size_t>(size) - 1);
    memcpy(buffer, s.data(), n);
    buffer[n] = 0;
    return static_cast<int>(n);
}

// FormatMessage for FROM_STRING templates. The system version converts through
// the ANSI code page, which destroys GB2312 text on non-Chinese systems.
std::string formatMessage(const char* f, const DWORD* args) {
    std::string out;
    while (*f) {
        if (*f != '%') {
            if (*f == '\r') { ++f; continue; }
            out.push_back(*f++);
            continue;
        }
        ++f;
        if (!*f) break;
        if (*f == '0') break;
        if (*f == 'n') { out += "\r\n"; ++f; continue; }
        if (*f == 'r') { out += '\r'; ++f; continue; }
        if (*f == 't') { out += '\t'; ++f; continue; }
        if (*f < '1' || *f > '9') { out.push_back(*f++); continue; }
        int index = *f++ - '0';
        if (*f >= '0' && *f <= '9') index = index * 10 + (*f++ - '0');
        std::string spec = "s";
        if (*f == '!') {
            const char* end = strchr(f + 1, '!');
            if (end) { spec.assign(f + 1, end); f = end + 1; }
        }
        DWORD value = args ? args[index - 1] : 0;
        char type = spec.empty() ? 's' : spec.back();
        if (type == 's' || type == 'S') {
            const char* s = value ? reinterpret_cast<const char*>(value) : "(null)";
            int width = 0;
            bool left = false;
            const char* p = spec.c_str();
            if (*p == '-') { left = true; ++p; }
            while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
            size_t n = strlen(s);
            if (*p == '.') {
                size_t precision = 0;
                for (++p; *p >= '0' && *p <= '9'; ++p) precision = precision * 10 + (*p - '0');
                n = safeCut(s, n, precision);
            }
            size_t pad = width > static_cast<int>(n) ? width - n : 0;
            if (!left) out.append(pad, ' ');
            out.append(s, n);
            if (left) out.append(pad, ' ');
        } else if (strchr("diuxXoc", type)) {
            char number[128];
            _snprintf_s(number, _TRUNCATE, ("%" + spec).c_str(), value);
            out += number;
        } else {
            out += "%" + spec;
        }
    }
    return out;
}

DWORD WINAPI hookFormatMessageA(DWORD flags, LPCVOID source, DWORD id, DWORD language,
                                LPSTR buffer, DWORD size, va_list* arguments) {
    constexpr DWORD kHandled = FORMAT_MESSAGE_FROM_STRING | FORMAT_MESSAGE_ALLOCATE_BUFFER |
                               FORMAT_MESSAGE_ARGUMENT_ARRAY;
    if (!(flags & FORMAT_MESSAGE_FROM_STRING) || (flags & ~kHandled) || !source || !buffer)
        return FormatMessageA(flags, source, id, language, buffer, size, arguments);
    const DWORD* args = nullptr;
    if (arguments)
        args = (flags & FORMAT_MESSAGE_ARGUMENT_ARRAY) ? reinterpret_cast<const DWORD*>(arguments)
                                                       : reinterpret_cast<const DWORD*>(*arguments);
    std::string s = formatMessage(static_cast<const char*>(source), args);
    if (flags & FORMAT_MESSAGE_ALLOCATE_BUFFER) {
        size_t bytes = s.size() + 1;
        if (bytes < size) bytes = size;
        char* p = static_cast<char*>(LocalAlloc(LMEM_FIXED, bytes));
        if (!p) return 0;
        memcpy(p, s.c_str(), s.size() + 1);
        *reinterpret_cast<char**>(buffer) = p;
        return static_cast<DWORD>(s.size());
    }
    if (!size) return 0;
    size_t n = safeCut(s.data(), s.size(), size - 1);
    memcpy(buffer, s.data(), n);
    buffer[n] = 0;
    return static_cast<DWORD>(n);
}

// ---------------------------------------------------------------- imports

HMODULE WINAPI hookLoadLibraryA(LPCSTR name);
struct ShellHooks { bool subtitles, messages, prompts, elements, resolutions, loading, names; };
void hookShell(HMODULE shell, ShellHooks& done);

bool replacePointer(void** slot, void* value) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = value;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return true;
}

int hookImports(HMODULE module) {
    auto base = reinterpret_cast<uint8_t*>(module);
    if (!module || module == g_self) return 0;
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    void* const wanted[][2] = {
        {reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "LoadStringA")),
         reinterpret_cast<void*>(hookLoadStringA)},
        {reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "FormatMessageA")),
         reinterpret_cast<void*>(hookFormatMessageA)},
        {reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryA")),
         reinterpret_cast<void*>(hookLoadLibraryA)},
    };
    int count = 0;
    for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        const char* dll = reinterpret_cast<const char*>(base + imp->Name);
        if (_stricmp(dll, "user32.dll") && _stricmp(dll, "kernel32.dll")) continue;
        // Compare by name where names exist: compatibility shims redirect the pointers.
        auto names = imp->OriginalFirstThunk
                         ? reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk) : nullptr;
        auto slots = reinterpret_cast<void**>(base + imp->FirstThunk);
        for (int i = 0; slots[i]; ++i) {
            const char* name = nullptr;
            if (names && names[i].u1.AddressOfData && !IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal))
                name = reinterpret_cast<const char*>(
                    reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData)->Name);
            static const char* const kNames[] = {"LoadStringA", "FormatMessageA", "LoadLibraryA"};
            for (int k = 0; k < 3; ++k) {
                bool match = name ? !strcmp(name, kNames[k]) : slots[i] == wanted[k][0];
                if (match && slots[i] != wanted[k][1] && replacePointer(&slots[i], wanted[k][1])) ++count;
            }
        }
    }
    return count;
}

HMODULE WINAPI hookLoadLibraryA(LPCSTR name) {
    HMODULE module = LoadLibraryA(name);
    DWORD error = GetLastError();
    // Only game modules: they import the ANSI string functions from cres.
    if (module && GetProcAddress(module, "SetMasterDatabase")) {
        hookImports(module);
        ShellHooks done{};
        hookShell(module, done);
    }
    SetLastError(error);
    return module;
}

// The client shell is mapped before cres, under a temporary file name.
int hookLoadedGameModules(ShellHooks& done) {
    HMODULE modules[512];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &bytes)) return 0;
    int count = 0;
    DWORD n = bytes / sizeof(HMODULE);
    for (DWORD i = 0; i < n && i < 512; ++i)
        if (GetProcAddress(modules[i], "SetMasterDatabase")) {
            count += hookImports(modules[i]);
            hookShell(modules[i], done);
        }
    return count;
}

// ------------------------------------------------------------------- font

// The engine's string: begin, end, end of storage.
struct WideString {
    const uint16_t* begin;
    const uint16_t* end;
    const uint16_t* limit;
};

// Joins widened GB2312 byte pairs into one character code. Returns false when
// there was nothing to join, so untouched text takes the original path.
bool joinPairs(const WideString* in, std::vector<uint16_t>& out) {
    if (!in || !in->begin || in->end <= in->begin) return false;
    const uint16_t* p = in->begin;
    const uint16_t* const e = in->end;
    const uint16_t* q = p;
    while (q < e && !isLead(*q)) ++q;
    if (q == e) return false;
    out.clear();
    out.reserve(e - p + 1);
    while (p < e) {
        if (isLead(*p) && p + 1 < e && isTrail(p[1])) {
            out.push_back(static_cast<uint16_t>(*p << 8 | p[1]));
            p += 2;
        } else if (isLead(*p) && p + 1 == e && !out.empty() && out.back() > 0xFF) {
            ++p;  // the game cut a character in half
        } else {
            out.push_back(*p++);
        }
    }
    out.push_back(0);
    return true;
}

using TextFn = int(__thiscall*)(void*, const WideString*);
TextFn g_plainSetText, g_formattedSetText, g_fontWidth;

int callJoined(TextFn original, void* self, const WideString* text) {
    std::vector<uint16_t> joined;
    if (!joinPairs(text, joined)) return original(self, text);
    WideString s{joined.data(), joined.data() + joined.size() - 1, joined.data() + joined.size()};
    return original(self, &s);
}
// A text whose characters lie on several textures is drawn from a list per texture. The engine leaves the
// lists alone when the text becomes empty, and the old text stays on the picture. Marks an empty text (+14h
// begin, +18h end) as one with a single texture (+24h): that one is drawn by its length.
int clearedWhenEmpty(int result, void* text) {
    auto object = static_cast<uint8_t*>(text);
    if (*reinterpret_cast<uint16_t**>(object + 0x14) == *reinterpret_cast<uint16_t**>(object + 0x18)) object[0x24] = 1;
    return result;
}

int __fastcall hookPlainSetText(void* self, int, const WideString* t) {
    return clearedWhenEmpty(callJoined(g_plainSetText, self, t), self);
}
int __fastcall hookFormattedSetText(void* self, int, const WideString* t) {
    constexpr size_t kLongest = 1023;  // beyond this the engine loses the terminator of its own copy
    std::vector<uint16_t> text;
    if (!joinPairs(t, text)) {
        if (!t || t->end - t->begin <= static_cast<ptrdiff_t>(kLongest))
            return clearedWhenEmpty(g_formattedSetText(self, t), self);
        text.assign(t->begin, t->end);
        text.push_back(0);
    }
    if (text.size() > kLongest + 1) {
        text.resize(kLongest + 1);
        text.back() = 0;
    }
    WideString s{text.data(), text.data() + text.size() - 1, text.data() + text.size()};
    return clearedWhenEmpty(g_formattedSetText(self, &s), self);
}
int __fastcall hookFontWidth(void* self, int, const WideString* t) { return callJoined(g_fontWidth, self, t); }

bool contains(const uint16_t* set, unsigned c) {
    for (; *set; ++set)
        if (*set == c) return true;
    return false;
}

// GB2312 codes that must not start or end a line.
const uint16_t kNoStart[] = {
    0xA3AC, 0xA1A3, 0xA1A2, 0xA3BB, 0xA3BA, 0xA3BF, 0xA3A1, 0xA3A9, 0xA1B7, 0xA1B5, 0xA1B9, 0xA1BB,
    0xA1BF, 0xA1BD, 0xA1B1, 0xA1AF, 0xA1AD, 0xA1AA, 0xA3A5, 0xA1A4, ',', '.', ';', ':', '!', '?',
    ')', ']', '}', '%', '"', '\'', 0};
const uint16_t kNoEnd[] = {0xA3A8, 0xA1B6, 0xA1B4, 0xA1B8, 0xA1BA, 0xA1BE, 0xA1BC, 0xA1B0, 0xA1AE, 0xA1A4, '(', '[', '{', '$', 0};

// Little words that belong to what stands in front of them.
const uint16_t kParticles[] = {0xB5C4, 0xC1CB, 0xC2F0, 0xC4D8, 0xB0C9, 0xC3C7, 0xD7C5, 0xB9FD, 0xB5C3, 0xB5D8, 0};  // 的了吗呢吧们着过得地

// Pairs of characters inside words, sorted; made by tools/words.py.
const uint32_t* g_pairs;
size_t g_pairCount;

void loadPairs() {
    HRSRC found = FindResourceA(g_self, "WORDS", MAKEINTRESOURCEA(10));
    if (!found) return;
    g_pairs = static_cast<const uint32_t*>(LockResource(LoadResource(g_self, found)));
    g_pairCount = g_pairs ? SizeofResource(g_self, found) / sizeof *g_pairs : 0;
}

bool insideWord(unsigned p, unsigned c) {
    return p > 0xFF && c > 0xFF && std::binary_search(g_pairs, g_pairs + g_pairCount, p << 16 | c);
}

bool mayBreak(unsigned p, unsigned c) {
    if (p == ' ') return c != ' ';
    return (c > 0xFF || p > 0xFF) && c != ' ' && !contains(kNoStart, c) && !contains(kNoEnd, p) &&
           !insideWord(p, c);
}

int glyphAdvance(const uint8_t* poly, unsigned c) {
    auto font = *reinterpret_cast<const uint8_t* const*>(poly + 0x20);
    const int height = *reinterpret_cast<const int*>(poly + 0x7C), own = *reinterpret_cast<const uint16_t*>(font + 0x16);
    if (c == ' ' || own <= 0) return height / 4;
    auto page = reinterpret_cast<const uint8_t* const* const*>(font + 0x20)[c >> 8];
    auto glyph = page ? page[c & 0xFF] : nullptr;
    return glyph ? *reinterpret_cast<const int16_t*>(glyph + 2) * height / own : height / 2;
}

// A paragraph that needs one more line would often leave one or two characters on it. Ends the line
// before the last one early instead, best behind punctuation. True when the place for that is in
// front of this character. The answer for one place does not depend on where the engine asks.
bool endsEarly(const uint8_t* poly, int index, int lineWidth, int wrap, int spacing) {
    constexpr int kMost = 40;
    auto text = *reinterpret_cast<const uint16_t* const*>(poly + 0x14);
    auto end = *reinterpret_cast<const uint16_t* const*>(poly + 0x18);
    const int unit = *reinterpret_cast<const int*>(poly + 0x7C);
    if (unit <= 0 || wrap < unit * 8) return false;
    const int limit = std::min(unit * 12, wrap / 2);
    int before[kMost], n = 0, rest = 0;
    bool wide = false;
    for (const uint16_t* t = text + index; t < end && *t && *t != '\n' && *t != '\r'; ++t, ++n) {
        if (n == kMost || rest > limit) return false;
        before[n] = rest;
        wide |= *t > 0xFF;
        rest += glyphAdvance(poly, *t) + spacing;
    }
    if (!wide || rest > limit || lineWidth + rest <= wrap) return false;
    int best = -1, cost = 0;
    for (int i = 0; i < n; ++i) {
        const unsigned p = text[index + i - 1], c = text[index + i];
        const int tail = rest - before[i];
        if (!mayBreak(p, c) || lineWidth + before[i] > wrap || tail < unit * 3) continue;
        int now = abs(tail - unit * 5) * 2 / unit;  // half a point for every quarter of a character
        if (tail < unit * 4 - unit / 4) now += 4;
        if (p == ' ' || contains(kNoStart, p)) now -= 9;
        else if (contains(kParticles, p)) now -= 2;
        if (contains(kParticles, c)) now += 5;
        if (best < 0 || now < cost) { best = i; cost = now; }
    }
    return best == 0;
}

// 0: leave the decision to the engine, 1: a line may end before this
// character, 2: the line has to end before it, 3: the same, but the engine
// already noted the width of the line at the space in front.
int __cdecl breakBefore(const uint8_t* poly, int index, int lineWidth, int glyphWidth) {
    auto text = *reinterpret_cast<const uint16_t* const*>(poly + 0x14);
    if (index <= 0 || lineWidth <= 0) return 0;
    unsigned c = text[index], p = text[index - 1];
    unsigned wrap = *reinterpret_cast<const unsigned*>(poly + 0x88);
    auto font = *reinterpret_cast<const uint8_t* const*>(poly + 0x20);
    int spacing = static_cast<int8_t>(font[0x1A]);
    bool full = wrap && static_cast<int>(wrap) < lineWidth + glyphWidth + spacing;
    // The engine lets the first character of a word stick out. A line wider than
    // the text box cannot be centred: its offset would become a huge number.
    if (p == '\n' || p == '\r') return 0;
    if (!full && wrap) full = mayBreak(p, c) && endsEarly(poly, index, lineWidth, static_cast<int>(wrap), spacing);
    if (p == ' ') return full ? 3 : 0;
    if (!mayBreak(p, c)) return 0;
    return full ? 2 : 1;
}

uint8_t *g_layoutContinue, *g_layoutBreak, *g_layoutNext;

// Replaces the ten bytes at 0x560821 in the line layout loop.
// ebp: glyph width, edi: line width so far, esi: text object.
__declspec(naked) void layoutHook() {
    __asm {
        push ebp
        push edi
        mov eax, [esp + 14h + 8]
        push eax
        push esi
        call breakBefore
        add esp, 16
        test eax, eax
        jz original
        cmp eax, 3
        je noted
        mov [esp + 3Ch], edi             // width of the line if it ends here
    noted:
        mov byte ptr [esp + 12h], 0      // inside a word
        mov byte ptr [esp + 13h], 0      // the line has a break position
        mov ebx, [esp + 14h]
        mov [esp + 1Ch], ebx             // start of the next word
        cmp eax, 2
        jae wrap
        jmp dword ptr [g_layoutNext]
    wrap:
        jmp dword ptr [g_layoutBreak]
    original:
        mov al, [esp + 12h]
        test al, al
        mov eax, [esp + 14h]
        jmp dword ptr [g_layoutContinue]
    }
}

// Fonts made for this DLL keep the original metrics but store their glyphs
// several times larger. The factor sits behind the font name: 'X', 'S', n.
// Runs in place of "call [eax+0CCh]" (poly, texture, u, v, w, h); esi: text object.
__declspec(naked) void glyphHook() {
    __asm {
        mov edx, [esi + 20h]
        cmp word ptr [edx + 111Ch], 5358h
        jne done
        movzx edx, byte ptr [edx + 111Eh]
        push edx
        fild dword ptr [esp]
        pop edx
        fld dword ptr [esp + 0Ch]
        fmul st, st(1)
        fstp dword ptr [esp + 0Ch]
        fld dword ptr [esp + 10h]
        fmul st, st(1)
        fstp dword ptr [esp + 10h]
        fld dword ptr [esp + 14h]
        fmul st, st(1)
        fstp dword ptr [esp + 14h]
        fmul dword ptr [esp + 18h]
        fstp dword ptr [esp + 18h]
    done:
        jmp dword ptr [eax + 0CCh]
    }
}

// The game reads the position (+48h, full screen +54h) and width (+50h, +5Ch) of
// the subtitles from its layout, in units of 1/640 of the picture width.
// Puts the text box in the middle and makes it wide enough for most lines. Runs in place of the two stores of the font size.
void __cdecl centreSubtitleBox(uint8_t* subtitle) {
    constexpr uint16_t kWidth = 320;
    for (auto [position, field] : {std::pair<int, int>{0x48, 0x50}, {0x54, 0x5C}}) {
        auto& width = *reinterpret_cast<uint16_t*>(subtitle + field);
        if (width < kWidth) width = kWidth;
        *reinterpret_cast<int*>(subtitle + position) = (640 - width) / 2;
    }
}
__declspec(naked) void subtitleHook() {
    __asm {
        mov [esi + 35h], al
        mov [esi + 34h], al
        pushad
        push esi
        call centreSubtitleBox
        add esp, 4
        popad
        ret
    }
}

bool matches(const uint8_t* at, const uint8_t* expected, size_t n) {
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(at, &info, sizeof info) || info.State != MEM_COMMIT || (info.Protect & PAGE_NOACCESS)) return false;
    return !memcmp(at, expected, n);
}

constexpr uintptr_t kImageBase = 0x400000;

// Writes a five-byte branch and pads the rest of the replaced code.
bool branch(uint8_t* site, size_t size, uint8_t opcode, void (*target)()) {
    DWORD old;
    if (!VirtualProtect(site, size, PAGE_EXECUTE_READWRITE, &old)) return false;
    site[0] = opcode;
    int32_t distance = static_cast<int32_t>(reinterpret_cast<uint8_t*>(target) - (site + 5));
    memcpy(site + 1, &distance, 4);
    memset(site + 5, 0x90, size - 5);
    VirtualProtect(site, size, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, size);
    return true;
}

bool hookEngine(HMODULE engine) {
    auto at = [&](uintptr_t va) { return reinterpret_cast<uint8_t*>(engine) + (va - kImageBase); };
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    static const uint8_t kPlain[] = {0x8B, 0x44, 0x24, 0x04, 0x53, 0x55, 0x8B, 0xE9, 0x56, 0x57, 0x8D, 0x5D, 0x14};
    static const uint8_t kFormatted[] = {0x6A, 0xFF, 0x68, 0x14, 0x69, 0x58, 0x00, 0x64, 0xA1};
    static const uint8_t kWidth[] = {0x83, 0xEC, 0x0C, 0x55, 0x8B, 0x6C, 0x24, 0x14, 0x56, 0x8B, 0xF1};
    static const uint8_t kLayout[] = {0x8A, 0x44, 0x24, 0x12, 0x84, 0xC0, 0x8B, 0x44, 0x24, 0x14, 0x74, 0x0D, 0x8B, 0xD8};
    static const uint8_t kBreak[] = {0x8D, 0x43, 0xFF, 0x4B, 0x89, 0x5C, 0x24, 0x14};
    static const uint8_t kNext[] = {0x8B, 0x5C, 0x24, 0x28, 0x8B, 0x4E, 0x20, 0x8B, 0x11};
    static const uint8_t kGlyph[] = {0xFF, 0x90, 0xCC, 0x00, 0x00, 0x00, 0x8B, 0x46};
    struct { uintptr_t slot, target; } const table[] = {
        {0x58DA88, 0x55AD70}, {0x58DCD8, 0x560410}, {0x58DCC0, 0x55F920}};
    if (!matches(at(0x55AD70), kPlain, sizeof kPlain) || !matches(at(0x560410), kFormatted, sizeof kFormatted) ||
        !matches(at(0x55F920), kWidth, sizeof kWidth) || !matches(at(0x560821), kLayout, sizeof kLayout) ||
        !matches(at(0x56088D), kBreak, sizeof kBreak) || !matches(at(0x560986), kNext, sizeof kNext) ||
        !matches(at(0x55BDEB), kGlyph, sizeof kGlyph) || !matches(at(0x55BE86), kGlyph, sizeof kGlyph))
        return false;
    for (auto& t : table)
        if (!matches(at(t.slot), reinterpret_cast<const uint8_t*>(&t.target), 4)) return false;

    g_plainSetText = reinterpret_cast<TextFn>(at(0x55AD70));
    g_formattedSetText = reinterpret_cast<TextFn>(at(0x560410));
    g_fontWidth = reinterpret_cast<TextFn>(at(0x55F920));
    g_layoutContinue = at(0x56082B);
    g_layoutBreak = at(0x56088D);
    g_layoutNext = at(0x560986);

    if (!branch(at(0x560821), 10, 0xE9, layoutHook) || !branch(at(0x55BDEB), 6, 0xE8, glyphHook) ||
        !branch(at(0x55BE86), 6, 0xE8, glyphHook))
        return false;
    return replacePointer(reinterpret_cast<void**>(at(0x58DA88)), reinterpret_cast<void*>(hookPlainSetText)) &&
           replacePointer(reinterpret_cast<void**>(at(0x58DCD8)), reinterpret_cast<void*>(hookFormattedSetText)) &&
           replacePointer(reinterpret_cast<void**>(at(0x58DCC0)), reinterpret_cast<void*>(hookFontWidth));
}

// Everything drawn flat on the picture ends in one of these calls of the graphics interface:
// device->DrawPrimitiveUP(type, count, vertices, size of a vertex). The engine passes a copy of
// its own; the vertices with screen positions are 14h or 1Ch bytes long.
bool g_drawing;
bool enlargedVertices(DWORD type, UINT count, void* vertices, UINT size);
HRESULT WINAPI drawFlat(void* device, DWORD type, UINT count, void* vertices, UINT size) {
    enlargedVertices(type, count, vertices, size);
    using Draw = HRESULT(WINAPI*)(void*, DWORD, UINT, const void*, UINT);
    return (*reinterpret_cast<Draw* const*>(device))[0x14C / 4](device, type, count, vertices, size);
}

// Some textures of the display come in a larger version. Their command text says "Enlarged 4", and the
// game is told the old size, because it derives the size on the picture and texture positions from it.
// The engine notes the size while it loads a texture and keeps it when it throws the pixels away. So the
// old size is noted there, and nothing has to load a texture to find it out.
// A texture: +26h width, +28h height; its data: command text at +2Ch.
void __cdecl noteSize(uint8_t* texture, unsigned width, unsigned height, const char* data) {
    int factor = 1;
    if (!strncmp(data + 0x2C, "Enlarged ", 9)) factor = data[0x35] - '0';
    if (factor < 1 || factor > 8) factor = 1;
    *reinterpret_cast<uint16_t*>(texture + 0x26) = static_cast<uint16_t>(width / factor);
    *reinterpret_cast<uint16_t*>(texture + 0x28) = static_cast<uint16_t>(height / factor);
}
// Runs in place of the two stores in the loader. ax: width, cx: height, esi: texture.
__declspec(naked) void sizeHook() {
    __asm {
        mov edx, [esp + 14h]
        movzx eax, ax
        movzx ecx, cx
        push edx
        push ecx
        push eax
        push esi
        call noteSize
        add esp, 16
        lea ecx, [esi + 2Ch]
        ret
    }
}

bool hookDrawing(HMODULE engine) {
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    // mov [esi+28h], cx; lea ecx, [esi+2Ch]; mov [esi+26h], ax; and what follows in the loader
    static const uint8_t kSize[] = {0x66, 0x89, 0x4E, 0x28, 0x8D, 0x4E, 0x2C, 0x66, 0x89, 0x46, 0x26, 0xE8};
    static const uint8_t kText[] = {0x83, 0xC0, 0x2C, 0x8D, 0x4C, 0x24, 0x30};  // add eax, 2Ch: the command text
    auto size = reinterpret_cast<uint8_t*>(0x465E41);
    if (!matches(size, kSize, sizeof kSize) || !matches(reinterpret_cast<uint8_t*>(0x465EB9), kText, sizeof kText)) return false;
    constexpr uintptr_t kFirst = 0x41E070, kLast = 0x421960;
    constexpr size_t kCalls = 48;
    auto at = reinterpret_cast<uint8_t*>(kFirst);
    if (!matches(at, at, 0)) return false;
    uint8_t* sites[kCalls];
    size_t n = 0;
    static const uint8_t kOffset[] = {0x4C, 0x01, 0x00, 0x00};
    for (; at < reinterpret_cast<uint8_t*>(kLast); ++at) {
        if (at[0] != 0xFF || (at[1] & 0xF8) != 0x90 || memcmp(at + 2, kOffset, sizeof kOffset)) continue;  // call [reg+14Ch]
        if (n == kCalls) return false;
        sites[n++] = at;
    }
    if (n != kCalls) return false;
    for (uint8_t* site : sites)
        if (!branch(site, 6, 0xE8, reinterpret_cast<void (*)()>(drawFlat))) return false;
    return branch(size, 11, 0xE8, sizeHook);
}

// The engine tells every registered holder of an interface when one goes away. At the end of the game
// CSHELL.DLL is already unloaded, some of its holders are still in the list, and the game crashes.
// Holders whose memory is gone are left out.
bool __cdecl holderExists(void* const* holder) {
    MEMORY_BASIC_INFORMATION info;
    auto readable = [&](const void* at) {
        return VirtualQuery(at, &info, sizeof info) && info.State == MEM_COMMIT && !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD));
    };
    return holder && readable(holder) && readable(*holder);
}
// Runs in place of the call "interface is gone". ecx: list of holders, esi: index.
__declspec(naked) void goneHook() {
    __asm {
        mov ecx, [ecx + esi * 4]
        push ecx
        push ecx
        call holderExists
        add esp, 4
        pop ecx
        test al, al
        je done
        mov edx, [ecx]
        call dword ptr [edx + 4]
    done:
        ret
    }
}
// Runs in place of the call "another interface is there". ecx: holder, eax: interface.
__declspec(naked) void changedHook() {
    __asm {
        push eax
        push ecx
        push ecx
        call holderExists
        add esp, 4
        pop ecx
        test al, al
        pop eax
        je done
        push eax
        mov edx, [ecx]
        call dword ptr [edx + 8]
    done:
        ret
    }
}
bool guardHolders(HMODULE engine) {
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    static const uint8_t kGone[] = {0x8B, 0x0C, 0xB1, 0x85, 0xC9, 0x74, 0x05, 0x8B, 0x11, 0xFF, 0x52, 0x04, 0x4E};
    static const uint8_t kChanged[] = {0x8B, 0x11, 0x50, 0xFF, 0x52, 0x08, 0x4E};
    auto gone = reinterpret_cast<uint8_t*>(0x446E8C);
    uint8_t* const changed[] = {reinterpret_cast<uint8_t*>(0x446E6A), reinterpret_cast<uint8_t*>(0x446EE4)};
    if (!matches(gone, kGone, sizeof kGone)) return false;
    for (uint8_t* site : changed)
        if (!matches(site, kChanged, sizeof kChanged)) return false;
    for (uint8_t* site : changed)
        if (!branch(site, 6, 0xE8, changedHook)) return false;
    return branch(gone, 12, 0xE8, goneHook);
}

// Enemies stutter at more than about 100 pictures a second. The engine has a limit of its own, the
// setting MaxFPS, which is off (0) by default. A value the player has set stays.
//
// That limit does not hold, though: for the time the picture took, the engine divides the milliseconds
// it has been running by the frequency of the performance counter, and waits for the rest of 1/MaxFPS.
// The wait so shrinks while the game runs, and after about 100 seconds at 99 there is none left. The
// wait below takes the engine's place and keeps to the performance counter.
LONGLONG g_frameDue, g_ticksPerSecond;
HANDLE g_frameTimer;

void __cdecl waitForFrame() {
    float limit = *reinterpret_cast<float*>(0x5D4470);
    if (!(limit > 0)) return;
    if (limit > 1000) limit = 1000;
    LARGE_INTEGER now;
    if (!g_ticksPerSecond) {
        QueryPerformanceFrequency(&now);
        g_ticksPerSecond = now.QuadPart;
        timeBeginPeriod(1);
        g_frameTimer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS);
    }
    const LONGLONG frame = static_cast<LONGLONG>(g_ticksPerSecond / static_cast<double>(limit));
    QueryPerformanceCounter(&now);
    if (now.QuadPart - g_frameDue > frame) g_frameDue = now.QuadPart;  // late, or the first picture: no catching up
    // The timer wakes up to this much late; the last stretch is spent spinning.
    const LONGLONG margin = g_ticksPerSecond / (g_frameTimer ? 2000 : 500);
    for (LONGLONG left; (left = g_frameDue - now.QuadPart) > 0; QueryPerformanceCounter(&now)) {
        if (left <= margin) YieldProcessor();
        else if (g_frameTimer) {
            LARGE_INTEGER due;
            due.QuadPart = -((left - margin) * 10000000 / g_ticksPerSecond);
            if (!due.QuadPart || !SetWaitableTimer(g_frameTimer, &due, 0, nullptr, nullptr, FALSE) ||
                WaitForSingleObject(g_frameTimer, 100) != WAIT_OBJECT_0)
                Sleep(1);
        } else Sleep(1);
    }
    g_frameDue += frame;
}

bool limitPictures(HMODULE engine) {
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    static const uint8_t kLimit[] = {0xD9, 0x05, 0x70, 0x44, 0x5D, 0x00, 0xD8, 0x1D, 0xC8, 0x73, 0x58, 0x00};  // fld [5D4470h]; fcomp [0.0]
    auto site = reinterpret_cast<uint8_t*>(0x40DE55);
    if (!matches(site, kLimit, sizeof kLimit)) return false;
    auto limit = reinterpret_cast<float*>(0x5D4470);
    if (*limit == 0) *limit = 99;
    // call waitForFrame, then past the engine's own wait (40DF32)
    return branch(site + 5, 7, 0xE9, reinterpret_cast<void (*)()>(0x40DF32)) && branch(site, 5, 0xE8, waitForFrame);
}

// The engine numbers the bound keys itself: key n reports its changes at offset n * 4. The Steam overlay
// takes these offsets for key codes, so the 23rd key (offset 88, the code of F12) takes a screenshot, and
// F12 itself is not reported at all. That key gets offset 89 (the engine divides by 4 and still finds
// key 22) and F12 gets 88. The overlay sees the changes first, the engine never gets those of F12.
constexpr DWORD kScreenshotKey = 88, kF12 = 0x580C;  // instance 58h, button
struct DataObject { const GUID* type; DWORD offset, kind, flags; };
struct DataFormat { DWORD size, objectSize, flags, dataSize, count; DataObject* objects; };
struct DeviceEvent { DWORD offset, data, time, sequence, extra; };
void* g_keyboard;       // the device with the changed format
bool g_reportsF12;
template <class F> F deviceMethod(void* device, size_t at) { return (*reinterpret_cast<F* const*>(device))[at / 4]; }
HRESULT WINAPI setFormat(void* device, DataFormat* format) {
    static const GUID kKey = {0x55728220, 0xD33C, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    using Set = HRESULT(WINAPI*)(void*, DataFormat*);
    const Set set = deviceMethod<Set>(device, 0x2C);
    if (g_keyboard == device) g_keyboard = nullptr;
    g_reportsF12 = false;
    bool moved = false, bound = false;
    for (DWORD i = 0; i < format->count; ++i) {
        DataObject& object = format->objects[i];
        if (!object.type || *object.type != kKey) continue;
        if ((object.kind & 0xFFFFFF) == kF12) bound = true;
        if (object.offset == kScreenshotKey) {
            ++object.offset;
            moved = true;
        }
    }
    if (!moved) return set(device, format);
    g_keyboard = device;
    if (!bound && format->objectSize == sizeof(DataObject)) {
        std::vector<DataObject> objects(format->objects, format->objects + format->count);
        objects.push_back({&kKey, kScreenshotKey, kF12, 0});
        DataFormat larger = *format;
        larger.count = static_cast<DWORD>(objects.size());
        larger.objects = objects.data();
        if (SUCCEEDED(set(device, &larger))) {
            g_reportsF12 = true;
            return 0;
        }
    }
    return set(device, format);
}
// The state of all keys is read as one number per key; moves the state of that key back into place.
HRESULT WINAPI readState(void* device, DWORD size, uint8_t* state) {
    using Get = HRESULT(WINAPI*)(void*, DWORD, void*);
    HRESULT result = deviceMethod<Get>(device, 0x24)(device, size, state);
    if (SUCCEEDED(result) && device == g_keyboard && size >= kScreenshotKey + 4) {
        const uint8_t key[4] = {state[kScreenshotKey + 1]};
        memcpy(state + kScreenshotKey, key, 4);
    }
    return result;
}
HRESULT WINAPI readEvents(void* device, DWORD size, DeviceEvent* events, DWORD* count, DWORD flags) {
    using Get = HRESULT(WINAPI*)(void*, DWORD, DeviceEvent*, DWORD*, DWORD);
    HRESULT result = deviceMethod<Get>(device, 0x28)(device, size, events, count, flags);
    if (SUCCEEDED(result) && device == g_keyboard && g_reportsF12 && events && size == sizeof(DeviceEvent)) {
        DWORD kept = 0;
        for (DWORD i = 0; i < *count; ++i)
            if (events[i].offset != kScreenshotKey) events[kept++] = events[i];
        *count = kept;
    }
    return result;
}
// Run in place of the call and the test of its result.
__declspec(naked) void formatHook() {
    __asm {
        push [esp + 8]
        push [esp + 8]
        call setFormat
        test eax, eax
        ret 8
    }
}
__declspec(naked) void stateHook() {
    __asm {
        push [esp + 0Ch]
        push [esp + 0Ch]
        push [esp + 0Ch]
        call readState
        test eax, eax
        ret 0Ch
    }
}
__declspec(naked) void eventsHook() {
    __asm {
        push [esp + 14h]
        push [esp + 14h]
        push [esp + 14h]
        push [esp + 14h]
        push [esp + 14h]
        call readEvents
        test eax, eax
        ret 14h
    }
}
bool moveScreenshotKey(HMODULE engine) {
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    static const uint8_t kPlay[] = {0xFF, 0x51, 0x2C, 0x85, 0xC0, 0x74, 0x1E};         // call [ecx+2Ch]; test eax, eax
    static const uint8_t kAssign[] = {0x8B, 0x08, 0xFF, 0x51, 0x2C, 0x55, 0x8B, 0xF8};  // mov ecx, [eax]; call [ecx+2Ch]
    static const uint8_t kState[] = {0xFF, 0x52, 0x24, 0x85, 0xC0, 0x75, 0x79};        // call [edx+24h]; test eax, eax
    static const uint8_t kEvents[] = {0xFF, 0x51, 0x28, 0x85, 0xC0, 0x74, 0x46};       // call [ecx+28h]; test eax, eax
    static const uint8_t kAgain[] = {0xFF, 0x52, 0x28, 0x85, 0xC0, 0x74, 0x09};        // the same after the device was lost
    auto play = reinterpret_cast<uint8_t*>(0x432A4E), assign = reinterpret_cast<uint8_t*>(0x434542), state = reinterpret_cast<uint8_t*>(0x432B65);
    auto events = reinterpret_cast<uint8_t*>(0x432024), again = reinterpret_cast<uint8_t*>(0x432061);
    if (!matches(play, kPlay, sizeof kPlay) || !matches(assign, kAssign, sizeof kAssign) || !matches(state, kState, sizeof kState) ||
        !matches(events, kEvents, sizeof kEvents) || !matches(again, kAgain, sizeof kAgain)) return false;
    return branch(state, 5, 0xE8, stateHook) && branch(events, 5, 0xE8, eventsHook) && branch(again, 5, 0xE8, eventsHook) &&
           branch(play, 5, 0xE8, formatHook) && branch(assign, 5, 0xE8, formatHook);
}

// Corrections to objects of the single-player levels, written by tools/levels.py. The engine reads a level
// object by object; a property is changed after it was read and before the game gets it. The files stay as
// they are, and any other level keeps its properties because something in the comparison differs.
struct LevelFix {
    uint32_t objects, object;     // number of objects in the level, place of this one
    const char *kind, *property;
    uint32_t original;            // FNV-1a of the original value
    const char* text;             // nullptr: a number
    float number;
};
const LevelFix kLevelFixes[] = {
#include "levels.inc"
};
uint32_t digest(const uint8_t* data, size_t size) {
    uint32_t h = 2166136261u;
    while (size--) h = (h ^ *data++) * 16777619u;
    return h;
}
// frame: the stack of the engine's level reader. type: 0 text, 3 number, 6 number as integer.
void __cdecl fixProperty(uint8_t* frame, uint32_t type) {
    const uint32_t objects = *reinterpret_cast<uint32_t*>(frame + 0x4C), object = *reinterpret_cast<uint32_t*>(frame + 0x44);
    for (const LevelFix& fix : kLevelFixes) {
        if (fix.object != object || fix.objects != objects) continue;
        if (strcmp(reinterpret_cast<char*>(frame + 0x2F0), fix.property) || strcmp(reinterpret_cast<char*>(frame + 0x670), fix.kind)) continue;
        uint8_t*& value = *reinterpret_cast<uint8_t**>(frame + 0x28);
        if (fix.text ? type != 0 : type != 3 && type != 6) return;
        if (digest(value, fix.text ? strlen(reinterpret_cast<char*>(value)) : 4) != fix.original) return;
        if (!fix.text) {
            memcpy(value, &fix.number, 4);
            return;
        }
        const uint32_t size = static_cast<uint32_t>(strlen(fix.text)) + 1;
        const uint8_t zero = 0;
        using Resize = void(__thiscall*)(void* array, uint32_t size, const uint8_t* fill);
        reinterpret_cast<Resize>(0x42FFD0)(frame + 0x28, size, &zero);
        memcpy(value, fix.text, size);
        return;
    }
}
__declspec(naked) void propertyHook() {
    __asm {
        pushad
        lea ecx, [esp + 20h]
        push eax
        push ecx
        call fixProperty
        add esp, 8
        popad
        push edx
        mov edx, 46EB1Ch
        mov edx, [edx + eax * 4]
        xchg edx, [esp]
        ret
    }
}
bool fixLevels(HMODULE engine) {
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    static const uint8_t kSelect[] = {0x83, 0xF8, 0x07, 0x0F, 0x87, 0xEE, 0x04, 0x00, 0x00, 0xFF, 0x24, 0x85, 0x1C, 0xEB, 0x46, 0x00};  // cmp eax, 7; ja; jmp [eax*4+46EB1Ch]
    static const uint8_t kResize[] = {0x83, 0xEC, 0x08, 0x53, 0x55, 0x56, 0x8B, 0xF1, 0x8B, 0x4C, 0x24, 0x18};
    auto select = reinterpret_cast<uint8_t*>(0x46E48A);
    if (!matches(select, kSelect, sizeof kSelect) || !matches(reinterpret_cast<uint8_t*>(0x42FFD0), kResize, sizeof kResize)) return false;
    return branch(select + 9, 7, 0xE9, propertyHook);
}

// The game creates its subtitles aligned to the left edge of their text box, so
// short lines sit left of the middle in every language. Asks for centred lines.
bool centreSubtitles(HMODULE shell) {
    auto base = reinterpret_cast<uint8_t*>(shell);
    static const uint8_t kFontSize[] = {0x88, 0x46, 0x35, 0x88, 0x46, 0x34, 0x8B, 0x0D};
    static const uint8_t kCreate[] = {0xDB, 0x46, 0x18, 0x6A, 0x01, 0x8B, 0x0D};  // ..., push alignment, ...
    uint8_t* size = base + 0xF3A83;
    uint8_t* create = base + 0xF3AFC;
    if (!matches(size, kFontSize, sizeof kFontSize) || !matches(create, kCreate, sizeof kCreate)) return false;
    DWORD old;
    if (!VirtualProtect(create, sizeof kCreate, PAGE_EXECUTE_READWRITE, &old)) return false;
    create[4] = 3;  // 1: left, 2: right, 3: centre
    VirtualProtect(create, sizeof kCreate, old, &old);
    return branch(size, 6, 0xE8, subtitleHook);
}

// The messages at the top scale with the width of the picture, but the queue turns their height back
// with the scale of the height. On wide pictures the lines then lie too far apart and the oldest
// ones leave the screen. Makes the queue use the scale of the width as well.
bool alignMessages(HMODULE shell) {
    auto base = reinterpret_cast<uint8_t*>(shell);
    static const uint8_t kLoad[] = {0x8B, 0x48, 0x48, 0x89, 0x4C, 0x24};  // mov ecx, [eax+48h]; mov [esp+..], ecx
    const uintptr_t sites[] = {0x153248, 0x1532B6, 0x153314, 0x153383};
    for (uintptr_t site : sites)
        if (!matches(base + site, kLoad, sizeof kLoad)) return false;
    for (uintptr_t site : sites) {
        DWORD old;
        if (!VirtualProtect(base + site, sizeof kLoad, PAGE_EXECUTE_READWRITE, &old)) return false;
        base[site + 2] = 0x44;
        VirtualProtect(base + site, sizeof kLoad, old, &old);
    }
    FlushInstructionCache(GetCurrentProcess(), base + 0x153000, 0x400);
    return true;
}

// The prompts at the left edge (help file, upgrade, task update, subroutine) have a fixed size in
// pixels, made for a picture of 1280 by 720. Their size grows with the picture from there on.
uint8_t* const* g_interface;  // scale of the picture against 640 by 480: +44h, +48h
void __cdecl scalePrompts(uint8_t* prompts) {
    const uint8_t* screen = *g_interface;
    if (!screen) return;
    const float wide = *reinterpret_cast<const float*>(screen + 0x44) / 2, tall = *reinterpret_cast<const float*>(screen + 0x48) / 1.5f;
    const float scale = wide < tall ? wide : tall;
    if (!(scale > 1)) return;
    for (int field : {0x3FC, 0x400}) {
        int& size = *reinterpret_cast<int*>(prompts + field);
        size = static_cast<int>(size * scale + 0.5f);
    }
}
// Runs in place of the store of the height, right after the width.
__declspec(naked) void promptHook() {
    __asm {
        mov [esi + 400h], edx
        pushad
        push esi
        call scalePrompts
        add esp, 4
        popad
        ret
    }
}
bool enlargePrompts(HMODULE shell) {
    auto base = reinterpret_cast<uint8_t*>(shell);
    static const uint8_t kWidth[] = {0x89, 0x8E, 0xFC, 0x03, 0x00, 0x00, 0x8B, 0x50, 0x04, 0x8D, 0x44, 0x24, 0x14,
                                     0x89, 0x96, 0x00, 0x04, 0x00, 0x00};
    static const uint8_t kScreen[] = {0x8B, 0x48, 0x44, 0x8B, 0x50, 0x48};
    if (!matches(base + 0x33A3F, kWidth, sizeof kWidth) || !matches(base + 0x33A1D, kScreen, sizeof kScreen)) return false;
    uint8_t* object;
    memcpy(&object, base + 0x33A16, sizeof object);  // operand of the load in front of it
    if (base[0x33A15] != 0xA1 || object != base + 0x271774) return false;
    g_interface = reinterpret_cast<uint8_t* const*>(object);
    return branch(base + 0x33A4C, 6, 0xE8, promptHook);
}

// Many parts of the display on top of the 3D picture (health and energy, weapons, permissions, the
// numbered choices and others) have a fixed size in pixels as well, some mix it with scaled parts.
// While such a part works, it sees a picture of about 1280 by 720 of the same shape, and
// everything it draws is enlarged to the real picture on the way to the graphics card.
// Every thread has its own state: the loading screen is drawn by another thread.
thread_local struct Enlarged {
    int depth;
    bool active;
    float x, y;           // real pixels per pixel the part sees
    uint8_t* screen;
    uint8_t real[16];     // +44h: scale against 640 by 480, +4Ch: size in pixels
    void* back[64];
} g_enlarged;

float pictureScale(const uint8_t* screen) {
    const int width = *reinterpret_cast<const int*>(screen + 0x4C), height = *reinterpret_cast<const int*>(screen + 0x50);
    return std::max(1.0f, std::min(width / 1280.0f, height / 720.0f));
}

void beginEnlarged() {
    uint8_t* screen = g_interface ? *g_interface : nullptr;
    if (!screen) return;
    const int width = *reinterpret_cast<const int*>(screen + 0x4C), height = *reinterpret_cast<const int*>(screen + 0x50);
    const float scale = pictureScale(screen);
    if (scale == 1) return;
    const int seen[2] = {static_cast<int>(width / scale + 0.5f), static_cast<int>(height / scale + 0.5f)};
    const float against[2] = {seen[0] / 640.0f, seen[1] / 480.0f};
    memcpy(g_enlarged.real, screen + 0x44, sizeof g_enlarged.real);
    memcpy(screen + 0x44, against, sizeof against);
    memcpy(screen + 0x4C, seen, sizeof seen);
    g_enlarged.x = static_cast<float>(width) / seen[0];
    g_enlarged.y = static_cast<float>(height) / seen[1];
    g_enlarged.screen = screen;
    g_enlarged.active = true;
}

bool enlargedVertices(DWORD type, UINT count, void* vertices, UINT size) {
    if (!g_enlarged.active || (size != 0x14 && size != 0x1C)) return false;
    enum { Points = 1, Lines, LineStrip, Triangles, TriangleStrip, TriangleFan };
    const UINT n = type == Points ? count : type == Lines ? count * 2 : type == LineStrip ? count + 1 :
                   type == Triangles ? count * 3 : type == TriangleStrip || type == TriangleFan ? count + 2 : 0;
    auto at = static_cast<uint8_t*>(vertices);
    for (UINT i = 0; i < n; ++i, at += size) {
        auto position = reinterpret_cast<float*>(at);
        position[0] *= g_enlarged.x;
        position[1] *= g_enlarged.y;
    }
    return n != 0;
}

// The methods take different arguments and clear them from the stack themselves. So the return
// address is kept here and the method returns to leaveEnlarged instead.
void __cdecl enterEnlarged(void* back) {
    if (g_enlarged.depth == _countof(g_enlarged.back)) __fastfail(FAST_FAIL_FATAL_APP_EXIT);
    if (!g_enlarged.depth) beginEnlarged();
    g_enlarged.back[g_enlarged.depth++] = back;
}
void* __cdecl endEnlarged() {
    void* back = g_enlarged.back[--g_enlarged.depth];
    if (!g_enlarged.depth && g_enlarged.active) {
        memcpy(g_enlarged.screen + 0x44, g_enlarged.real, sizeof g_enlarged.real);
        g_enlarged.active = false;
    }
    return back;
}
__declspec(naked) void leaveEnlarged() {
    __asm {
        push eax                         // room for the return address
        pushad
        call endEnlarged
        mov [esp + 20h], eax
        popad
        ret
    }
}
// eax: the method, ecx: its object.
__declspec(naked) void callEnlarged() {
    __asm {
        push ecx
        push eax
        push dword ptr [esp + 8]
        call enterEnlarged
        add esp, 4
        pop eax
        pop ecx
        mov dword ptr [esp], offset leaveEnlarged
        jmp eax
    }
}

// Small pieces of code: mov eax, method; jmp callEnlarged.
class Entries {
public:
    void* add(void* method) {
        if (!next_) {
            next_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
            end_ = next_ + kSize;
        }
        if (!next_ || next_ + 16 > end_) return nullptr;
        uint8_t* entry = next_;
        next_ += 16;
        entry[0] = 0xB8;
        memcpy(entry + 1, &method, 4);
        entry[5] = 0xE9;
        const int32_t distance = static_cast<int32_t>(reinterpret_cast<uint8_t*>(callEnlarged) - (entry + 10));
        memcpy(entry + 6, &distance, 4);
        return entry;
    }
private:
    static constexpr size_t kSize = 0x1000;
    uint8_t *next_ = nullptr, *end_ = nullptr;
};

// The arrows for the turns in the light cycle races belong to the interface: +28B8Ch, +28B90h.
uint8_t* g_turnArrows;
void* g_turnArrowsMethod;
void* g_spriteMethod;
void* g_spriteEnlarged;
__declspec(naked) void turnArrowsHook() {
    __asm {
        mov g_turnArrows, ecx
        jmp dword ptr [g_turnArrowsMethod]
    }
}
__declspec(naked) void spriteHook() {
    __asm {
        mov eax, g_turnArrows
        test eax, eax
        jz plain
        cmp ecx, [eax + 28B8Ch]
        je arrow
        cmp ecx, [eax + 28B90h]
        je arrow
    plain:
        jmp dword ptr [g_spriteMethod]
    arrow:
        jmp dword ptr [g_spriteEnlarged]
    }
}

// The crosshair has the right size, except for the turning mark on a locked target.
float g_markSize = 32;
void* g_crosshairMethod;
void __cdecl sizeMark() {
    if (const uint8_t* screen = *g_interface) g_markSize = 32 * pictureScale(screen);
}
__declspec(naked) void crosshairHook() {
    __asm {
        push ecx
        call sizeMark
        pop ecx
        jmp dword ptr [g_crosshairMethod]
    }
}
// Lets a six-byte calculation with "dword ptr [address]" use another number.
bool usesNumber(uint8_t* site, const float* number) {
    DWORD old;
    if (!VirtualProtect(site, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(site + 2, &number, 4);
    VirtualProtect(site, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 6);
    return true;
}

bool enlargeMark(uint8_t* base) {
    const uintptr_t sites[] = {0x25AFF, 0x25B09};
    uint8_t expected[6] = {0xD8, 0x0D};  // fmul dword ptr [32.0]
    const uint8_t* size = base + 0x1EAD00;
    memcpy(expected + 2, &size, 4);
    for (uintptr_t site : sites)
        if (!matches(base + site, expected, sizeof expected)) return false;
    for (uintptr_t site : sites)
        if (!usesNumber(base + site, &g_markSize)) return false;
    return true;
}

// The title of the objectives panel stands three units above the middle of its bar, which suits a line of
// Latin letters with their descenders. Chinese characters fill their line and touched the lower edge of the bar.
const float g_titleLift = 6;
bool raiseTitle(uint8_t* base) {
    uint8_t* site = base + 0x362D1;
    const uint8_t* lift = base + 0x1EAB80;
    uint8_t expected[6] = {0xD8, 0x25};  // fsub dword ptr [3.0]
    memcpy(expected + 2, &lift, 4);
    return matches(site, expected, sizeof expected) && usesNumber(site, &g_titleLift);
}

// The line on both sides of the word for tasks: its middle moves from one unit below the middle of the
// text line to one unit above it, where the middle of Chinese characters is.
const float g_lineLift = 3;
bool raiseLine(uint8_t* base) {
    uint8_t* site = base + 0x360D8;
    const uint8_t* lift = base + 0x1E938C;
    uint8_t expected[6] = {0xD8, 0x25};  // fsub dword ptr [1.0]
    memcpy(expected + 2, &lift, 4);
    return matches(site, expected, sizeof expected) && usesNumber(site, &g_lineLift);
}

// Points a five-byte call to another function.
bool redirect(uint8_t* site, void* target) {
    return branch(site, 5, 0xE8, reinterpret_cast<void (*)()>(target));
}

bool callsTo(const uint8_t* site, const uint8_t* target) {
    static const uint8_t kCall[] = {0xE8};
    if (!matches(site, kCall, 1)) return false;
    int32_t distance;
    memcpy(&distance, site + 1, 4);
    return site + 5 + distance == target;
}

bool enlargeElements(HMODULE shell) {
    if (!g_interface) return false;
    auto base = reinterpret_cast<uint8_t*>(shell);
    // Method tables of the parts, with two of their entries: draw (4) and update (5).
    struct { uint32_t table, draw, update; } const parts[] = {
        {0x1EAC1C, 0x0230B0, 0x023160},  // armour
        {0x1EAE6C, 0x02B690, 0x02B740},  // energy transfer
        {0x1EAEB4, 0x02C010, 0x02C580},  // health and energy
        {0x1EB064, 0x0320E0, 0x0323B0},  // match statistics
        {0x1EB09C, 0x032E00, 0x032F70},  // permissions
        {0x1EB10C, 0x033D40, 0x033E90},  // running procedures
        {0x1EB180, 0x0354A0, 0x035890},  // progress and objectives
        {0x1EB2EC, 0x041270, 0x133CB0},  // numbered choices
        {0x1EB364, 0x042210, 0x0425C0},  // weapon
        {0x1EACCC, 0x024450, 0x024A10},  // weapon selection
        {0x1EB26C, 0x03D600, 0x03D990},  // utility subroutines
        {0x1EAF7C, 0x02F750, 0x02F890},  // light cycle: lives
        {0x1EAFF4, 0x030BC0, 0x030C70},  // light cycle: riders
        {0x1EAF3C, 0x02EA90, 0x02EBA0},  // light cycle: circuit
        {0x1EB02C, 0x031A50, 0x031AA0},  // light cycle: speed
        {0x1EADD4, 0x028340, 0x028970},  // disc arena: matches
        {0x1EAE14, 0x029EA0, 0x02A050},  // disc arena: scores
        {0x1EAD94, 0x026A70, 0x026B60},  // deathmatch scores
        {0x1EB2A4, 0x03DD00, 0x03DE10},  // team scores
        {0x1EB1C0, 0x037680, 0x037A80},  // scores
        {0x1EF2C8, 0x159AE0, 0x159B20},  // chat line
    };
    // Calls that reach such parts, the panel with details of a subroutine and the arrows directly.
    struct { uint32_t site, target; } const calls[] = {
        {0x0A6AEA, 0x040920}, {0x0BED40, 0x133E90},                        // show numbered choices
        {0x0851D7, 0x01DD60}, {0x0A5FE9, 0x01DD60}, {0x085F8F, 0x01E780},  // subroutine details
        {0x0A841D, 0x01E780}, {0x086009, 0x01F7C0}, {0x0A863B, 0x01F7C0},
        {0x0131CE, 0x0A7810}, {0x0131E2, 0x0A7810}, {0x158EB2, 0x1587F0},  // arrows: place, draw
        {0x025624, 0x0259E0},                                              // crosshair
    };
    auto slot = [&](uint32_t table, int i) { return reinterpret_cast<uint8_t**>(base + table) + i; };
    for (auto& p : parts)
        if (!matches(base + p.table, base + p.table, 0) || *slot(p.table, 4) != base + p.draw || *slot(p.table, 5) != base + p.update) return false;
    for (auto& c : calls)
        if (!callsTo(base + c.site, base + c.target)) return false;

    if (!enlargeMark(base) || !raiseTitle(base) || !raiseLine(base)) return false;
    Entries entries;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const IMAGE_SECTION_HEADER* text = IMAGE_FIRST_SECTION(nt);
    const uint8_t *first = base + text->VirtualAddress, *last = first + text->Misc.VirtualSize;
    for (auto& p : parts)
        for (int i = 1; i <= 14; ++i) {
            uint8_t* method = *slot(p.table, i);
            if (method < first || method >= last) break;  // the table ends here
            if (i >= 7 && i <= 12) continue;              // these only return values
            void* entry = entries.add(method);
            if (!entry || !replacePointer(reinterpret_cast<void**>(slot(p.table, i)), entry)) return false;
        }
    for (auto& c : calls) {
        void* target = base + c.target;
        if (c.target == 0x0259E0) {
            g_crosshairMethod = target;
            if (!redirect(base + c.site, reinterpret_cast<void*>(crosshairHook))) return false;
            continue;
        }
        if (c.target == 0x0A7810) {
            g_turnArrowsMethod = target;
            target = reinterpret_cast<void*>(turnArrowsHook);
        }
        void* entry = entries.add(target);
        if (!entry) return false;
        if (c.target == 0x1587F0) {
            g_spriteMethod = target;
            g_spriteEnlarged = entry;
            entry = reinterpret_cast<void*>(spriteHook);
        }
        if (!redirect(base + c.site, entry)) return false;
    }
    return true;
}

// The upgrade screen is a 3D scene. Its size follows the picture height, but the areas that react to
// the mouse follow the width, so on a wide picture they are up to a third too large. The areas are
// brought to the scene here. The view angles give the size of one layout unit on the screen.
namespace upgrade {
uint8_t* g_shell;

struct View { float middleX, middleY, x, y, wide; };  // x, y: pixels per unit; wide: x against the width
View view() {
    const uint8_t* screen = *g_interface;
    const float width = static_cast<float>(*reinterpret_cast<const int*>(screen + 0x4C));
    const float height = static_cast<float>(*reinterpret_cast<const int*>(screen + 0x50));
    auto read = reinterpret_cast<float(__thiscall*)(void*, float)>(g_shell + 0x0C5EF0);
    auto focal = [&](uint32_t variable, float usual, float size) {
        float angle = read(g_shell + variable, usual);
        if (!(angle > 10 && angle < 170)) angle = usual;
        return size / 2 / tanf(angle * 3.14159265f / 360) / 320;
    };
    View v = {width / 2, height / 2, focal(0x271B50, 90, width), focal(0x271B44, 75, height), 1};
    if (width > 0) v.wide = v.x / (width / 640);
    return v;
}

template <class T> T& at(void* object, uint32_t offset) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(object) + offset); }

// Rings of 24 cells: centre +3Ch, radii +4Ch and +50h, radii in units +6Ch and +70h.
int __fastcall placeRing(void* ring, void*, int x, int y, float inner, float outer, int cells) {
    const float wide = view().wide;
    int r = reinterpret_cast<int(__thiscall*)(void*, int, int, float, float, int)>(g_shell + 0x01BE0)(ring, x, y, inner * wide, outer * wide, cells);
    at<float>(ring, 0x6C) = inner;
    at<float>(ring, 0x70) = outer;
    return r;
}
void __fastcall replaceRing(void* ring) {
    const float wide = view().wide, inner = at<float>(ring, 0x6C), outer = at<float>(ring, 0x70);
    at<float>(ring, 0x6C) = inner * wide;
    at<float>(ring, 0x70) = outer * wide;
    reinterpret_cast<void(__thiscall*)(void*)>(g_shell + 0x01CD0)(ring);
    at<float>(ring, 0x6C) = inner;
    at<float>(ring, 0x70) = outer;
}
// The rings in the scene reach further out than the areas do: 166 to 177 units, 226 to 238 units.
int __fastcall hitRing(void* ring, void*, int x, int y) {
    const View v = view();
    const float inner = at<float>(ring, 0x4C), outer = at<float>(ring, 0x50), units = at<float>(ring, 0x70);
    at<float>(ring, 0x4C) = at<float>(ring, 0x6C) * v.x;
    at<float>(ring, 0x50) = (units == 166 ? 177 : units == 226 ? 238 : units) * v.x;
    const int middle = at<int>(ring, 0x40);
    y = middle + static_cast<int>(lroundf((y - middle) * v.x / v.y));
    int r = reinterpret_cast<int(__thiscall*)(void*, int, int)>(g_shell + 0x02470)(ring, x, y);
    at<float>(ring, 0x4C) = inner;
    at<float>(ring, 0x50) = outer;
    return r;
}
// The name of a ring, written along its curve.
void __cdecl drawName(void* text, int x, int y, float radius, float angle, int upright, int side) {
    reinterpret_cast<void(__cdecl*)(void*, int, int, float, float, int, int)>(g_shell + 0x51D10)(text, x, y, radius * view().wide, angle, upright, side);
}
// Marks on both sides of the ratings: centre +8, rows +10h to +14h, radii +18h and +1Ch.
void __fastcall placeMarks(void* marks) {
    reinterpret_cast<void(__thiscall*)(void*)>(g_shell + 0x52E60)(marks);
    const View v = view();
    at<int>(marks, 0x08) = static_cast<int>(v.middleX);
    at<int>(marks, 0x0C) = static_cast<int>(v.middleY);
    at<int>(marks, 0x10) = static_cast<int>(v.middleY - 58 * v.y);
    at<int>(marks, 0x14) = static_cast<int>(v.middleY + 60 * v.y);
    at<float>(marks, 0x18) = 107 * v.x;
    at<float>(marks, 0x1C) = 119 * v.x;
}
// The three round buttons: data +4, centre +10h, half size +18h. In the scene they are a little
// larger and further out than their data say.
void fitButton(void* button) {
    uint8_t* data = at<uint8_t*>(button, 4);
    if (!data || !at<int>(button, 0x18)) return;
    const View v = view();
    constexpr float kScene = 1.045f;
    at<int>(button, 0x10) = static_cast<int>(lroundf(v.middleX + (at<int>(data, 0x48) - 320) * v.x * kScene));
    at<int>(button, 0x14) = static_cast<int>(lroundf(v.middleY + (at<int>(data, 0x4C) - 240) * v.y * kScene));
    at<int>(button, 0x18) = static_cast<int>(lroundf(at<int>(data, 0x50) * v.x * kScene));
}
int __fastcall makeButton(void* button, void*, void* data) {
    int r = reinterpret_cast<int(__thiscall*)(void*, void*)>(g_shell + 0x521A0)(button, data);
    fitButton(button);
    return r;
}
void __fastcall placeButton(void* button) {
    reinterpret_cast<void(__thiscall*)(void*)>(g_shell + 0x52480)(button);
    fitButton(button);
}
// The optimizer in the middle: rectangle +0Ch to +18h.
void __fastcall placeOptimizer(void* optimizer) {
    reinterpret_cast<void(__thiscall*)(void*)>(g_shell + 0x518A0)(optimizer);
    if (!at<uint8_t>(optimizer, 0)) return;
    const View v = view();
    for (uint32_t side : {0x0Cu, 0x14u})
        at<int>(optimizer, side) = static_cast<int>(lroundf(v.middleX + (at<int>(optimizer, side) - v.middleX) * v.wide));
}

// The panel with two subroutines to choose from is enlarged, so it knows other coordinates.
int __fastcall overPanel(void* panel, void*, int x, int y) {
    const float scale = pictureScale(*g_interface);
    return reinterpret_cast<int(__thiscall*)(void*, int, int)>(g_shell + 0x1F9E0)(panel, static_cast<int>(x / scale), static_cast<int>(y / scale));
}
int __fastcall clickPanel(void* panel, void*, int x, int y) {
    const float scale = pictureScale(*g_interface);
    return reinterpret_cast<int(__thiscall*)(void*, int, int)>(g_shell + 0x1FA70)(panel, static_cast<int>(x / scale), static_cast<int>(y / scale));
}

// The names of the ratings stand between two bars. Chinese characters are as high as the whole line,
// so they are a little smaller and start higher than the English names.
const float g_nameSize = 14;
int __cdecl nameLift() { return static_cast<int>(*reinterpret_cast<const int*>(*g_interface + 0x50) / 192.0f + 0.5f); }
__declspec(naked) void nameBottom() {  // mov eax, [esi+48Ch]
    __asm {
        push ecx
        push edx
        call nameLift
        pop edx
        pop ecx
        neg eax
        add eax, [esi + 48Ch]
        ret
    }
}

bool fit(HMODULE shell) {
    g_shell = reinterpret_cast<uint8_t*>(shell);
    struct { uint32_t site, target; void* own; } const calls[] = {
        {0x0849BC, 0x01BE0, reinterpret_cast<void*>(placeRing)}, {0x09A050, 0x01BE0, reinterpret_cast<void*>(placeRing)},
        {0x0889EB, 0x01CD0, reinterpret_cast<void*>(replaceRing)}, {0x00224E, 0x02470, reinterpret_cast<void*>(hitRing)},
        {0x09A24D, 0x51D10, reinterpret_cast<void*>(drawName)},
        {0x052E18, 0x52E60, reinterpret_cast<void*>(placeMarks)}, {0x088A34, 0x52E60, reinterpret_cast<void*>(placeMarks)},
        {0x087071, 0x521A0, reinterpret_cast<void*>(makeButton)}, {0x088A4D, 0x52480, reinterpret_cast<void*>(placeButton)},
        {0x051891, 0x518A0, reinterpret_cast<void*>(placeOptimizer)}, {0x088A67, 0x518A0, reinterpret_cast<void*>(placeOptimizer)},
        {0x086646, 0x1F9E0, reinterpret_cast<void*>(overPanel)}, {0x0A8536, 0x1F9E0, reinterpret_cast<void*>(overPanel)},
        {0x087ED7, 0x1FA70, reinterpret_cast<void*>(clickPanel)}, {0x0A8567, 0x1FA70, reinterpret_cast<void*>(clickPanel)},
    };
    static const uint8_t kJump[] = {0xE9}, kBottom[] = {0x8B, 0x86, 0x8C, 0x04, 0x00, 0x00};
    for (auto& c : calls)
        if (!callsTo(g_shell + c.site, g_shell + c.target)) return false;
    // The three name rings are placed again by a jump instead of a call.
    int32_t distance;
    if (!matches(g_shell + 0x9A273, kJump, 1)) return false;
    memcpy(&distance, g_shell + 0x9A274, 4);
    if (g_shell + 0x9A278 + distance != g_shell + 0x01CD0) return false;
    struct { uint32_t site, size; } const sizes[] = {{0x53D43, 0x1EAB5C}, {0x53AA3, 0x1EAB58}};
    for (auto& t : sizes) {
        uint8_t expected[6] = {0xD8, 0x0D};  // fmul dword ptr [size]
        const uint8_t* size = g_shell + t.size;
        memcpy(expected + 2, &size, 4);
        if (!matches(g_shell + t.site, expected, sizeof expected)) return false;
    }
    for (uint32_t site : {0x53E0Fu, 0x53AD5u})
        if (!matches(g_shell + site, kBottom, sizeof kBottom)) return false;

    for (auto& c : calls)
        if (!redirect(g_shell + c.site, c.own)) return false;
    if (!branch(g_shell + 0x9A273, 5, 0xE9, reinterpret_cast<void (*)()>(replaceRing))) return false;
    for (auto& t : sizes)
        if (!usesNumber(g_shell + t.site, &g_nameSize)) return false;
    for (uint32_t site : {0x53E0Fu, 0x53AD5u})
        if (!branch(g_shell + site, 6, 0xE8, nameBottom)) return false;
    return true;
}
}  // namespace upgrade

// While a level loads, a second thread redraws the loading screen ten times a second. The engine is not
// made for two threads that draw: it counts "start drawing" and "end drawing" in plain variables
// (5D5E7Ch, 5D5E80h), and "end drawing" repeats a call until one of them is zero. When both threads change
// a count at the same moment it never gets there, and the thread circles for ever. The enlarged display
// above also changes the size of the picture the game sees while one of its parts draws.
// So the two threads take turns: one frame of the loading screen, or one of the game, never both.
// The game's thread waits for its turn (a frame of the loading screen is short), the loading screen leaves
// a frame out instead. Neither can wait for ever: the game's thread goes on without its turn after half a
// second, which is what the game did before.
CRITICAL_SECTION g_frameLock;
thread_local bool t_loadingScreen;  // this thread is the one of the loading screen
thread_local bool t_frame;          // this thread holds g_frameLock for its frame
thread_local bool t_withoutTurn;    // it waited in vain and draws this frame without
thread_local int t_flipping;
using Start3DFn = int(__cdecl*)();
using End3DFn = int(__cdecl*)(unsigned);
Start3DFn g_start3D;
End3DFn g_end3D, g_flipScreen;
const long* const g_in3D = reinterpret_cast<const long*>(0x5D5E7C);

void takeFrame() {
    if (t_loadingScreen || t_frame || t_withoutTurn) return;
    const DWORD start = GetTickCount();
    while (!(t_frame = TryEnterCriticalSection(&g_frameLock) != 0)) {
        if (GetTickCount() - start >= 500) {
            t_withoutTurn = true;
            return;
        }
        Sleep(1);
    }
}
void leaveFrame() {
    t_withoutTurn = false;
    if (!t_frame) return;
    t_frame = false;
    LeaveCriticalSection(&g_frameLock);
}
int __cdecl hookStart3D() {
    takeFrame();
    const int result = g_start3D();
    if (!*g_in3D) leaveFrame();  // not started
    return result;
}
int __cdecl hookEnd3D(unsigned flags) {
    const int result = g_end3D(flags);
    if (!t_flipping && !*g_in3D) leaveFrame();
    return result;
}
int __cdecl hookFlipScreen(unsigned flags) {
    takeFrame();
    ++t_flipping;
    const int result = g_flipScreen(flags);
    --t_flipping;
    leaveFrame();
    return result;
}

// Start3D, End3D and FlipScreen all begin with the five bytes of "mov eax, [5D5E74h]".
bool takeTurnsInEngine(HMODULE engine) {
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    static const uint8_t kStart[] = {0xA1, 0x74, 0x5E, 0x5D, 0x00, 0x85, 0xC0, 0x75};
    struct { uintptr_t at; void* hook; void** original; } const hooks[] = {
        {0x494760, hookStart3D, reinterpret_cast<void**>(&g_start3D)},
        {0x494D90, hookEnd3D, reinterpret_cast<void**>(&g_end3D)},
        {0x494580, hookFlipScreen, reinterpret_cast<void**>(&g_flipScreen)}};
    for (auto& h : hooks)
        if (!matches(reinterpret_cast<uint8_t*>(h.at), kStart, sizeof kStart)) return false;
    auto code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    if (!code) return false;
    for (auto& h : hooks) {  // the first instruction, then on with the second
        auto site = reinterpret_cast<uint8_t*>(h.at);
        memcpy(code, site, 5);
        code[5] = 0xE9;
        const int32_t distance = static_cast<int32_t>(site + 5 - (code + 10));
        memcpy(code + 6, &distance, 4);
        *h.original = code;
        code += 16;
    }
    FlushInstructionCache(GetCurrentProcess(), code - 48, 48);
    for (auto& h : hooks)
        if (!branch(reinterpret_cast<uint8_t*>(h.at), 5, 0xE9, reinterpret_cast<void (*)()>(h.hook))) return false;
    return true;
}

// The loading screen's thread: one frame (+157750h), then 100 ms of sleep, until it is told to end.
using UpdateFn = int(__fastcall*)(void*);
UpdateFn g_updateLoadingScreen;
int __fastcall loadingFrame(void* screen) {
    t_loadingScreen = true;
    if (!TryEnterCriticalSection(&g_frameLock)) return 0;
    const int result = g_updateLoadingScreen(screen);
    LeaveCriticalSection(&g_frameLock);
    return result;
}
bool takeTurns(HMODULE shell) {
    if (!g_start3D) return false;
    auto base = reinterpret_cast<uint8_t*>(shell);
    uint8_t* call = base + 0x157723;
    if (callsTo(call, reinterpret_cast<const uint8_t*>(loadingFrame))) return true;
    static const uint8_t kLoop[] = {0x8B, 0xCE, 0xE8, 0x28, 0x00, 0x00, 0x00, 0x6A, 0x64, 0xFF, 0xD3};  // mov ecx, esi; call +157750h; push 100; call ebx
    static const uint8_t kUpdate[] = {0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x30, 0x83, 0xF8, 0x03};             // push esi; mov esi, ecx; mov eax, [esi+30h]; cmp eax, 3
    if (!matches(call - 2, kLoop, sizeof kLoop) || !matches(base + 0x157750, kUpdate, sizeof kUpdate)) return false;
    g_updateLoadingScreen = reinterpret_cast<UpdateFn>(base + 0x157750);
    return redirect(call, loadingFrame);
}

// The music. Windows reads the sound of the piece that plays from a thread of its own, through objects
// of the engine (a file in the game's archives, 14h bytes: +8 the file, +0Ch the count of users, +10h
// what opened it). When a level ends, the engine closes the music and with it everything that opened
// files: all of these objects are closed and freed at once, whoever still uses them. Windows does still
// use them for a moment, from its thread, and then works with freed memory: the game ends or hangs, now
// and then, on the way into the next level.
// Here the memory of a closed object stays for a long while: it has no file, so reading gets "failed" as
// the engine answers it, and its count of users never gets to zero again. Reading and moving in a file
// wait for the closing and the other way round.
CRITICAL_SECTION g_streamLock;
struct StreamLock {
    StreamLock() { EnterCriticalSection(&g_streamLock); }
    ~StreamLock() { LeaveCriticalSection(&g_streamLock); }
};
using StreamReadFn = HRESULT(WINAPI*)(void*, void*, ULONG, ULONG*);
using StreamSeekFn = HRESULT(WINAPI*)(void*, LARGE_INTEGER, DWORD, ULARGE_INTEGER*);
HRESULT WINAPI streamRead(void* stream, void* to, ULONG size, ULONG* read) {
    StreamLock lock;
    return reinterpret_cast<StreamReadFn>(0x4413E0)(stream, to, size, read);
}
HRESULT WINAPI streamSeek(void* stream, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* position) {
    StreamLock lock;
    return reinterpret_cast<StreamSeekFn>(0x441480)(stream, move, origin, position);
}
// The three ways the engine closes such an object without asking its users.
void __fastcall streamEnd(void* stream) {
    StreamLock lock;
    reinterpret_cast<void(__fastcall*)(void*)>(0x440EC0)(stream);
}
int __fastcall streamClose(void* stream) {
    StreamLock lock;
    return reinterpret_cast<int(__fastcall*)(void*)>(0x4411C0)(stream);
}
void* __fastcall streamDelete(void* stream, void*, int flags) {
    StreamLock lock;
    return reinterpret_cast<void*(__fastcall*)(void*, void*, int)>(0x441030)(stream, nullptr, flags);
}
// In place of the engine's "free" for such an object. The memory goes back when 4096 more have been
// closed, several levels later.
void __cdecl keepStream(uint8_t* stream) {
    static uint8_t* kept[4096];
    static size_t next;
    StreamLock lock;
    *reinterpret_cast<void**>(stream + 8) = nullptr;
    *reinterpret_cast<long*>(stream + 0xC) = 0x40000000;
    *reinterpret_cast<void**>(stream + 0x10) = nullptr;
    uint8_t* old = kept[next];
    kept[next] = stream;
    next = (next + 1) % _countof(kept);
    if (old) reinterpret_cast<void(__cdecl*)(void*)>(0x424750)(old);
}
bool keepStreams(HMODULE engine) {
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    auto at = [](uintptr_t va) { return reinterpret_cast<uint8_t*>(va); };
    const uintptr_t read = 0x4413E0, seek = 0x441480;
    // free(object): after the last user, in the destructor, with all of a list (twice), after the destructor (three times)
    const uintptr_t frees[] = {0x4413C8, 0x441195, 0x440E9A, 0x441749, 0x441C68, 0x441EA5, 0x441FD3};
    struct { uintptr_t site, target; void* hook; } const calls[] = {
        {0x441C62, 0x440EC0, streamEnd}, {0x441E9F, 0x440EC0, streamEnd}, {0x441FCD, 0x440EC0, streamEnd},
        {0x44172B, 0x4411C0, streamClose}, {0x440FE9, 0x441030, streamDelete}};
    if (!matches(at(0x588384), reinterpret_cast<const uint8_t*>(&read), 4) ||
        !matches(at(0x58838C), reinterpret_cast<const uint8_t*>(&seek), 4))
        return false;
    for (uintptr_t site : frees)
        if (!callsTo(at(site), at(0x424750))) return false;
    for (auto& c : calls)
        if (!callsTo(at(c.site), at(c.target))) return false;
    for (uintptr_t site : frees)
        if (!redirect(at(site), keepStream)) return false;
    for (auto& c : calls)
        if (!redirect(at(c.site), c.hook)) return false;
    return replacePointer(reinterpret_cast<void**>(at(0x588384)), reinterpret_cast<void*>(streamRead)) &&
           replacePointer(reinterpret_cast<void**>(at(0x58838C)), reinterpret_cast<void*>(streamSeek));
}

// The display options only list resolutions of 4:3. With any other one the list starts at 640 by 480,
// and leaving the screen switches to that. Lists every resolution from 640 by 480 on.
bool listResolutions(HMODULE shell) {
    auto site = reinterpret_cast<uint8_t*>(shell) + 0x5BEC5;
    static const uint8_t kOnly43[] = {0x0F, 0x85, 0x49, 0x02, 0x00, 0x00, 0x8A, 0x03};  // jne: next resolution
    if (!matches(site, kOnly43, sizeof kOnly43)) return false;
    DWORD old;
    if (!VirtualProtect(site, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
    memset(site, 0x90, 6);
    VirtualProtect(site, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 6);
    return true;
}

// The input line, for example for the name of a saved game: text object +54h, longest text +58h, cursor +5Ah.
// The game puts one character per byte into the text, and takes the low byte of each character when it reads
// the text back. The text object joins two bytes into one character, so only the second half of every Chinese
// character came back, and the cursor stood behind the end of the text. The characters stay joined while the
// player edits; they go in whole and come out as two bytes.
namespace entry {
using InsertFn = void(__fastcall*)(void*, void*, unsigned);
InsertFn g_insert;
uint8_t* g_edit;      // a first half was typed here
unsigned g_firstHalf;  // 0: none

const WideString* textOf(const uint8_t* edit) {
    void* text = *reinterpret_cast<void* const*>(edit + 0x54);
    if (!text) return nullptr;
    return reinterpret_cast<const WideString*(__fastcall*)(void*)>((*reinterpret_cast<void***>(text))[0x30 / 4])(text);
}
uint16_t& cursor(uint8_t* edit) { return *reinterpret_cast<uint16_t*>(edit + 0x5A); }

// Runs in place of the text object's "get text". The game copies the answer at once.
const WideString* __fastcall splitText(void* text) {
    static thread_local std::vector<uint16_t> bytes;
    static thread_local WideString split;
    auto joined = reinterpret_cast<const WideString*(__fastcall*)(void*)>((*reinterpret_cast<void***>(text))[0x30 / 4])(text);
    bytes.clear();
    for (const uint16_t* p = joined->begin; p < joined->end; ++p) {
        if (*p > 0xFF) bytes.push_back(*p >> 8);
        bytes.push_back(*p & 0xFF);
    }
    bytes.push_back(0);
    split = {bytes.data(), bytes.data() + bytes.size() - 1, bytes.data() + bytes.size()};
    return &split;
}

void insert(uint8_t* edit, unsigned c) {
    const WideString* text = textOf(edit);
    if (!text) return;
    ptrdiff_t bytes = c > 0xFF ? 2 : 1;
    for (const uint16_t* p = text->begin; p < text->end; ++p) bytes += *p > 0xFF ? 2 : 1;
    if (bytes > *reinterpret_cast<uint16_t*>(edit + 0x58)) return;
    g_insert(edit, nullptr, c);
}

// A character as the font has it; 0 when it does not.
unsigned fontCode(wchar_t c) {
    char out[4];
    BOOL lost = FALSE;
    if (WideCharToMultiByte(kCodePage, WC_NO_BEST_FIT_CHARS, &c, 1, out, 4, nullptr, &lost) != 2 || lost) return 0;
    const unsigned a = static_cast<uint8_t>(out[0]), b = static_cast<uint8_t>(out[1]);
    return isLead(a) && isTrail(b) ? a << 8 | b : 0;
}

// Windows sends a character to this game as one or two bytes in the code page of the system, whatever the
// language of the keyboard, and as "?" when that code page does not have it: most simplified characters on a
// Japanese system. So the text is taken from the input method itself, which has it in Unicode, and each of
// its characters goes to the game's window procedure when the message for it arrives.
WNDPROC g_windowProc;
std::wstring g_composed;  // what the input method finished and the game does not have yet
std::wstring g_sent;      // the characters behind the messages on their way: the game may hand them on later
LRESULT CALLBACK composed(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_IME_COMPOSITION && l & GCS_RESULTSTR) {
        g_composed.clear();
        if (HIMC context = ImmGetContext(window)) {
            const LONG size = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
            if (size > 0) {
                g_composed.resize(size / sizeof(wchar_t));
                ImmGetCompositionStringW(context, GCS_RESULTSTR, &g_composed[0], size);
            }
            ImmReleaseContext(window, context);
        }
    } else if (message == WM_IME_CHAR && !g_composed.empty()) {
        const wchar_t c = g_composed[0];
        g_composed.erase(0, 1);
        const unsigned code = c < 0x80 ? c : fontCode(c);
        if (!code) return 0;
        g_sent += static_cast<wchar_t>(code);
        CallWindowProcA(g_windowProc, window, WM_CHAR, code > 0xFF ? code >> 8 : code, 1);
        return 0;
    }
    return CallWindowProcA(g_windowProc, window, message, w, l);
}
void watchInputMethod() {
    HWND window = GetActiveWindow();
    DWORD process = 0;
    if (g_windowProc || !window) return;
    GetWindowThreadProcessId(window, &process);
    if (process != GetCurrentProcessId() || IsWindowUnicode(window)) return;
    g_windowProc = reinterpret_cast<WNDPROC>(GetWindowLongA(window, GWL_WNDPROC));
    SetWindowLongA(window, GWL_WNDPROC, reinterpret_cast<LONG>(composed));
}

// Characters that come without an input method: single bytes, or two halves in the code page of the system.
void __fastcall insertHook(uint8_t* edit, void*, unsigned c) {
    watchInputMethod();
    c &= 0xFF;
    if (!g_sent.empty()) {
        const unsigned code = g_sent[0];
        if (c == (code > 0xFF ? code >> 8 : code)) {
            g_sent.erase(0, 1);
            return insert(edit, code);
        }
        g_sent.clear();  // they went elsewhere
    }
    const unsigned first = g_edit == edit ? g_firstHalf : 0;
    g_firstHalf = 0;
    if (first) {
        const char in[2] = {static_cast<char>(first), static_cast<char>(c)};
        wchar_t wide[2];
        if (MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, in, 2, wide, 2) != 1) return;
        if (unsigned whole = fontCode(wide[0])) insert(edit, whole);
    } else if (c >= 0x80 && IsDBCSLeadByte(static_cast<BYTE>(c))) {
        g_edit = edit;
        g_firstHalf = c;
    } else {
        insert(edit, c);
    }
}

// The cursor goes behind the last character. Runs after the new text is in place.
void __cdecl placeCursor(uint8_t* edit) {
    watchInputMethod();
    g_sent.clear();
    g_firstHalf = 0;
    const WideString* text = textOf(edit);
    cursor(edit) = text ? static_cast<uint16_t>(text->end - text->begin) : 0;
}
// In place of the store of the length of the bytes and "test ecx, ecx".
__declspec(naked) void cursorHook() {
    __asm {
        pushad
        push esi
        call placeCursor
        add esp, 4
        popad
        test ecx, ecx
        ret
    }
}

// The interface drops every character below a space before a dialog gets it, and takes the bytes from 80h on
// for negative numbers. With a dialog open ([esi+614h]) they pass; elsewhere nothing changes.
void* g_dropped;
__declspec(naked) void characterHook() {
    __asm {
        mov esi, ecx
        mov eax, [esi + 614h]
        cmp bl, 20h
        jb drop
        cmp bl, 80h
        jb pass
        test eax, eax
        jnz pass
    drop:
        add esp, 4
        jmp g_dropped
    pass:
        ret
    }
}

bool keepCharacters(HMODULE shell) {
    auto base = reinterpret_cast<uint8_t*>(shell);
    static const uint8_t kGet[] = {0x8B, 0x01, 0xFF, 0x50, 0x30};             // mov eax, [ecx]; call [eax+30h]
    static const uint8_t kGetAgain[] = {0x8B, 0x11, 0x46, 0xFF, 0x52, 0x30};  // mov edx, [ecx]; inc esi; call [edx+30h]
    static const uint8_t kCursor[] = {0x66, 0x89, 0x56, 0x5A, 0x85, 0xC9};    // mov [esi+5Ah], dx; test ecx, ecx
    uint8_t *copy = base + 0x1CBAF8, *length = base + 0x1CB55C, *store = base + 0x1CB56D, *place = base + 0x1CBA13, *add = base + 0x1CC0FA, *filter = base + 0xC0456;
    static const uint8_t kFilter[] = {0x80, 0xFB, 0x20, 0x8B, 0xF1, 0x7C, 0x57, 0x8B, 0x86, 0x14, 0x06, 0x00, 0x00};  // cmp bl, 20h; mov esi, ecx; jl; mov eax, [esi+614h]
    if (!matches(copy, kGet, sizeof kGet) || !matches(length, kGet, sizeof kGet) || !matches(store, kGetAgain, sizeof kGetAgain) ||
        !matches(place, kCursor, sizeof kCursor) || !callsTo(add, base + 0x1CBC40) || !matches(filter, kFilter, sizeof kFilter))
        return false;
    g_dropped = base + 0xC04B4;
    g_insert = reinterpret_cast<InsertFn>(base + 0x1CBC40);
    if (!redirect(copy, splitText) || !redirect(length, splitText) || !branch(place, 6, 0xE8, cursorHook) || !redirect(add, insertHook) || !branch(filter, sizeof kFilter, 0xE8, characterHook)) return false;
    DWORD old;
    if (!branch(store, 6, 0xE8, reinterpret_cast<void (*)()>(splitText)) || !VirtualProtect(store, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
    store[5] = 0x46;  // inc esi
    VirtualProtect(store, 6, old, &old);
    return true;
}
}  // namespace entry

// With the option for dynamic lights off, the engine ignores every light object (0x54D470), also the lamps
// that the menus put beside their models. The two original pages with a figure switch the option on while
// they are open; the figure that Killer App Mod added to the main menu does not, and its head, which gets
// nothing but the light of the lamp, is black. Here the lamps count whenever a list of objects is drawn,
// which is how the menus draw. (The option itself cannot be switched: the renderer reads it anew each time.) The levels are drawn in another way and keep to the option.
using DrawListFn = bool(__fastcall*)(void*, void*, void*, int, void**, int, float);
DrawListFn g_drawList;
bool g_drawingList;
int __cdecl lampsCount() { return g_drawingList || *reinterpret_cast<int*>(0x5DAC2C); }  // in place of reading the option
bool __fastcall drawLitList(void* self, void* edx, void* camera, int mode, void** objects, int count, float time) {
    g_drawingList = true;
    const bool drawn = g_drawList(self, edx, camera, mode, objects, count, time);
    g_drawingList = false;
    return drawn;
}

bool lightMenus(HMODULE engine) {
    if (reinterpret_cast<uintptr_t>(engine) != kImageBase) return false;
    auto call = reinterpret_cast<uint8_t*>(0x494A54);
    static const uint8_t kArguments[] = {0x8B, 0x0D, 0x00, 0xC5, 0x5C, 0x00, 0x6A, 0x02, 0x52};  // mov ecx, [5CC500h]; push 2; push edx
    static const uint8_t kOption[] = {0xA1, 0x2C, 0xAC, 0x5D, 0x00, 0x85, 0xC0, 0x74};           // mov eax, [5DAC2Ch]; test eax, eax; je
    if (!matches(call - 9, kArguments, sizeof kArguments) || !callsTo(call, reinterpret_cast<uint8_t*>(0x40F430)) ||
        !matches(reinterpret_cast<uint8_t*>(0x54D470), kOption, sizeof kOption))
        return false;
    g_drawList = reinterpret_cast<DrawListFn>(0x40F430);
    return redirect(call, drawLitList) && redirect(reinterpret_cast<uint8_t*>(0x54D470), lampsCount);
}

void hookShell(HMODULE shell, ShellHooks& done) {
    done.resolutions |= listResolutions(shell);
    done.loading |= takeTurns(shell);
    done.names |= entry::keepCharacters(shell);
    done.subtitles |= centreSubtitles(shell);
    done.messages |= alignMessages(shell);
    done.prompts |= enlargePrompts(shell);
    done.elements |= g_drawing && enlargeElements(shell) && upgrade::fit(shell);
}

}  // namespace

extern "C" __declspec(dllexport) const char* __cdecl LocalizationState() { return g_state; }
extern "C" __declspec(dllexport) int __cdecl LocalizationPadding(int id, int width, int height) {
    for (auto& p : kPadding)
        if (p.id == static_cast<UINT>(id)) return paddingFor(p, width, height);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    g_self = self;
    // The module stays mapped: the engine keeps pointers into it.
    HMODULE pinned;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                       reinterpret_cast<LPCWSTR>(&g_state), &pinned);
    loadPairs();
    InitializeCriticalSection(&g_frameLock);
    InitializeCriticalSection(&g_streamLock);
    HMODULE engine = GetModuleHandleW(nullptr);
    bool font = hookEngine(engine);
    g_drawing = hookDrawing(engine);
    bool holders = guardHolders(engine), limit = limitPictures(engine), keys = moveScreenshotKey(engine);
    bool levels = fixLevels(engine), music = keepStreams(engine), lamps = lightMenus(engine);
    takeTurnsInEngine(engine);
    int imports = hookImports(engine);
    ShellHooks shell{};
    imports += hookLoadedGameModules(shell);
    _snprintf_s(g_state, _TRUNCATE, "font=%d imports=%d subtitles=%d messages=%d prompts=%d elements=%d resolutions=%d holders=%d limit=%d keys=%d levels=%d loading=%d music=%d names=%d lamps=%d words=%zu", font, imports,
                shell.subtitles, shell.messages, shell.prompts, shell.elements, shell.resolutions, holders, limit, keys, levels, shell.loading, music, shell.names, lamps, g_pairCount);
    return TRUE;
}
