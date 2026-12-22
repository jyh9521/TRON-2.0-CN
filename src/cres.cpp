// CRES.DLL replacement: carries the translated string table and teaches the
// LithTech engine to accept two-byte GB2312 text. Nothing on disk is patched;
// every hook is installed in memory after its original bytes were checked.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <algorithm>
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
struct ShellHooks { bool subtitles, messages, prompts; };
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
int __fastcall hookPlainSetText(void* self, int, const WideString* t) { return callJoined(g_plainSetText, self, t); }
int __fastcall hookFormattedSetText(void* self, int, const WideString* t) {
    constexpr size_t kLongest = 1023;  // beyond this the engine loses the terminator of its own copy
    std::vector<uint16_t> text;
    if (!joinPairs(t, text)) {
        if (!t || t->end - t->begin <= static_cast<ptrdiff_t>(kLongest)) return g_formattedSetText(self, t);
        text.assign(t->begin, t->end);
        text.push_back(0);
    }
    if (text.size() > kLongest + 1) {
        text.resize(kLongest + 1);
        text.back() = 0;
    }
    WideString s{text.data(), text.data() + text.size() - 1, text.data() + text.size()};
    return g_formattedSetText(self, &s);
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

void hookShell(HMODULE shell, ShellHooks& done) {
    done.subtitles |= centreSubtitles(shell);
    done.messages |= alignMessages(shell);
    done.prompts |= enlargePrompts(shell);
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
    HMODULE engine = GetModuleHandleW(nullptr);
    bool font = hookEngine(engine);
    int imports = hookImports(engine);
    ShellHooks shell{};
    imports += hookLoadedGameModules(shell);
    _snprintf_s(g_state, _TRUNCATE, "font=%d imports=%d subtitles=%d messages=%d prompts=%d words=%zu", font, imports,
                shell.subtitles, shell.messages, shell.prompts, g_pairCount);
    return TRUE;
}
