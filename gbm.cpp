// GBM - Gradle Build Manager (single-file Win32 console program)
//
// Plain Win32 + C++98 so it builds with almost any compiler and runs on
// anything from Windows XP up (Vista+ APIs are loaded dynamically).
//
// Build (MinGW):  g++ -O2 -s -static gbm.cpp -o gbm.exe
// Build (MSVC):   cl /O2 /EHsc gbm.cpp
//
// Alias trick: make a link/copy of gbm.exe named after your app, e.g.
//     gbm --link bt MyBigTodoApp
// then just type:  bt -d     (same as: gbm bt -d)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#include <stdio.h>
#include <ctype.h>
#include <string>
#include <vector>
#include <map>
#include <algorithm>

#ifdef _MSC_VER
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#endif

#ifndef ENABLE_EXTENDED_FLAGS
#define ENABLE_EXTENDED_FLAGS 0x0080
#endif
#ifndef ENABLE_WINDOW_INPUT
#define ENABLE_WINDOW_INPUT 0x0008
#endif

typedef std::string str;
typedef std::vector<std::string> strvec;
typedef std::map<std::string, std::string> Config;

// ---------------------------------------------------------------- globals
static HANDLE g_hIn = NULL, g_hOut = NULL;
static DWORD g_origInMode = 0;
static bool g_inIsConsole = false, g_outIsConsole = false;
static WORD g_defAttr = 7;
static volatile LONG g_interrupted = 0;
static volatile HANDLE g_child = NULL;
static bool g_printed = false;

static const WORD C_RED    = FOREGROUND_RED | FOREGROUND_INTENSITY;
static const WORD C_GREEN  = FOREGROUND_GREEN | FOREGROUND_INTENSITY;
static const WORD C_YELLOW = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY;
static const WORD C_CYAN   = FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY;
static const WORD C_GRAY   = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
static const WORD C_SEL    = BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE | BACKGROUND_INTENSITY;

// ---------------------------------------------------------------- helpers
static str Lower(str s) {
    for (size_t i = 0; i < s.size(); ++i) s[i] = (char)tolower((unsigned char)s[i]);
    return s;
}
static str Trim(const str& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) ++a;
    while (b > a && isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}
static str EnvVar(const char* n) {
    char buf[32768];
    DWORD r = GetEnvironmentVariableA(n, buf, sizeof(buf));
    if (r == 0 || r >= sizeof(buf)) return "";
    return str(buf, r);
}
static bool FileExists(const str& p) {
    DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool DirExists(const str& p) {
    DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static str PathJoin(const str& a, const str& b) {
    if (a.empty()) return b;
    char c = a[a.size() - 1];
    if (c == '\\' || c == '/') return a + b;
    return a + "\\" + b;
}
static str DirName(const str& p) {
    size_t k = p.find_last_of("\\/");
    return k == str::npos ? str("") : p.substr(0, k);
}
static str BaseName(const str& p) {
    size_t k = p.find_last_of("\\/");
    return k == str::npos ? p : p.substr(k + 1);
}
static bool EndsWith(const str& s, const str& suf) {
    return s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}
static str JoinVec(const strvec& v, const char* sep) {
    str r;
    for (size_t i = 0; i < v.size(); ++i) { if (i) r += sep; r += v[i]; }
    return r;
}
static str HomeDir() {
    str h = EnvVar("USERPROFILE");
    if (h.empty()) h = EnvVar("HOMEDRIVE") + EnvVar("HOMEPATH");
    return h;
}
static str Num1(double v) {
    char b[64];
    _snprintf(b, sizeof(b), "%.1f", v);
    b[63] = 0;
    return b;
}
static str IntStr(long v) {
    char b[32];
    _snprintf(b, sizeof(b), "%ld", v);
    b[31] = 0;
    return b;
}
static str HumanSize(ULONGLONG n) {
    const char* u[] = { "B", "KB", "MB", "GB" };
    double d = (double)n;
    int i = 0;
    while (d >= 1024.0 && i < 3) { d /= 1024.0; ++i; }
    if (i == 0) {
        char b[64];
        _snprintf(b, sizeof(b), "%lu B", (unsigned long)n);
        b[63] = 0;
        return b;
    }
    return Num1(d) + " " + u[i];
}
static str Capitalize(str s) {
    if (!s.empty()) s[0] = (char)toupper((unsigned char)s[0]);
    return s;
}
static str ReadFileText(const str& path) {
    str out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

// ---------------------------------------------------------------- output
static void Print(WORD attr, const str& s) {
    g_printed = true;
    fflush(stdout);
    if (g_outIsConsole) SetConsoleTextAttribute(g_hOut, attr);
    fputs(s.c_str(), stdout);
    fflush(stdout);
    if (g_outIsConsole) SetConsoleTextAttribute(g_hOut, g_defAttr);
}
static void Good(const str& s)  { Print(C_GREEN, s + "\n"); }
static void Warn(const str& s)  { Print(C_YELLOW, s + "\n"); }
static void Err(const str& s)   { Print(C_RED, "gbm: " + s + "\n"); }

static bool Interactive() { return g_inIsConsole && g_outIsConsole; }

static void RestoreConsole() {
    if (g_inIsConsole) SetConsoleMode(g_hIn, g_origInMode);
    if (g_outIsConsole) {
        CONSOLE_CURSOR_INFO ci;
        if (GetConsoleCursorInfo(g_hOut, &ci)) { ci.bVisible = TRUE; SetConsoleCursorInfo(g_hOut, &ci); }
        SetConsoleTextAttribute(g_hOut, g_defAttr);
    }
}

static BOOL WINAPI CtrlHandler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&g_interrupted, 1);
        if (g_child == NULL) {               // idle / in a menu: leave right now
            RestoreConsole();
            fputs("\n", stdout);
            fflush(stdout);
            ExitProcess(130);
        }
        return TRUE;                         // a child is running: main loop kills it
    }
    return FALSE;
}

static void InitConsole() {
    g_hIn = GetStdHandle(STD_INPUT_HANDLE);
    g_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    g_inIsConsole = GetConsoleMode(g_hIn, &g_origInMode) != 0;
    CONSOLE_SCREEN_BUFFER_INFO ci;
    if (GetConsoleScreenBufferInfo(g_hOut, &ci)) {
        g_outIsConsole = true;
        g_defAttr = ci.wAttributes;
    }
}

// ---------------------------------------------------------------- TUI
struct Toggle { char key; const char* label; bool* val; };

// Frames are staged off-screen (PutLine) and EndFrame writes only the rows that
// differ from what is already on screen, so moving the selection redraws 2 rows, not all.
struct Row { str text; WORD attr; Row() : attr(0) {} };
static std::vector<Row> g_frame, g_screen;
static std::vector<char> g_screenValid;
static int g_scrW = -1, g_scrH = -1, g_scrTop = -1;

static void InvalidateScreen() { g_scrW = -1; }

static void BeginFrame(const CONSOLE_SCREEN_BUFFER_INFO& ci) {
    int w = ci.srWindow.Right - ci.srWindow.Left + 1;
    int h = ci.srWindow.Bottom - ci.srWindow.Top + 1;
    if (h < 0) h = 0;
    g_frame.assign(h, Row());
    for (int i = 0; i < h; ++i) g_frame[i].attr = g_defAttr;
    if (w != g_scrW || h != g_scrH || ci.srWindow.Top != g_scrTop) {   // resized / scrolled / unknown: redraw all
        g_scrW = w; g_scrH = h; g_scrTop = ci.srWindow.Top;
        g_screen.assign(h, Row());
        g_screenValid.assign(h, 0);
    }
}
static void PutLine(const CONSOLE_SCREEN_BUFFER_INFO&, int y, const str& text, WORD attr) {
    if (y < 0 || y >= (int)g_frame.size()) return;
    g_frame[y].text = text;
    g_frame[y].attr = attr;
}
static void EndFrame(const CONSOLE_SCREEN_BUFFER_INFO& ci) {
    int w = ci.srWindow.Right - ci.srWindow.Left + 1;
    if (w <= 0) return;
    for (int y = 0; y < (int)g_frame.size(); ++y) {
        str t = g_frame[y].text;
        if ((int)t.size() > w) t.resize(w); else t.append(w - t.size(), ' ');
        WORD attr = g_frame[y].attr;
        if (g_screenValid[y] && g_screen[y].attr == attr && g_screen[y].text == t) continue;
        COORD c; c.X = ci.srWindow.Left; c.Y = (SHORT)(ci.srWindow.Top + y);
        DWORD n;
        WriteConsoleOutputCharacterA(g_hOut, t.c_str(), w, c, &n);
        FillConsoleOutputAttribute(g_hOut, attr, w, c, &n);
        g_screen[y].text = t; g_screen[y].attr = attr; g_screenValid[y] = 1;
    }
}
static void ClearWindow() {
    CONSOLE_SCREEN_BUFFER_INFO ci;
    if (!GetConsoleScreenBufferInfo(g_hOut, &ci)) return;
    InvalidateScreen();
    BeginFrame(ci);
    EndFrame(ci);
    COORD c; c.X = ci.srWindow.Left; c.Y = ci.srWindow.Top;
    SetConsoleCursorPosition(g_hOut, c);
    InvalidateScreen();
}

// Returns chosen index, or -1 if cancelled (Esc / q).
static int Menu(const str& title, const str& sub, const strvec& items, int sel,
                Toggle* tg, int nt, bool allowFilter = false) {
    if (!Interactive() || items.empty()) return -1;
    if (sel < 0 || sel >= (int)items.size()) sel = 0;
    InvalidateScreen();

    SetConsoleMode(g_hIn, ENABLE_PROCESSED_INPUT | ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS);
    CONSOLE_CURSOR_INFO cur;
    bool haveCur = GetConsoleCursorInfo(g_hOut, &cur) != 0;
    if (haveCur) { CONSOLE_CURSOR_INFO hid = cur; hid.bVisible = FALSE; SetConsoleCursorInfo(g_hOut, &hid); }

    str filter;
    std::vector<int> vis;
    int top = 0, result = -2;
    while (result == -2) {
        vis.clear();
        str fl = Lower(filter);
        for (size_t i = 0; i < items.size(); ++i) {
            if (fl.empty() || Lower(items[i]).find(fl) != str::npos) vis.push_back((int)i);
        }
        int cnt = (int)vis.size();
        if (sel >= cnt) sel = cnt > 0 ? cnt - 1 : 0;
        if (sel < 0) sel = 0;

        CONSOLE_SCREEN_BUFFER_INFO ci;
        if (!GetConsoleScreenBufferInfo(g_hOut, &ci)) { result = -1; break; }
        int h = ci.srWindow.Bottom - ci.srWindow.Top + 1;
        int visible = h - 6; if (visible < 1) visible = 1;
        if (sel < top) top = sel;
        if (sel >= top + visible) top = sel - visible + 1;
        if (top < 0) top = 0;

        BeginFrame(ci);
        PutLine(ci, 0, " " + title, C_CYAN);
        PutLine(ci, 1, allowFilter && !filter.empty() ? (" Filter: " + filter) : (" " + sub),
                allowFilter && !filter.empty() ? C_YELLOW : C_GRAY);
        if (cnt == 0) {
            PutLine(ci, 3, "   (no matches - Backspace to clear)", C_GRAY);
        } else {
            for (int i = 0; i < visible; ++i) {
                int vidx = top + i;
                if (vidx >= cnt) break;
                int idx = vis[vidx];
                char pre[16];
                if (!allowFilter && idx < 9) _snprintf(pre, sizeof(pre), " %c %d. ", vidx == sel ? '>' : ' ', idx + 1);
                else if (allowFilter && vidx < 9 && filter.empty()) _snprintf(pre, sizeof(pre), " %c %d. ", vidx == sel ? '>' : ' ', vidx + 1);
                else _snprintf(pre, sizeof(pre), " %c    ", vidx == sel ? '>' : ' ');
                pre[15] = 0;
                PutLine(ci, 3 + i, str(pre) + items[idx], vidx == sel ? C_SEL : g_defAttr);
            }
        }
        if (nt > 0) {
            str t = " ";
            for (int i = 0; i < nt; ++i) {
                t += *tg[i].val ? "[x] " : "[ ] ";
                t += "(";  t += (char)tg[i].key;  t += ") ";
                t += tg[i].label;
                t += "   ";
            }
            PutLine(ci, h - 3, t, C_YELLOW);
        }
        char pos[64];
        _snprintf(pos, sizeof(pos), "  [%d/%d]", cnt > 0 ? sel + 1 : 0, cnt);
        pos[63] = 0;
        str hint = allowFilter
            ? " Up/Down move | Type to filter | Enter select | Esc clear/quit"
            : " Up/Down move | Enter select | Esc/q quit | 1-9 jump";
        PutLine(ci, h - 2, hint + pos, C_GRAY);
        EndFrame(ci);

        INPUT_RECORD rec; DWORD n = 0;
        if (!ReadConsoleInputA(g_hIn, &rec, 1, &n) || n == 0) { result = -1; break; }
        if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) continue;
        DWORD ks = rec.Event.KeyEvent.dwControlKeyState;
        if (ks & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED | LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) continue;
        WORD vk = rec.Event.KeyEvent.wVirtualKeyCode;
        char ch = rec.Event.KeyEvent.uChar.AsciiChar;

        if (vk == VK_UP || (!allowFilter && vk == 'K')) { if (cnt > 0) sel = (sel + cnt - 1) % cnt; }
        else if (vk == VK_DOWN || (!allowFilter && vk == 'J')) { if (cnt > 0) sel = (sel + 1) % cnt; }
        else if (vk == VK_PRIOR) { sel = sel - visible < 0 ? 0 : sel - visible; }
        else if (vk == VK_NEXT)  { sel = cnt == 0 ? 0 : (sel + visible >= cnt ? cnt - 1 : sel + visible); }
        else if (vk == VK_HOME)  { sel = 0; }
        else if (vk == VK_END)   { sel = cnt > 0 ? cnt - 1 : 0; }
        else if (vk == VK_RETURN) { if (cnt > 0) result = vis[sel]; }
        else if (vk == VK_ESCAPE) {
            if (allowFilter && !filter.empty()) { filter.clear(); sel = 0; top = 0; }
            else result = -1;
        }
        else if (!allowFilter && vk == 'Q') result = -1;
        else if (allowFilter && vk == VK_BACK) {
            if (!filter.empty()) { filter.resize(filter.size() - 1); sel = 0; top = 0; }
        }
        else if (allowFilter && filter.empty() && vk >= '1' && vk <= '9' && (vk - '1') < cnt) sel = vk - '1';
        else if (!allowFilter && vk >= '1' && vk <= '9' && (vk - '1') < cnt) sel = vk - '1';
        else if (allowFilter && ch >= 32 && ch < 127) { filter += ch; sel = 0; top = 0; }
        else if (!allowFilter) {
            for (int i = 0; i < nt; ++i)
                if (vk == (WORD)toupper((unsigned char)tg[i].key)) *tg[i].val = !*tg[i].val;
        }
    }

    ClearWindow();
    SetConsoleMode(g_hIn, g_origInMode);
    if (haveCur) SetConsoleCursorInfo(g_hOut, &cur);
    return result;
}

// ---------------------------------------------------------------- config
static str ConfigPath() { return PathJoin(PathJoin(PathJoin(HomeDir(), ".config"), "gbm"), "config.ini"); }

static void LoadConfig(Config& cfg) {
    str txt = ReadFileText(ConfigPath());
    size_t pos = 0;
    while (pos < txt.size()) {
        size_t e = txt.find('\n', pos);
        if (e == str::npos) e = txt.size();
        str line = Trim(txt.substr(pos, e - pos));
        pos = e + 1;
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        size_t eq = line.find('=');
        if (eq == str::npos) continue;
        cfg[Trim(line.substr(0, eq))] = Trim(line.substr(eq + 1));
    }
}
static void SaveConfig(const Config& cfg) {
    str d1 = PathJoin(HomeDir(), ".config");
    str d2 = PathJoin(d1, "gbm");
    CreateDirectoryA(d1.c_str(), NULL);
    CreateDirectoryA(d2.c_str(), NULL);
    FILE* f = fopen(ConfigPath().c_str(), "wb");
    if (!f) { Warn("could not write " + ConfigPath()); return; }
    for (Config::const_iterator it = cfg.begin(); it != cfg.end(); ++it)
        fprintf(f, "%s=%s\r\n", it->first.c_str(), it->second.c_str());
    fclose(f);
}
static str CfgGet(const Config& c, const str& k) {
    Config::const_iterator it = c.find(k);
    return it == c.end() ? str("") : it->second;
}

// ---------------------------------------------------------------- projects
static bool IsGradleProject(const str& dir) {
    static const char* f[] = { "settings.gradle", "settings.gradle.kts", "build.gradle", "build.gradle.kts" };
    for (int i = 0; i < 4; ++i) if (FileExists(PathJoin(dir, f[i]))) return true;
    return false;
}
static bool CmpNoCase(const str& a, const str& b) { return Lower(a) < Lower(b); }

static strvec ScanProjects(const str& root, bool onlyGradle) {
    strvec out;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(PathJoin(root, "*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (fd.cFileName[0] == '.') continue;
        if (!onlyGradle || IsGradleProject(PathJoin(root, fd.cFileName))) out.push_back(fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), CmpNoCase);
    return out;
}

static str Norm(const str& s) {
    str r;
    for (size_t i = 0; i < s.size(); ++i)
        if (isalnum((unsigned char)s[i])) r += (char)tolower((unsigned char)s[i]);
    return r;
}
// 0 exact, 1 prefix, 2 substring, 3 subsequence, -1 no match
static int MatchRank(const str& name, const str& query) {
    str n = Norm(name), q = Norm(query);
    if (q.empty()) return -1;
    if (n == q) return 0;
    if (n.compare(0, q.size(), q) == 0) return 1;
    if (n.find(q) != str::npos) return 2;
    size_t j = 0;
    for (size_t i = 0; i < n.size() && j < q.size(); ++i) if (n[i] == q[j]) ++j;
    return j == q.size() ? 3 : -1;
}

// Returns project name or "" (error printed).
static str ResolveProject(const strvec& projects, const str& queryIn, const Config& cfg) {
    str query = queryIn;
    str al = CfgGet(cfg, "alias." + Lower(query));
    if (!al.empty()) query = al;

    int best = 99;
    strvec hits;
    for (size_t i = 0; i < projects.size(); ++i) {
        int r = MatchRank(projects[i], query);
        if (r < 0) continue;
        if (r < best) { best = r; hits.clear(); }
        if (r == best) hits.push_back(projects[i]);
    }
    if (hits.empty()) {
        Err("no project matches '" + queryIn + "'. Try: gbm --list");
        return "";
    }
    if (hits.size() == 1) return hits[0];
    if (Interactive()) {
        int k = Menu("Multiple projects match '" + queryIn + "'", "Pick one", hits, 0, NULL, 0);
        return k < 0 ? str("") : hits[k];
    }
    Err("'" + queryIn + "' is ambiguous: " + JoinVec(hits, ", "));
    return "";
}

// ---------------------------------------------------------------- flavors
static str StripComments(const str& s) {
    str o;
    size_t i = 0, n = s.size();
    while (i < n) {
        if (s[i] == '"' || s[i] == '\'') {
            char q = s[i];
            o += s[i++];
            while (i < n) {
                if (s[i] == '\\' && i + 1 < n) { o += s[i++]; o += s[i++]; continue; }
                char c = s[i++];
                o += c;
                if (c == q) break;
            }
        } else if (s[i] == '/' && i + 1 < n && s[i + 1] == '/') {
            while (i < n && s[i] != '\n') ++i;
        } else if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) ++i;
            if (i + 1 < n) i += 2;
            else break;
        } else o += s[i++];
    }
    return o;
}
static void ParseFlavorHeader(const str& hdr, strvec& out) {
    str h = Trim(hdr);
    str name;
    size_t q = h.find_first_of("\"'");
    if (q != str::npos) {
        size_t e = h.find(h[q], q + 1);
        if (e != str::npos) name = h.substr(q + 1, e - q - 1);
    } else {
        size_t e = h.size();
        size_t b = e;
        while (b > 0 && (isalnum((unsigned char)h[b - 1]) || h[b - 1] == '_')) --b;
        name = h.substr(b, e - b);
    }
    if (name.empty()) return;
    for (size_t i = 0; i < out.size(); ++i) if (out[i] == name) return;
    out.push_back(name);
}
static strvec DetectFlavors(const str& projectDir) {
    strvec flavors;
    str path = PathJoin(PathJoin(projectDir, "app"), "build.gradle.kts");
    if (!FileExists(path)) path = PathJoin(PathJoin(projectDir, "app"), "build.gradle");
    if (!FileExists(path)) return flavors;
    str s = StripComments(ReadFileText(path));

    size_t pos = 0;
    while ((pos = s.find("productFlavors", pos)) != str::npos) {
        size_t p = pos + 14;
        while (p < s.size() && isspace((unsigned char)s[p])) ++p;
        pos += 14;
        if (p >= s.size() || s[p] != '{') continue;
        size_t i = p + 1;
        int depth = 0;
        size_t stmt = i;
        for (; i < s.size(); ++i) {
            char c = s[i];
            if (c == '{') {
                if (depth == 0) ParseFlavorHeader(s.substr(stmt, i - stmt), flavors);
                ++depth;
            } else if (c == '}') {
                if (depth == 0) break;
                --depth;
                if (depth == 0) stmt = i + 1;
            } else if (depth == 0 && (c == '\n' || c == ';')) stmt = i + 1;
        }
        break;
    }
    return flavors;
}

// ---------------------------------------------------------------- process
static void KillTree(DWORD pid, HANDLE hProc) {
    char cmd[128];
    _snprintf(cmd, sizeof(cmd), "taskkill /F /T /PID %lu", (unsigned long)pid);
    cmd[127] = 0;
    STARTUPINFOA si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 8000);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    }
    TerminateProcess(hProc, 1);   // fallback, harmless if already gone
}

// Runs a command line directly. With `capture`, stdout+stderr are collected instead of shown.
// Returns exit code (130 if interrupted, -1 if it could not start).
static int RunProc(const str& cwd, const str& cmdline, str* capture) {
    std::vector<char> buf(cmdline.begin(), cmdline.end());
    buf.push_back(0);
    STARTUPINFOA si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    HANDLE rd = NULL, wr = NULL;
    if (capture) {
        capture->clear();
        SECURITY_ATTRIBUTES sa; ZeroMemory(&sa, sizeof(sa));
        sa.nLength = sizeof(sa); sa.bInheritHandle = TRUE;
        if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
        SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = wr;
        si.hStdError = wr;
    }
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    // New process group: Ctrl+C is handled by us (no "Terminate batch job (Y/N)?" prompt).
    if (!CreateProcessA(NULL, &buf[0], NULL, NULL, TRUE, CREATE_NEW_PROCESS_GROUP, NULL,
                        cwd.empty() ? NULL : cwd.c_str(), &si, &pi)) {
        if (rd) CloseHandle(rd);
        if (wr) CloseHandle(wr);
        Err("cannot start process (error " + IntStr((long)GetLastError()) + ")");
        return -1;
    }
    if (wr) CloseHandle(wr);
    g_child = pi.hProcess;
    bool killed = false;
    if (capture) {
        char b[4096]; DWORD n = 0;
        while (ReadFile(rd, b, sizeof(b), &n, NULL) && n > 0) capture->append(b, n);
        CloseHandle(rd);
        WaitForSingleObject(pi.hProcess, INFINITE);
    } else {
        for (;;) {
            DWORD w = WaitForSingleObject(pi.hProcess, 100);
            if (w != WAIT_TIMEOUT) break;
            if (g_interrupted && !killed) {
                killed = true;
                Print(C_YELLOW, "\n^C - stopping...\n");
                KillTree(pi.dwProcessId, pi.hProcess);
            }
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    g_child = NULL;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (killed || g_interrupted) ? 130 : (int)code;
}
// Runs `inner` through cmd.exe (needed for .bat files such as gradlew.bat).
static int RunShell(const str& cwd, const str& inner) {
    str comspec = EnvVar("COMSPEC");
    if (comspec.empty()) comspec = "cmd.exe";
    return RunProc(cwd, "\"" + comspec + "\" /d /s /c \"" + inner + "\"", NULL);
}

// ---------------------------------------------------------------- outputs
struct Found { str path; FILETIME ft; ULONGLONG size; bool ok; };

static bool HasToken(const str& rel, const str& tok) {
    str t = Lower(tok);
    if (t.empty()) return true;
    size_t i = 0, n = rel.size();
    while (i < n) {
        while (i < n && !isalnum((unsigned char)rel[i])) ++i;
        size_t s = i;
        while (i < n && isalnum((unsigned char)rel[i])) ++i;
        if (i > s && rel.compare(s, i - s, t) == 0) return true;
    }
    return false;
}

static void WalkOutputs(const str& dir, size_t baseLen, const str& ext, const str& variant,
                        const str& flavor, Found& best, int depth) {
    if (depth > 8) return;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(PathJoin(dir, "*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        str name = fd.cFileName;
        if (name == "." || name == "..") continue;
        str full = PathJoin(dir, name);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            WalkOutputs(full, baseLen, ext, variant, flavor, best, depth + 1);
        } else if (EndsWith(Lower(name), ext)) {
            str rel = Lower(full.substr(baseLen));
            if (!HasToken(rel, variant)) continue;
            if (!flavor.empty() && !HasToken(rel, flavor)) continue;
            if (!best.ok || CompareFileTime(&fd.ftLastWriteTime, &best.ft) > 0) {
                best.ok = true; best.path = full; best.ft = fd.ftLastWriteTime;
                best.size = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
static Found FindOutput(const str& projectDir, const str& preset, const str& flavor) {
    Found f; f.ok = false; f.size = 0; ZeroMemory(&f.ft, sizeof(f.ft));
    str outRoot = PathJoin(PathJoin(PathJoin(projectDir, "app"), "build"), "outputs");
    str ext = preset == "aab" ? ".aab" : ".apk";
    str variant = preset == "debug" ? "debug" : "release";
    WalkOutputs(outRoot, outRoot.size(), ext, variant, flavor, f, 0);
    return f;
}

// ---------------------------------------------------------------- options
struct Opts {
    str app, flavor, root, link, linkProject, unlink, message, repo, branch;
    strvec gradleArgs;
    bool setup, uninstall, updateLinks, listLinks, settings;
    bool commit, push, gitStatus;
    bool debug, release, aab, clean, install, open, last, dry, help, list;
    Opts() : setup(false), uninstall(false), updateLinks(false), listLinks(false), settings(false),
             commit(false), push(false), gitStatus(false),
             debug(false), release(false), aab(false), clean(false), install(false),
             open(false), last(false), dry(false), help(false), list(false) {}
};

static void Usage() {
    Print(C_CYAN, "GBM - Gradle Build Manager\n");
    puts(
        "\n"
        "Usage:\n"
        "  gbm                         Interactive TUI (pick project, flavor, build)\n"
        "  gbm <appname> [flags]       Direct mode (fuzzy, case-insensitive name)\n"
        "  <alias> [flags]             Same, when gbm.exe was linked/copied as <alias>.exe\n"
        "\n"
        "Flags:\n"
        "  -d, --debug          Build debug APK\n"
        "  -r, --release        Build release APK\n"
        "  -b, --aab            Build release AAB\n"
        "  -c, --clean          Clean first (clean only if no build flag)\n"
        "  -i, --install        adb install -r the resulting APK\n"
        "  -o, --open           Open the output folder in Explorer when done\n"
        "  -l, --last           Repeat last project + preset (+ flavor)\n"
        "  -f, --flavor <name>  Target a productFlavor\n"
        "      --dry-run        Print the gradle command and exit\n"
        "\n"
        "Git (repo is configured per project and remembered):\n"
        "  -g, --commit         git add -A + commit (after the build, if there is one)\n"
        "  -p, --push           git push to the project's repo (-gp = commit and push)\n"
        "  -m, --message <msg>  Commit message (default: 'GBM: <project> - <date time>')\n"
        "      --repo <url>     Set this project's repo URL\n"
        "      --branch <name>  Set this project's branch\n"
        "      --git-status     Show git status for the project\n"
        "  e.g.  gbm myapp --repo https://github.com/me/myapp.git --branch main\n"
        "        gbm myapp -r -gp -m \"release 1.2\"     (build release, commit, push)\n"
        "\n"
        "      --list           List detected Android projects\n"
        "      --root <dir>     Set projects root (saved to config)\n"
        "\n"
        "Command links (run from anywhere, incl. Win+R):\n"
        "      --setup          Put gbm on your user PATH (creates the 'gbm' command)\n"
        "      --link <name> [project]\n"
        "                       Add a short command, e.g. 'bt' -> 'bt -d' builds debug.\n"
        "                       Optional project pins it; otherwise <name> fuzzy-matches.\n"
        "      --unlink <name>  Remove a command link\n"
        "      --update-links   Re-point all links at the current gbm.exe (after a move)\n"
        "      --links          List links and their status\n"
        "      --uninstall      Remove all links and the PATH entry\n"
        "      --settings       Open the settings menu (also last entry of the project list)\n"
        "\n"
        "  -h, --help           This help\n"
        "  -- <gradle args>     Pass extra flags to gradle (e.g. -- --offline --stacktrace)\n"
        "\n"
        "Short flags can be bundled:  gbm myapp -dci\n"
        "Default root: %USERPROFILE%\\AndroidStudioProjects  (or env GBM_ROOT)\n"
        "Config: %USERPROFILE%\\.config\\gbm\\config.ini\n");
}

static bool ParseArgs(int argc, char** argv, Opts& o) {
    bool havePos = false;
    for (int i = 1; i < argc; ++i) {
        str a = argv[i];
        if (a == "--") {
            for (int k = i + 1; k < argc; ++k) o.gradleArgs.push_back(argv[k]);
            break;
        }
        if (a.size() >= 2 && a[0] == '-' && a[1] == '-') {
            str name = a, val; bool hasVal = false;
            size_t eq = a.find('=');
            if (eq != str::npos) { name = a.substr(0, eq); val = a.substr(eq + 1); hasVal = true; }
            if (name == "--debug") o.debug = true;
            else if (name == "--release") o.release = true;
            else if (name == "--aab") o.aab = true;
            else if (name == "--clean") o.clean = true;
            else if (name == "--install") o.install = true;
            else if (name == "--open") o.open = true;
            else if (name == "--last") o.last = true;
            else if (name == "--dry-run") o.dry = true;
            else if (name == "--help") o.help = true;
            else if (name == "--list") o.list = true;
            else if (name == "--commit") o.commit = true;
            else if (name == "--push") o.push = true;
            else if (name == "--git-status") o.gitStatus = true;
            else if (name == "--setup") o.setup = true;
            else if (name == "--uninstall") o.uninstall = true;
            else if (name == "--update-links") o.updateLinks = true;
            else if (name == "--links") o.listLinks = true;
            else if (name == "--settings") o.settings = true;
            else if (name == "--flavor" || name == "--root" || name == "--unlink" || name == "--link" ||
                     name == "--message" || name == "--repo" || name == "--branch") {
                if (!hasVal) {
                    if (i + 1 >= argc) { Err(name + " needs a value"); return false; }
                    val = argv[++i];
                }
                if (name == "--flavor") o.flavor = val;
                else if (name == "--message") o.message = val;
                else if (name == "--repo") o.repo = val;
                else if (name == "--branch") o.branch = val;
                else if (name == "--root") o.root = val;
                else if (name == "--unlink") o.unlink = val;
                else {
                    o.link = val;
                    if (i + 1 < argc && argv[i + 1][0] != '-') o.linkProject = argv[++i];
                }
            } else { Err("unknown option " + a + " (try --help)"); return false; }
        } else if (a.size() >= 2 && a[0] == '-') {
            for (size_t j = 1; j < a.size(); ++j) {
                switch (a[j]) {
                    case 'd': o.debug = true; break;
                    case 'r': o.release = true; break;
                    case 'b': o.aab = true; break;
                    case 'c': o.clean = true; break;
                    case 'i': o.install = true; break;
                    case 'o': o.open = true; break;
                    case 'l': o.last = true; break;
                    case 'h': o.help = true; break;
                    case 'f':
                        if (j + 1 < a.size()) o.flavor = a.substr(j + 1);
                        else if (i + 1 < argc) o.flavor = argv[++i];
                        else { Err("-f needs a flavor name"); return false; }
                        j = a.size();
                        break;
                    case 'g': o.commit = true; break;
                    case 'p': o.push = true; break;
                    case 'm':
                        if (j + 1 < a.size()) o.message = a.substr(j + 1);
                        else if (i + 1 < argc) o.message = argv[++i];
                        else { Err("-m needs a message"); return false; }
                        j = a.size();
                        break;
                    default: { str s = "unknown flag -"; s += a[j]; Err(s + " (try --help)"); return false; }
                }
            }
        } else {
            if (havePos) { Err("unexpected argument '" + a + "'"); return false; }
            o.app = a; havePos = true;
        }
    }
    return true;
}

// ---------------------------------------------------------------- command links / PATH
// Links live in %USERPROFILE%\.config\gbm\bin, which is added to the *user* PATH.
// Each link also gets an "App Paths" registry entry so Win+R finds it instantly.
typedef BOOLEAN (WINAPI *PFN_CSL)(LPCSTR, LPCSTR, DWORD);
typedef BOOL (WINAPI *PFN_CHL)(LPCSTR, LPCSTR, LPSECURITY_ATTRIBUTES);
typedef DWORD (WINAPI *PFN_GFPNBH)(HANDLE, LPSTR, DWORD, DWORD);
typedef DWORD (WINAPI *PFN_GCPL)(LPDWORD, DWORD);

static void Msg(strvec& out, char tag, const str& s) { out.push_back(str(1, tag) + " " + s); }
static void PrintLines(const strvec& v) {
    for (size_t i = 0; i < v.size(); ++i) {
        char t = v[i].empty() ? ' ' : v[i][0];
        str txt = v[i].size() > 2 ? v[i].substr(2) : str("");
        Print(t == '+' ? C_GREEN : t == '!' ? C_RED : C_GRAY, txt + "\n");
    }
}

static str BinDir() { return PathJoin(PathJoin(PathJoin(HomeDir(), ".config"), "gbm"), "bin"); }
static str LinkPath(const str& name) { return PathJoin(BinDir(), name + ".exe"); }
static void EnsureDirs() {
    str d1 = PathJoin(HomeDir(), ".config"), d2 = PathJoin(d1, "gbm");
    CreateDirectoryA(d1.c_str(), NULL);
    CreateDirectoryA(d2.c_str(), NULL);
    CreateDirectoryA(BinDir().c_str(), NULL);
}
static str SelfPath() {
    char b[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, b, MAX_PATH);
    return str(b, n);
}
// Follows symlinks so a gbm started through a link reports the real exe.
static str ResolveFinalPath(const str& p) {
    PFN_GFPNBH f = (PFN_GFPNBH)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetFinalPathNameByHandleA");
    if (!f) return p;
    HANDLE h = CreateFileA(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return p;
    char buf[MAX_PATH * 2];
    DWORD n = f(h, buf, sizeof(buf), 0);
    CloseHandle(h);
    if (n == 0 || n >= sizeof(buf)) return p;
    str r(buf, n);
    if (r.compare(0, 8, "\\\\?\\UNC\\") == 0) r = "\\\\" + r.substr(8);
    else if (r.compare(0, 4, "\\\\?\\") == 0) r = r.substr(4);
    return r;
}
static bool InBinDir(const str& p) { return Lower(DirName(p)) == Lower(BinDir()); }
static str RunningExe() { return ResolveFinalPath(SelfPath()); }

// The real gbm.exe that links should point to.
static bool SourceExe(const Config& cfg, str& src) {
    src = RunningExe();
    if (!InBinDir(src)) return true;               // started from the real exe
    src = CfgGet(cfg, "exe");                      // started from a copy/hardlink in bin
    return !src.empty() && FileExists(src) && !InBinDir(src);
}

// ---- user PATH (HKCU\Environment)
static bool ReadUserPath(str& val, DWORD& type) {
    HKEY k;
    val = ""; type = REG_EXPAND_SZ;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Environment", 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
    DWORD sz = 0;
    if (RegQueryValueExA(k, "Path", NULL, &type, NULL, &sz) != ERROR_SUCCESS) { RegCloseKey(k); return true; }
    std::vector<char> b(sz + 2, 0);
    LONG r = RegQueryValueExA(k, "Path", NULL, &type, (LPBYTE)&b[0], &sz);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS) return false;
    val = str(&b[0]);
    return true;
}
static bool WriteUserPath(const str& val, DWORD type) {
    HKEY k;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Environment", 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueExA(k, "Path", 0, type == REG_SZ ? REG_SZ : REG_EXPAND_SZ,
                            (const BYTE*)val.c_str(), (DWORD)val.size() + 1);
    RegCloseKey(k);
    DWORD_PTR res;   // tell Explorer (and so Win+R / new terminals) to reload the environment
    SendMessageTimeoutA(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)"Environment", SMTO_ABORTIFHUNG, 5000, &res);
    return r == ERROR_SUCCESS;
}
static str NormDir(str s) {
    s = Trim(s);
    char b[32768];
    DWORD n = ExpandEnvironmentStringsA(s.c_str(), b, sizeof(b));
    if (n > 0 && n <= sizeof(b)) s = b;
    s = Lower(s);
    while (!s.empty() && (s[s.size() - 1] == '\\' || s[s.size() - 1] == '/')) s.resize(s.size() - 1);
    return s;
}
static strvec SplitPathVar(const str& v) {
    strvec r;
    size_t p = 0;
    while (p <= v.size()) {
        size_t e = v.find(';', p);
        if (e == str::npos) e = v.size();
        str t = v.substr(p, e - p);
        if (!Trim(t).empty()) r.push_back(t);
        p = e + 1;
    }
    return r;
}
static bool PathHasBin(const str& v) {
    str bin = NormDir(BinDir());
    strvec e = SplitPathVar(v);
    for (size_t i = 0; i < e.size(); ++i) if (NormDir(e[i]) == bin) return true;
    return false;
}
static bool UserPathHasBin() { str v; DWORD t; return ReadUserPath(v, t) && PathHasBin(v); }
static bool AddBinToPath() {
    str v; DWORD t;
    if (!ReadUserPath(v, t)) return false;
    if (PathHasBin(v)) return true;
    if (!v.empty() && v[v.size() - 1] != ';') v += ';';
    return WriteUserPath(v + BinDir(), t);
}
static bool RemoveBinFromPath() {
    str v; DWORD t;
    if (!ReadUserPath(v, t)) return false;
    if (!PathHasBin(v)) return true;
    str bin = NormDir(BinDir()), nv;
    strvec e = SplitPathVar(v);
    for (size_t i = 0; i < e.size(); ++i)
        if (NormDir(e[i]) != bin) { if (!nv.empty()) nv += ';'; nv += e[i]; }
    return WriteUserPath(nv, t);
}

// ---- Win+R support
static str AppPathKey(const str& name) {
    return "Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + name + ".exe";
}
static void RegisterAppPath(const str& name, const str& exe) {
    HKEY k; DWORD d;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, AppPathKey(name).c_str(), 0, NULL, 0, KEY_SET_VALUE, NULL, &k, &d) == ERROR_SUCCESS) {
        RegSetValueExA(k, NULL, 0, REG_SZ, (const BYTE*)exe.c_str(), (DWORD)exe.size() + 1);
        RegCloseKey(k);
    }
}
static void UnregisterAppPath(const str& name) { RegDeleteKeyA(HKEY_CURRENT_USER, AppPathKey(name).c_str()); }

// ---- link files
static void RemoveLinkFile(const str& p) {
    if (GetFileAttributesA(p.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (!DeleteFileA(p.c_str())) {                      // in use (running copy): rename it away
        DeleteFileA((p + ".old").c_str());
        MoveFileA(p.c_str(), (p + ".old").c_str());
    }
}
static void CleanOld() {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(PathJoin(BinDir(), "*.old").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do { DeleteFileA(PathJoin(BinDir(), fd.cFileName).c_str()); } while (FindNextFileA(h, &fd));
    FindClose(h);
}
// symlink -> hard link -> copy
static bool MakeLink(const str& src, const str& dest, str& how) {
    RemoveLinkFile(dest);
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    PFN_CSL csl = (PFN_CSL)GetProcAddress(k32, "CreateSymbolicLinkA");
    if (csl && (csl(dest.c_str(), src.c_str(), 0x2) || csl(dest.c_str(), src.c_str(), 0))) { how = "symlink"; return true; }
    PFN_CHL chl = (PFN_CHL)GetProcAddress(k32, "CreateHardLinkA");
    if (chl && chl(dest.c_str(), src.c_str(), NULL)) { how = "hard link"; return true; }
    if (CopyFileA(src.c_str(), dest.c_str(), FALSE)) { how = "copy"; return true; }
    return false;
}
static bool LinkOk(const str& dest) {
    HANDLE h = CreateFileA(dest.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}
static bool ValidAliasName(const str& n) {
    if (n.empty() || n.size() > 40) return false;
    for (size_t i = 0; i < n.size(); ++i)
        if (!isalnum((unsigned char)n[i]) && n[i] != '-' && n[i] != '_') return false;
    return true;
}
static strvec LinkNames(const Config& cfg) {
    strvec v;
    if (CfgGet(cfg, "installed") == "1") v.push_back("gbm");
    for (Config::const_iterator it = cfg.begin(); it != cfg.end(); ++it)
        if (it->first.compare(0, 6, "alias.") == 0) v.push_back(it->first.substr(6));
    return v;
}

// ---- operations (shared by CLI and settings menu)
static bool DoInstall(Config& cfg, strvec& out) {
    str src;
    if (!SourceExe(cfg, src)) {
        Msg(out, '!', "Start the real gbm.exe (not a link) to install; its location is what links will point to.");
        return false;
    }
    EnsureDirs();
    if (AddBinToPath()) Msg(out, '+', "On your user PATH: " + BinDir());
    else Msg(out, '!', "Could not edit the user PATH");
    str how, dest = LinkPath("gbm");
    if (!MakeLink(src, dest, how)) { Msg(out, '!', "Could not create " + dest); return false; }
    RegisterAppPath("gbm", dest);
    Msg(out, '+', "gbm -> " + src + "  (" + how + ")");
    cfg["installed"] = "1";
    cfg["exe"] = src;
    SaveConfig(cfg);
    Msg(out, ' ', "Win+R works right away. Already-open terminals need to be reopened to see the new PATH.");
    if (how == "copy") Msg(out, ' ', "(Symlinks need Developer Mode or admin; copies must be refreshed via 'Update links' after you update gbm.exe.)");
    return true;
}
static bool DoAddAlias(Config& cfg, str name, const str& project, strvec& out) {
    name = Lower(Trim(name));
    if (!ValidAliasName(name)) { Msg(out, '!', "Name must be letters, digits, - or _"); return false; }
    if (name == "gbm") { Msg(out, '!', "'gbm' is reserved"); return false; }
    if (CfgGet(cfg, "installed") != "1" && !DoInstall(cfg, out)) return false;
    str dest = LinkPath(name);
    if (GetFileAttributesA(dest.c_str()) == INVALID_FILE_ATTRIBUTES) {
        char buf[MAX_PATH];
        if (SearchPathA(EnvVar("PATH").c_str(), (name + ".exe").c_str(), NULL, MAX_PATH, buf, NULL)) {
            Msg(out, '!', "'" + name + "' would clash with an existing program: " + str(buf));
            return false;
        }
    }
    str src;
    if (!SourceExe(cfg, src)) { Msg(out, '!', "Cannot locate the real gbm.exe. Run it directly once and retry."); return false; }
    str how;
    if (!MakeLink(src, dest, how)) { Msg(out, '!', "Could not create " + dest); return false; }
    RegisterAppPath(name, dest);
    cfg["alias." + name] = project;
    SaveConfig(cfg);
    Msg(out, '+', name + "  ->  " + (project.empty() ? str("(matches a project by name)") : project) + "  (" + how + ")");
    Msg(out, ' ', "Try:  " + name + " -d      (also works from Win+R)");
    return true;
}
static bool DoRemoveAlias(Config& cfg, str name, strvec& out) {
    name = Lower(Trim(name));
    if (name == "gbm") { Msg(out, '!', "Use Uninstall to remove the 'gbm' command"); return false; }
    bool had = cfg.erase("alias." + name) > 0;
    str dest = LinkPath(name);
    bool file = GetFileAttributesA(dest.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!had && !file) { Msg(out, '!', "No link named '" + name + "'"); return false; }
    RemoveLinkFile(dest);
    UnregisterAppPath(name);
    SaveConfig(cfg);
    Msg(out, '+', "Removed '" + name + "'");
    return true;
}
static bool DoUpdate(Config& cfg, strvec& out) {
    if (CfgGet(cfg, "installed") != "1") { Msg(out, '!', "Not installed yet - run Install first"); return false; }
    str src;
    if (!SourceExe(cfg, src)) {
        Msg(out, '!', "Old location is gone. Start gbm.exe from its NEW location and run Update links there.");
        return false;
    }
    EnsureDirs();
    if (AddBinToPath()) Msg(out, '+', "PATH entry OK");
    strvec names = LinkNames(cfg);
    bool all = true;
    for (size_t i = 0; i < names.size(); ++i) {
        str how, dest = LinkPath(names[i]);
        if (MakeLink(src, dest, how)) { RegisterAppPath(names[i], dest); Msg(out, '+', names[i] + "  (" + how + ")"); }
        else { Msg(out, '!', names[i] + ": failed"); all = false; }
    }
    CleanOld();
    cfg["exe"] = src;
    SaveConfig(cfg);
    Msg(out, ' ', "Links now point to " + src);
    return all;
}
static bool DoUninstall(Config& cfg, strvec& out) {
    strvec names = LinkNames(cfg);
    for (size_t i = 0; i < names.size(); ++i) {
        RemoveLinkFile(LinkPath(names[i]));
        UnregisterAppPath(names[i]);
        cfg.erase("alias." + names[i]);
    }
    cfg.erase("installed");
    cfg.erase("exe");
    RemoveBinFromPath();
    CleanOld();
    RemoveDirectoryA(BinDir().c_str());
    SaveConfig(cfg);
    Msg(out, '+', "Removed " + IntStr((long)names.size()) + " link(s) and the PATH entry");
    return true;
}
static str LinkKind(const str& dest) {
    DWORD a = GetFileAttributesA(dest.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return "missing";
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) return "symlink";
    HANDLE h = CreateFileA(dest.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION info;
        BOOL ok = GetFileInformationByHandle(h, &info);
        CloseHandle(h);
        if (ok && info.nNumberOfLinks > 1) return "hard link";
    }
    return "copy";
}
static void ListLinks(const Config& cfg, strvec& out) {
    bool inst = CfgGet(cfg, "installed") == "1";
    Msg(out, ' ', str("Installed : ") + (inst ? "yes" : "no"));
    Msg(out, ' ', "Bin folder: " + BinDir());
    Msg(out, ' ', str("On PATH   : ") + (UserPathHasBin() ? "yes" : "no"));
    str exe = CfgGet(cfg, "exe");
    if (!exe.empty()) Msg(out, FileExists(exe) ? ' ' : '!', "gbm.exe   : " + exe + (FileExists(exe) ? "" : "   (MISSING - moved? run Update links)"));
    strvec names = LinkNames(cfg);
    if (names.empty()) { Msg(out, ' ', "No links yet."); return; }
    Msg(out, ' ', "");
    for (size_t i = 0; i < names.size(); ++i) {
        str dest = LinkPath(names[i]);
        bool ok = LinkOk(dest);
        str kind = LinkKind(dest);
        str proj = CfgGet(cfg, "alias." + names[i]);
        str what = names[i] == "gbm" ? str("(gbm itself)") : (proj.empty() ? str("(match by name)") : proj);
        Msg(out, ok ? ' ' : '!', names[i] + "  ->  " + what + "   [" + kind + (ok ? "" : ", BROKEN - run Update links") + "]");
    }
}

// ---- TUI helpers for the settings screens
static void ShowLines(const str& title, const strvec& linesIn) {
    strvec lines;
    for (size_t i = 0; i < linesIn.size(); ++i) lines.push_back(linesIn[i].size() > 2 ? linesIn[i].substr(2) : str(" "));
    if (lines.empty()) lines.push_back("(nothing to show)");
    Menu(title, "Enter / Esc: back", lines, 0, NULL, 0);
}
static str ReadClipboardText() {
    str out;
    if (!OpenClipboard(NULL)) return out;
    HANDLE h = GetClipboardData(CF_TEXT);
    if (h) {
        const char* p = (const char*)GlobalLock(h);
        if (p) {
            for (size_t i = 0; p[i]; ++i) {
                unsigned char c = (unsigned char)p[i];
                if (c == '\r' || c == '\n') break;
                if (c >= 32 && c < 127) out += (char)c;
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}
static bool PromptLine(const str& title, const str& label, str& out, bool allowEmpty = false) {
    if (!Interactive()) return false;
    InvalidateScreen();
    SetConsoleMode(g_hIn, ENABLE_PROCESSED_INPUT | ENABLE_EXTENDED_FLAGS);
    CONSOLE_CURSOR_INFO cur;
    bool haveCur = GetConsoleCursorInfo(g_hOut, &cur) != 0;
    if (haveCur) { CONSOLE_CURSOR_INFO v = cur; v.bVisible = TRUE; SetConsoleCursorInfo(g_hOut, &v); }
    str text;
    size_t pos = 0, scroll = 0;
    bool done = false, ok = false;
    while (!done) {
        CONSOLE_SCREEN_BUFFER_INFO ci;
        if (!GetConsoleScreenBufferInfo(g_hOut, &ci)) break;
        int w = ci.srWindow.Right - ci.srWindow.Left + 1;
        int h = ci.srWindow.Bottom - ci.srWindow.Top + 1;
        int prefixLen = 1 + (int)label.size();
        int avail = w - prefixLen - 1;
        if (avail < 1) avail = 1;
        if (pos < scroll) scroll = pos;
        if (pos >= scroll + (size_t)avail) scroll = pos - (size_t)avail + 1;
        if (scroll > text.size()) scroll = text.size();

        BeginFrame(ci);
        PutLine(ci, 0, " " + title, C_CYAN);
        PutLine(ci, 2, " " + label + text.substr(scroll, (size_t)avail), g_defAttr);
        PutLine(ci, h - 2, " Enter accept | Esc cancel | Ctrl+V paste | Left/Right move", C_GRAY);
        EndFrame(ci);
        COORD c;
        int cx = ci.srWindow.Left + prefixLen + (int)(pos - scroll);
        if (cx > ci.srWindow.Right) cx = ci.srWindow.Right;
        c.X = (SHORT)cx;
        c.Y = (SHORT)(ci.srWindow.Top + 2);
        SetConsoleCursorPosition(g_hOut, c);

        INPUT_RECORD rec; DWORD n = 0;
        if (!ReadConsoleInputA(g_hIn, &rec, 1, &n) || n == 0) break;
        if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) continue;
        DWORD ks = rec.Event.KeyEvent.dwControlKeyState;
        bool ctrl = (ks & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
        WORD vk = rec.Event.KeyEvent.wVirtualKeyCode;
        char ch = rec.Event.KeyEvent.uChar.AsciiChar;
        if (ctrl && vk == 'V') {
            str clip = ReadClipboardText();
            if (!clip.empty()) { text.insert(pos, clip); pos += clip.size(); }
        }
        else if (vk == VK_RETURN) { ok = true; done = true; }
        else if (vk == VK_ESCAPE) done = true;
        else if (vk == VK_LEFT) { if (pos > 0) --pos; }
        else if (vk == VK_RIGHT) { if (pos < text.size()) ++pos; }
        else if (vk == VK_HOME) { pos = 0; }
        else if (vk == VK_END) { pos = text.size(); }
        else if (vk == VK_BACK) { if (pos > 0) { text.erase(pos - 1, 1); --pos; } }
        else if (vk == VK_DELETE) { if (pos < text.size()) text.erase(pos, 1); }
        else if (!ctrl && ch >= 32 && ch < 127) { text.insert(pos, 1, ch); ++pos; }
    }
    ClearWindow();
    SetConsoleMode(g_hIn, g_origInMode);
    if (haveCur) SetConsoleCursorInfo(g_hOut, &cur);
    out = Trim(text);
    return ok && (allowEmpty || !out.empty());
}

static void SettingsMenu(Config& cfg, const strvec& projects) {
    int sel = 0;
    for (;;) {
        bool inst = CfgGet(cfg, "installed") == "1";
        strvec names = LinkNames(cfg);
        str sub = "bin: " + BinDir() + "  |  PATH: " + (UserPathHasBin() ? "yes" : "no") +
                  "  |  links: " + IntStr((long)names.size());
        strvec items;
        items.push_back(inst ? "Repair install (PATH + 'gbm' command)" : "Install (add to PATH + 'gbm' command)");
        items.push_back("Add command link (short name for a project)");
        items.push_back("Remove a command link");
        items.push_back("Update all links (after moving / updating gbm.exe)");
        items.push_back("List links & status");
        items.push_back("Uninstall (remove all links + PATH entry)");
        items.push_back("Back");
        int k = Menu("GBM Settings", sub, items, sel, NULL, 0);
        if (k < 0 || k == 6) return;
        sel = k;
        strvec out;
        if (k == 0) { DoInstall(cfg, out); ShowLines("Install", out); }
        else if (k == 1) {
            str name;
            if (!PromptLine("Add command link", "Command name (e.g. bt): ", name)) continue;
            strvec pi;
            pi.push_back("(any - match '" + name + "' against project names)");
            for (size_t i = 0; i < projects.size(); ++i) pi.push_back(projects[i]);
            int p = Menu("Link '" + name + "'", "Which project should it build?", pi, 0, NULL, 0);
            if (p < 0) continue;
            DoAddAlias(cfg, name, p == 0 ? str("") : projects[p - 1], out);
            ShowLines("Add command link", out);
        } else if (k == 2) {
            strvec pick;
            for (size_t i = 0; i < names.size(); ++i) if (names[i] != "gbm") pick.push_back(names[i]);
            if (pick.empty()) { Msg(out, ' ', "No command links to remove."); ShowLines("Remove", out); continue; }
            int p = Menu("Remove command link", "Pick one", pick, 0, NULL, 0);
            if (p < 0) continue;
            DoRemoveAlias(cfg, pick[p], out);
            ShowLines("Remove", out);
        } else if (k == 3) { DoUpdate(cfg, out); ShowLines("Update links", out); }
        else if (k == 4) { ListLinks(cfg, out); ShowLines("Links", out); }
        else if (k == 5) {
            strvec yn;
            yn.push_back("No, go back");
            yn.push_back("Yes, remove everything");
            if (Menu("Uninstall", "Remove all links and the PATH entry?", yn, 0, NULL, 0) == 1) {
                DoUninstall(cfg, out);
                ShowLines("Uninstall", out);
            }
        }
    }
}

// ---------------------------------------------------------------- git (repo configured per project)
// Config keys:  git.<project>.url   git.<project>.branch
static void WaitKey() {
    if (!g_inIsConsole) return;
    SetConsoleMode(g_hIn, ENABLE_PROCESSED_INPUT | ENABLE_EXTENDED_FLAGS);
    FlushConsoleInputBuffer(g_hIn);
    for (;;) {
        INPUT_RECORD rec; DWORD n = 0;
        if (!ReadConsoleInputA(g_hIn, &rec, 1, &n) || n == 0) break;
        if (rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown) break;
    }
    SetConsoleMode(g_hIn, g_origInMode);
}
static str QuoteArg(const str& a) {       // MSVCRT command-line quoting
    str r = "\"";
    size_t bs = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        char c = a[i];
        if (c == '\\') { ++bs; r += c; }
        else if (c == '"') { r.append(bs, '\\'); bs = 0; r += "\\\""; }
        else { bs = 0; r += c; }
    }
    r.append(bs, '\\');
    return r + "\"";
}
static str ProjKey(const str& prefix, const str& project, const char* field) {
    str p = project;
    for (size_t i = 0; i < p.size(); ++i) if (p[i] == '=') p[i] = '_';
    return prefix + "." + p + "." + field;
}
static str GitKey(const str& project, const char* field) { return ProjKey("git", project, field); }
static str GitGet(const Config& c, const str& project, const char* field) { return CfgGet(c, GitKey(project, field)); }
static str ProjGet(const Config& c, const str& project, const char* field) {
    str v = CfgGet(c, ProjKey("project", project, field));
    return v.empty() ? CfgGet(c, field) : v;
}
static bool GitInstalled() {
    char b[MAX_PATH];
    return SearchPathA(NULL, "git", ".exe", MAX_PATH, b, NULL) != 0;
}
static bool GitAvailable() {
    if (GitInstalled()) return true;
    Err("git.exe not found in PATH (install Git for Windows)");
    return false;
}
static int GitRun(const str& dir, const str& args, str* cap = NULL) {
    if (!cap) Print(C_CYAN, "> git " + args + "\n");
    return RunProc(dir, "git " + args, cap);
}
static bool GitHasOrigin(const str& dir) {
    if (!GitInstalled() || !DirExists(PathJoin(dir, ".git"))) return false;
    str o;
    return RunProc(dir, "git config --get remote.origin.url", &o) == 0 && !Trim(o).empty();
}
// True if a repo URL is configured (or the repo already has an origin). May prompt for one.
static bool EnsureRepoUrl(Config& cfg, const str& project, const str& dir, bool prompt) {
    if (!GitGet(cfg, project, "url").empty() || GitHasOrigin(dir)) return true;
    if (!prompt || !Interactive()) return false;
    str u;
    if (!PromptLine("Repo URL for " + project, "URL (e.g. https://github.com/me/app.git): ", u)) return false;
    cfg[GitKey(project, "url")] = u;
    SaveConfig(cfg);
    return true;
}
static str AutoMessage(const str& project) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char b[64];
    _snprintf(b, sizeof(b), "%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    b[63] = 0;
    return "GBM: " + project + " - " + b;
}
static void WriteDefaultGitignore(const str& dir) {
    str p = PathJoin(dir, ".gitignore");
    if (FileExists(p)) return;
    FILE* f = fopen(p.c_str(), "wb");
    if (!f) return;
    fputs("*.iml\r\n.gradle\r\n/local.properties\r\n/.idea\r\n.DS_Store\r\n/build\r\n**/build/\r\n"
          "/captures\r\n.externalNativeBuild\r\n.cxx\r\n*.jks\r\n*.keystore\r\n", f);
    fclose(f);
    Print(C_GRAY, "Created default Android .gitignore (build output, local.properties, keystores)\n");
}

// init (if needed) -> remote -> branch -> [commit] -> [push]
static bool GitSync(Config& cfg, const str& project, const str& dir, bool doCommit, bool doPush, const str& msgIn) {
    if (!GitAvailable()) return false;
    Print(C_CYAN, "\n== Git: " + project + " ==\n");
    str url = GitGet(cfg, project, "url"), want = GitGet(cfg, project, "branch");

    if (!DirExists(PathJoin(dir, ".git"))) {
        if (GitRun(dir, "init") != 0) return false;
        WriteDefaultGitignore(dir);
        if (want.empty()) want = "main";
        GitRun(dir, "symbolic-ref HEAD " + QuoteArg("refs/heads/" + want));   // works on any git version
    }
    if (!url.empty()) {
        str origin;
        int r = GitRun(dir, "config --get remote.origin.url", &origin);
        origin = Trim(origin);
        if (r != 0 || origin.empty()) { if (GitRun(dir, "remote add origin " + QuoteArg(url)) != 0) return false; }
        else if (origin != url)       { if (GitRun(dir, "remote set-url origin " + QuoteArg(url)) != 0) return false; }
    }
    if (doPush && url.empty() && !GitHasOrigin(dir)) {
        Err("no repo configured for '" + project + "'. Use: gbm " + project + " --repo <url>");
        return false;
    }

    str head, tmp;
    int hr = GitRun(dir, "symbolic-ref --short -q HEAD", &head);
    head = Trim(head);
    if (want.empty()) {
        if (hr != 0) { Err("detached HEAD - set a branch with --branch <name>"); return false; }
        want = head;
    } else if (hr != 0 || head != want) {
        bool hasCommits = GitRun(dir, "rev-parse --verify -q HEAD", &tmp) == 0;
        int r;
        if (!hasCommits) r = GitRun(dir, "symbolic-ref HEAD " + QuoteArg("refs/heads/" + want));
        else if (GitRun(dir, "rev-parse --verify -q " + QuoteArg("refs/heads/" + want), &tmp) == 0)
            r = GitRun(dir, "checkout " + QuoteArg(want));
        else r = GitRun(dir, "checkout -b " + QuoteArg(want));
        if (r != 0) { Err("could not switch to branch '" + want + "'"); return false; }
    }

    if (doCommit) {
        str st;
        GitRun(dir, "status --porcelain", &st);
        if (Trim(st).empty()) Warn("Nothing to commit - working tree clean");
        else {
            if (GitRun(dir, "add -A") != 0) return false;
            str m = Trim(msgIn).empty() ? AutoMessage(project) : msgIn;
            if (GitRun(dir, "commit -m " + QuoteArg(m)) != 0) {
                Err("commit failed (is user.name / user.email configured?)");
                return false;
            }
        }
    }
    if (doPush) {
        if (GitRun(dir, "push -u origin " + QuoteArg(want)) != 0) { Err("push failed"); return false; }
        Good("Pushed to origin/" + want);
    }
    return true;
}

static void GitMenu(Config& cfg, const str& project, const str& dir) {
    int sel = 0;
    for (;;) {
        str url = GitGet(cfg, project, "url"), br = GitGet(cfg, project, "branch");
        str sub = project + "  |  repo: " + (url.empty() ? str("(not set)") : url) +
                  "  |  branch: " + (br.empty() ? str("(current, or main for new repos)") : br);
        strvec items;
        items.push_back("Commit all changes");
        items.push_back("Push");
        items.push_back("Commit and push");
        items.push_back("Show status");
        items.push_back("Set repo URL");
        items.push_back("Set branch");
        items.push_back("Back");
        int k = Menu("Git - " + project, sub, items, sel, NULL, 0);
        if (k < 0 || k == 6) return;
        sel = k;
        if (k <= 2) {
            bool c = (k == 0 || k == 2), p = (k == 1 || k == 2);
            str msg;
            if (c && !PromptLine("Commit message", "Message (empty = auto): ", msg, true)) continue;
            if (p && !EnsureRepoUrl(cfg, project, dir, true)) continue;
            GitSync(cfg, project, dir, c, p, msg);
            Print(C_GRAY, "\nPress any key to continue...");
            WaitKey();
        } else if (k == 3) {
            if (!GitAvailable()) { }
            else if (!DirExists(PathJoin(dir, ".git"))) Warn("Not a git repository yet (commit/push will create it).");
            else GitRun(dir, "status -sb");
            Print(C_GRAY, "\nPress any key to continue...");
            WaitKey();
        } else if (k == 4) {
            str u;
            if (PromptLine("Repo URL for " + project, "URL (e.g. https://github.com/me/app.git): ", u)) {
                cfg[GitKey(project, "url")] = u; SaveConfig(cfg);
            }
        } else if (k == 5) {
            str b;
            if (PromptLine("Branch for " + project, "Branch name (e.g. main): ", b)) {
                cfg[GitKey(project, "branch")] = b; SaveConfig(cfg);
            }
        }
    }
}

static bool OwnsConsole() {
    PFN_GCPL f = (PFN_GCPL)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetConsoleProcessList");
    if (!f) return false;
    DWORD ids[4];
    return f(ids, 4) == 1;       // only we are attached: window will vanish on exit (e.g. Win+R)
}

// ---------------------------------------------------------------- main
static int RealMain(int argc, char** argv) {
    InitConsole();
    SetConsoleCtrlHandler(CtrlHandler, TRUE);

    Opts o;
    if (!ParseArgs(argc, argv, o)) return 2;
    if (o.help) { Usage(); return 0; }

    Config cfg;
    LoadConfig(cfg);

    // invoked through an alias (exe in bin dir or registered in config)?
    str exeName = Lower(BaseName(argc > 0 ? argv[0] : "gbm"));
    if (EndsWith(exeName, ".exe")) exeName = exeName.substr(0, exeName.size() - 4);
    if (o.app.empty() && !exeName.empty() && exeName != "gbm" &&
        (InBinDir(SelfPath()) || cfg.find("alias." + exeName) != cfg.end()))
        o.app = exeName;

    strvec out;
    if (o.setup)       { bool ok = DoInstall(cfg, out);   PrintLines(out); return ok ? 0 : 1; }
    if (o.uninstall)   { bool ok = DoUninstall(cfg, out); PrintLines(out); return ok ? 0 : 1; }
    if (o.updateLinks) { bool ok = DoUpdate(cfg, out);    PrintLines(out); return ok ? 0 : 1; }
    if (o.listLinks)   { ListLinks(cfg, out);             PrintLines(out); return 0; }
    if (!o.unlink.empty()) { bool ok = DoRemoveAlias(cfg, o.unlink, out); PrintLines(out); return ok ? 0 : 1; }

    bool moved = false;   // gbm.exe no longer where the links were made from?
    if (CfgGet(cfg, "installed") == "1") {
        str run = RunningExe();
        if (!InBinDir(run) && Lower(run) != Lower(CfgGet(cfg, "exe"))) moved = true;
    }

    str root = o.root;
    if (root.empty()) root = EnvVar("GBM_ROOT");
    if (root.empty()) root = CfgGet(cfg, "root");
    if (root.empty()) root = PathJoin(HomeDir(), "AndroidStudioProjects");
    while (root.size() > 3 && (root[root.size() - 1] == '\\' || root[root.size() - 1] == '/')) root.resize(root.size() - 1);
    if (!o.root.empty()) { cfg["root"] = root; SaveConfig(cfg); }

    strvec projects;
    if (DirExists(root)) {
        projects = ScanProjects(root, true);
        if (projects.empty()) projects = ScanProjects(root, false);
    }

    if (!o.link.empty()) {
        str pinned;
        if (!o.linkProject.empty()) {
            if (projects.empty()) { Err("cannot read projects in " + root); return 1; }
            pinned = ResolveProject(projects, o.linkProject, cfg);
            if (pinned.empty()) return 1;
        }
        bool ok = DoAddAlias(cfg, o.link, pinned, out);
        PrintLines(out);
        return ok ? 0 : 1;
    }
    if (o.settings) {
        if (!Interactive()) { Err("--settings needs an interactive console"); return 2; }
        SettingsMenu(cfg, projects);
        return 0;
    }

    if (!DirExists(root)) {
        Err("projects folder not found: " + root + "  (use --root <dir>)");
        return 1;
    }
    if (o.list) {
        if (projects.empty()) { Warn("no projects found in " + root); return 0; }
        for (size_t i = 0; i < projects.size(); ++i) puts(projects[i].c_str());
        return 0;
    }
    if (projects.empty()) { Err("no project folders in " + root + "  (use --root <dir> or --settings)"); return 1; }

    // ---- choose project
    str project;
    str lastProject = CfgGet(cfg, "project");
    bool needMenus = false, menuShown = false;
    if (!o.app.empty()) {
        project = ResolveProject(projects, o.app, cfg);
        if (project.empty()) return 1;
    } else if (o.last) {
        project = lastProject;
        if (project.empty() || !DirExists(PathJoin(root, project))) { Err("no valid last project saved yet"); return 1; }
    } else {
        if (!Interactive()) { Err("no project given and no interactive console. See --help"); return 2; }
        strvec labels = projects;
        int sel = 0;
        for (size_t i = 0; i < projects.size(); ++i)
            if (projects[i] == lastProject) { labels[i] += "   (last used)"; sel = (int)i; }
        labels.push_back("[Settings]  command links / PATH / update");
        str sub = "Projects in " + root;
        if (moved) sub += "   ! gbm.exe moved: Settings > Update links";
        menuShown = true;
        for (;;) {
            int k = Menu("GBM - Gradle Build Manager", sub, labels, sel, NULL, 0, true);
            if (k < 0) return 0;
            if (k == (int)projects.size()) { SettingsMenu(cfg, projects); sel = k; continue; }
            project = projects[k];
            break;
        }
    }
    str projectDir = PathJoin(root, project);
    if (moved && !menuShown) Warn("gbm.exe has moved since the links were made - run: gbm --update-links");

    // ---- git configuration flags
    {
        bool changed = false;
        if (!o.repo.empty())   { cfg[GitKey(project, "url")] = o.repo;       changed = true; Good("Repo for " + project + ": " + o.repo); }
        if (!o.branch.empty()) { cfg[GitKey(project, "branch")] = o.branch;  changed = true; Good("Branch for " + project + ": " + o.branch); }
        if (changed) SaveConfig(cfg);
        if (o.gitStatus) {
            if (!GitAvailable()) return 1;
            if (!DirExists(PathJoin(projectDir, ".git"))) Warn("Not a git repository yet.");
            else GitRun(projectDir, "status -sb");
        }
        bool otherAction = o.debug || o.release || o.aab || o.clean || o.last || o.commit || o.push;
        if ((changed || o.gitStatus) && !otherAction) return 0;
    }

    // ---- presets
    strvec presets;
    if (o.debug) presets.push_back("debug");
    if (o.release) presets.push_back("release");
    if (o.aab) presets.push_back("aab");
    bool cleanFirst = o.clean;
    bool doInstall = o.install, doOpen = o.open;
    bool doCommit = o.commit, doPush = o.push;
    str commitMsg = o.message;
    bool cleanOnly = false;
    str flavor = o.flavor;
    strvec flavors = DetectFlavors(projectDir);

    if (!flavor.empty()) {
        for (size_t i = 0; i < flavors.size(); ++i) if (Lower(flavors[i]) == Lower(flavor)) flavor = flavors[i];
    }

    if (presets.empty() && o.last) {
        str saved = ProjGet(cfg, project, "preset");
        if (saved.empty() && !o.clean) { Err("no last preset saved yet"); return 1; }
        size_t p = 0;
        while (p <= saved.size() && !saved.empty()) {
            size_t e = saved.find(',', p);
            if (e == str::npos) e = saved.size();
            str t = saved.substr(p, e - p);
            if (t == "clean") cleanOnly = true; else if (!t.empty()) presets.push_back(t);
            p = e + 1;
        }
        if (flavor.empty()) flavor = ProjGet(cfg, project, "flavor");
    }
    if (presets.empty() && o.clean) cleanOnly = true;

    bool gitOnly = (doCommit || doPush) && presets.empty() && !cleanOnly;
    if (gitOnly) {
        if (doPush && !EnsureRepoUrl(cfg, project, projectDir, true)) {
            Err("no repo configured for '" + project + "'. Use: gbm " + project + " --repo <url>");
            return 1;
        }
        return GitSync(cfg, project, projectDir, doCommit, doPush, commitMsg) ? 0 : 1;
    }

    needMenus = presets.empty() && !cleanOnly;
    if (needMenus) {
        if (!Interactive()) { Err("no build flag given (-d, -r, -b, -c, -g, -p). See --help"); return 2; }
        strvec acts;
        acts.push_back("Debug APK");
        acts.push_back("Release APK");
        acts.push_back("Release AAB (bundle)");
        acts.push_back("Clean only");
        acts.push_back("Git: commit / push / repo settings...");
        str lastPreset = ProjGet(cfg, project, "preset");
        int sel = lastPreset == "release" ? 1 : lastPreset == "aab" ? 2 : lastPreset == "clean" ? 3 : 0;
        Toggle tg[5] = {
            { 'c', "Clean", &cleanFirst },
            { 'i', "Install", &doInstall },
            { 'o', "Open", &doOpen },
            { 'g', "Commit", &doCommit },
            { 'p', "Push", &doPush }
        };
        int k;
        for (;;) {
            k = Menu("Choose action", project, acts, sel, tg, 5);
            if (k < 0) return 0;
            if (k == 4) { GitMenu(cfg, project, projectDir); sel = 4; continue; }
            break;
        }
        if (k == 0) presets.push_back("debug");
        else if (k == 1) presets.push_back("release");
        else if (k == 2) presets.push_back("aab");
        else cleanOnly = true;

        if (!cleanOnly && flavor.empty() && !flavors.empty()) {
            strvec fl; fl.push_back("(no flavor / all)");
            int fsel = 0;
            for (size_t i = 0; i < flavors.size(); ++i) {
                fl.push_back(flavors[i]);
                if (flavors[i] == ProjGet(cfg, project, "flavor")) fsel = (int)i + 1;
            }
            int f = Menu(project, "Select a product flavor", fl, fsel, NULL, 0);
            if (f < 0) return 0;
            flavor = f == 0 ? str("") : flavors[f - 1];
        }
        if (doPush && !EnsureRepoUrl(cfg, project, projectDir, true)) { Err("push needs a repo URL (use --repo <url>)"); return 1; }
        if (doCommit && commitMsg.empty()) {
            str m;
            if (!PromptLine("Commit message", "Message (empty = auto): ", m, true)) return 0;
            commitMsg = m;
        }
    }

    // ---- pre-flight checks before spending time building
    if (!o.dry) {
        if ((doCommit || doPush) && !GitAvailable()) return 1;
        if (doPush && !EnsureRepoUrl(cfg, project, projectDir, needMenus)) {
            Err("no repo configured for '" + project + "'. Use: gbm " + project + " --repo <url>");
            return 1;
        }
        if (doInstall) {
            char adbBuf[MAX_PATH];
            if (!SearchPathA(NULL, "adb", ".exe", MAX_PATH, adbBuf, NULL)) {
                Err("adb.exe not found in PATH (install Android platform-tools)");
                return 1;
            }
        }
    }

    // ---- build the gradle task list
    strvec tasks;
    if (cleanFirst || cleanOnly) tasks.push_back("clean");
    str F = Capitalize(flavor);
    for (size_t i = 0; i < presets.size(); ++i) {
        if (presets[i] == "debug") tasks.push_back("assemble" + F + "Debug");
        else if (presets[i] == "release") tasks.push_back("assemble" + F + "Release");
        else if (presets[i] == "aab") tasks.push_back("bundle" + F + "Release");
    }
    if (tasks.empty()) { Err("nothing to do"); return 2; }

    bool hasWrapper = FileExists(PathJoin(projectDir, "gradlew.bat"));
    str gradleExe = hasWrapper ? ".\\gradlew.bat" : "gradle";
    str gradleCmd = "\"" + gradleExe + "\" " + JoinVec(tasks, " ");
    for (size_t i = 0; i < o.gradleArgs.size(); ++i) {
        str ga = o.gradleArgs[i];
        if (ga.find_first_of(" \t\"") != str::npos) ga = QuoteArg(ga);
        gradleCmd += " " + ga;
    }

    // ---- remember (global + per-project)
    str savedPreset = cleanOnly ? str("clean") : JoinVec(presets, ",");
    cfg["root"] = root;
    cfg["project"] = project;
    cfg["preset"] = savedPreset;
    cfg["flavor"] = flavor;
    cfg[ProjKey("project", project, "preset")] = savedPreset;
    cfg[ProjKey("project", project, "flavor")] = flavor;
    SaveConfig(cfg);

    if (o.dry) {
        puts(("cd /d \"" + projectDir + "\" && " + gradleCmd).c_str());
        return 0;
    }

    Print(C_CYAN, "Project : " + project + "\n");
    if (!flavor.empty()) Print(C_CYAN, "Flavor  : " + flavor + "\n");
    Print(C_CYAN, "Command : " + gradleCmd + "\n");
    if (!hasWrapper) Warn("gradlew.bat not found, falling back to 'gradle' from PATH");
    puts("");

    char oldTitle[256]; oldTitle[0] = 0;
    if (g_outIsConsole) {
        GetConsoleTitleA(oldTitle, sizeof(oldTitle));
        str t = "GBM: " + project + " (" + JoinVec(tasks, " ") + ")";
        SetConsoleTitleA(t.c_str());
    }
    DWORD t0 = GetTickCount();
    int code = RunShell(projectDir, gradleCmd);
    double secs = (double)(GetTickCount() - t0) / 1000.0;
    if (g_outIsConsole && oldTitle[0]) SetConsoleTitleA(oldTitle);

    puts("");
    if (code != 0) {
        if (code == 130) Warn("Interrupted after " + Num1(secs) + " s");
        else Err("build FAILED (exit code " + IntStr(code) + ") after " + Num1(secs) + " s");
        return code < 0 ? 1 : code;
    }

    Good("BUILD OK in " + Num1(secs) + " s");
    str firstApk, firstAny;
    for (size_t i = 0; i < presets.size(); ++i) {
        Found f = FindOutput(projectDir, presets[i], flavor);
        if (!f.ok) { Warn("  [" + presets[i] + "] output file not found under app\\build\\outputs"); continue; }
        Print(C_GRAY, "  " + f.path + "  (" + HumanSize(f.size) + ")\n");
        if (firstAny.empty()) firstAny = f.path;
        if (firstApk.empty() && presets[i] != "aab") firstApk = f.path;
    }

    int rc = 0;
    if (doInstall) {
        if (firstApk.empty()) Warn("install skipped: no APK was produced");
        else {
            Print(C_CYAN, "\nInstalling " + BaseName(firstApk) + " via adb...\n");
            int ic = RunShell("", "adb install -r \"" + firstApk + "\"");
            if (ic != 0) { Err("adb install failed"); rc = ic < 0 ? 1 : ic; }
        }
    }
    if (doOpen) {
        str exArgs = !firstAny.empty()
            ? "explorer.exe /select,\"" + firstAny + "\""
            : "explorer.exe \"" + PathJoin(PathJoin(PathJoin(projectDir, "app"), "build"), "outputs") + "\"";
        std::vector<char> eb(exArgs.begin(), exArgs.end());
        eb.push_back(0);
        STARTUPINFOA esi; ZeroMemory(&esi, sizeof(esi)); esi.cb = sizeof(esi);
        PROCESS_INFORMATION epi; ZeroMemory(&epi, sizeof(epi));
        if (CreateProcessA(NULL, &eb[0], NULL, NULL, FALSE, 0, NULL, NULL, &esi, &epi)) {
            CloseHandle(epi.hThread);
            CloseHandle(epi.hProcess);
        }
    }
    if (doCommit || doPush) {
        puts("");
        if (!GitSync(cfg, project, projectDir, doCommit, doPush, commitMsg) && rc == 0) rc = 1;
    }
    return rc;
}

static void SetWindowIcon() {
    HWND hwnd = GetConsoleWindow();
    if (!hwnd) return;
    HINSTANCE hInst = GetModuleHandleA(NULL);
    HICON hSmall = (HICON)LoadImageA(hInst, "IDI_ICON1", IMAGE_ICON,
                                     GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    HICON hBig = (HICON)LoadImageA(hInst, "IDI_ICON1", IMAGE_ICON,
                                   GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    if (hSmall) SendMessageA(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hSmall);
    if (hBig)   SendMessageA(hwnd, WM_SETICON, ICON_BIG, (LPARAM)hBig);
}

static bool MaybeRelaunchInConhost(int argc, char** argv) {
    if (!EnvVar("GBM_CONHOST").empty()) return false;
    if (EnvVar("WT_SESSION").empty()) return false;
    if (!OwnsConsole()) return false;

    str cmd = "conhost.exe " + QuoteArg(SelfPath());
    for (int i = 1; i < argc; ++i) cmd += " " + QuoteArg(argv[i]);
    std::vector<char> buf(cmd.begin(), cmd.end());
    buf.push_back(0);

    SetEnvironmentVariableA("GBM_CONHOST", "1");
    STARTUPINFOA si; ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi; ZeroMemory(&pi, sizeof(pi));
    BOOL ok = CreateProcessA(NULL, &buf[0], NULL, NULL, FALSE,
                             DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                             NULL, NULL, &si, &pi);
    if (!ok) {
        SetEnvironmentVariableA("GBM_CONHOST", NULL);
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

int main(int argc, char** argv) {
    if (MaybeRelaunchInConhost(argc, argv)) return 0;
    SetWindowIcon();
    int rc = RealMain(argc, argv);
    // Started from Win+R / Explorer: we own the console window, keep it open so output can be read.
    if (g_printed && g_inIsConsole && g_outIsConsole && OwnsConsole()) {
        Print(C_GRAY, "\nPress any key to close...");
        SetConsoleMode(g_hIn, ENABLE_PROCESSED_INPUT | ENABLE_EXTENDED_FLAGS);
        WaitKey();
    }
    return rc;
}
