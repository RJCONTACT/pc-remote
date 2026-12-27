/* Games: which ones are installed, which one is running, and turning the phone into a controller.
 * Included by pcremote.c, after the encryption and before handle().
 *
 * Figma analogy: the list below is a component library, and the phone's drawer shows an Instance of each game.
 *
 * Nothing here is sent to a phone that hasn't asked (message 'L'), because older phone apps wouldn't understand it. */
#include <cfgmgr32.h>
#include <winioctl.h>
#include <math.h>

typedef struct { char id[140]; WCHAR name[100], dir[MAX_PATH], exe[MAX_PATH], open[420]; } Game;
#define MAXGAMES 300
static Game *games;                    /* only the library thread changes these; others read under lock */
static int ngames;
static SOCKET knows = INVALID_SOCKET;  /* the phone that asked for games; protected by txlock */
static volatile LONG want;             /* 1 = the list, 2 = the pictures */
static HANDLE libEvent;

/* ---------- Finding installed games ---------- */
static void wide(const char *s, WCHAR *out, int n) { if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, out, n)) out[n - 1] = 0; }
static void narrow(const WCHAR *s, char *out, int n) { if (!WideCharToMultiByte(CP_UTF8, 0, s, -1, out, n, NULL, NULL)) out[n - 1] = 0; }
static char *slurp(const WCHAR *path) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFileSize(f, NULL), got = 0; char *b = NULL;
    if (n < 4000000 && (b = malloc(n + 1))) { if (!ReadFile(f, b, n, &got, NULL)) got = 0; b[got] = 0; }
    CloseHandle(f);
    return b;
}
/* Reads the text after "key", in Steam's and Epic's files. Returns where it stopped, or NULL. */
static const char *value(const char *t, const char *key, char *out, int n) {
    char q[64]; int i = 0;
    out[0] = 0;
    snprintf(q, sizeof q, "\"%s\"", key);
    if (!t || !(t = strstr(t, q))) return NULL;
    t += strlen(q);
    while (*t == ' ' || *t == '\t' || *t == ':' || *t == '\r' || *t == '\n') t++;
    if (*t++ != '"') return NULL;
    while (*t && *t != '"' && i < n - 4) {
        if (*t == '\\' && t[1] == 'u') {
            unsigned c = 0; WCHAR w[2] = {0};
            if (sscanf(t + 2, "%4x", &c) == 1 && strlen(t) > 6) { w[0] = (WCHAR)c; t += 6; i += max(0, WideCharToMultiByte(CP_UTF8, 0, w, 1, out + i, n - i - 1, NULL, NULL)); continue; }
        }
        if (*t == '\\' && t[1]) t++;
        out[i++] = *t++;
    }
    out[i] = 0;
    return t;
}
static void tidy(WCHAR *p) {
    int n = 0;
    for (; p[n]; n++) if (p[n] == '/') p[n] = '\\';
    while (n > 3 && p[n - 1] == '\\') p[--n] = 0;
}
static int inside(const WCHAR *path, const WCHAR *dir) {
    size_t n = wcslen(dir);
    return n > 3 && !_wcsnicmp(path, dir, n) && path[n] == '\\';
}
static Game *add_game(Game *g, int *n, const char *id, const WCHAR *name, const WCHAR *dir) {
    if (*n >= MAXGAMES || !name[0] || !dir[0]) return NULL;
    Game *x = &g[*n];
    memset(x, 0, sizeof *x);
    lstrcpynA(x->id, id, sizeof x->id); lstrcpynW(x->name, name, 100); lstrcpynW(x->dir, dir, MAX_PATH);
    tidy(x->dir);
    DWORD a = GetFileAttributesW(x->dir);
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return NULL;   /* uninstalled, or that drive is unplugged */
    for (int i = 0; i < *n; i++) if (!_wcsicmp(g[i].dir, x->dir)) return NULL;
    for (WCHAR *p = x->name; *p; p++) if (*p < 32) *p = ' ';
    (*n)++;
    return x;
}
static void steam_games(Game *g, int *n) {
    /* Things Steam installs that aren't games: shared files, SteamVR, Wallpaper Engine, Blender, Lossless Scaling */
    static const char *not[] = {"228980", "250820", "431960", "365670", "993090", NULL};
    WCHAR root[MAX_PATH], p[MAX_PATH * 2], lib[MAX_PATH], w[MAX_PATH]; DWORD sz = sizeof root; char v[600];
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, NULL, root, &sz)) return;
    swprintf(p, MAX_PATH * 2, L"%ls\\steamapps\\libraryfolders.vdf", root);
    char *t = slurp(p);
    for (const char *at = t; (at = value(at, "path", v, sizeof v));) {
        wide(v, lib, MAX_PATH); tidy(lib);
        swprintf(p, MAX_PATH * 2, L"%ls\\steamapps\\appmanifest_*.acf", lib);
        WIN32_FIND_DATAW f; HANDLE h = FindFirstFileW(p, &f);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            char id[32], full[40], name[300], dir[300]; int skip = 0;
            swprintf(p, MAX_PATH * 2, L"%ls\\steamapps\\%ls", lib, f.cFileName);
            char *m = slurp(p);
            if (value(m, "appid", id, 24) && value(m, "name", name, sizeof name) && value(m, "installdir", dir, sizeof dir)) {
                for (int i = 0; not[i]; i++) skip |= !strcmp(id, not[i]);
                skip |= !strncmp(name, "Proton ", 7) || !strncmp(name, "Steam Linux Runtime", 19) || strspn(id, "0123456789") != strlen(id);
                WCHAR wn[300], wd[300]; wide(name, wn, 300); wide(dir, wd, 300);
                swprintf(p, MAX_PATH * 2, L"%ls\\steamapps\\common\\%ls", lib, wd);
                snprintf(full, sizeof full, "s%s", id);
                Game *x = skip ? NULL : add_game(g, n, full, wn, p);
                if (x) { wide(id, w, MAX_PATH); swprintf(x->open, 420, L"steam://rungameid/%ls", w); }
            }
            free(m);
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    free(t);
}
static void epic_games(Game *g, int *n) {
    WCHAR root[MAX_PATH], p[MAX_PATH * 2];
    if (!GetEnvironmentVariableW(L"ProgramData", root, MAX_PATH)) return;
    swprintf(p, MAX_PATH * 2, L"%ls\\Epic\\EpicGamesLauncher\\Data\\Manifests\\*.item", root);
    WIN32_FIND_DATAW f; HANDLE h = FindFirstFileW(p, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        char name[300], dir[600], exe[300], app[100], ns[100], cat[100], id[140];
        swprintf(p, MAX_PATH * 2, L"%ls\\Epic\\EpicGamesLauncher\\Data\\Manifests\\%ls", root, f.cFileName);
        char *t = slurp(p);
        value(t, "LaunchExecutable", exe, sizeof exe); value(t, "CatalogNamespace", ns, sizeof ns); value(t, "CatalogItemId", cat, sizeof cat);
        if (t && strstr(t, "\"games\"") && exe[0] && value(t, "DisplayName", name, sizeof name) &&
            value(t, "InstallLocation", dir, sizeof dir) && value(t, "AppName", app, sizeof app)) {
            WCHAR wn[300], wd[600], w[300];
            wide(name, wn, 300); wide(dir, wd, 600); snprintf(id, sizeof id, "e%s", app);
            Game *x = add_game(g, n, id, wn, wd);
            if (x) {
                wide(exe, w, 300); swprintf(x->exe, MAX_PATH, L"%ls\\%ls", x->dir, w); tidy(x->exe);
                swprintf(x->open, 420, L"com.epicgames.launcher://apps/%hs%%3A%hs%%3A%hs?action=launch&silent=true", ns, cat, app);
            }
        }
        free(t);
    } while (FindNextFileW(h, &f));
    FindClose(h);
}
static int reg_text(HKEY k, const WCHAR *sub, const WCHAR *name, WCHAR *out, int n) {
    DWORD sz = n * sizeof(WCHAR);
    out[0] = 0;
    return !RegGetValueW(k, sub, name, RRF_RT_REG_SZ, NULL, out, &sz) && out[0];
}
static void registry_games(Game *g, int *n) {
    WCHAR k[260], dir[MAX_PATH], name[200], exe[MAX_PATH], w[200]; char id[140]; HKEY h; DWORD c;
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Ubisoft\\Launcher\\Installs", 0, KEY_READ, &h)) {
        for (DWORD i = 0; c = 260, !RegEnumKeyExW(h, i, k, &c, NULL, NULL, NULL, NULL); i++) {
            if (!reg_text(h, k, L"InstallDir", dir, MAX_PATH)) continue;
            tidy(dir); const WCHAR *last = wcsrchr(dir, '\\');
            narrow(k, id + 1, sizeof id - 1); id[0] = 'u';
            Game *x = add_game(g, n, id, last ? last + 1 : dir, dir);
            if (x) swprintf(x->open, 420, L"uplay://launch/%ls/0", k);
        }
        RegCloseKey(h);
    }
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\GOG.com\\Games", 0, KEY_READ, &h)) {
        for (DWORD i = 0; c = 260, !RegEnumKeyExW(h, i, k, &c, NULL, NULL, NULL, NULL); i++) {
            if (reg_text(h, k, L"dependsOn", w, 200) || !reg_text(h, k, L"path", dir, MAX_PATH) ||   /* dependsOn = extra content */
                !reg_text(h, k, L"gameName", name, 200) || !reg_text(h, k, L"exe", exe, MAX_PATH)) continue;
            narrow(k, id + 1, sizeof id - 1); id[0] = 'g';
            Game *x = add_game(g, n, id, name, dir);
            if (x) { lstrcpynW(x->exe, exe, MAX_PATH); lstrcpynW(x->open, exe, 420); }
        }
        RegCloseKey(h);
    }
}
/* Windows keeps its own list of games it has seen running. It finds games from anywhere else, and the right program inside a folder. */
static void windows_games(Game *g, int *n) {
    WCHAR k[260], exe[MAX_PATH], dir[MAX_PATH], name[200]; char id[140]; HKEY h; DWORD c;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"System\\GameConfigStore\\Children", 0, KEY_READ, &h)) return;
    for (DWORD i = 0; c = 260, !RegEnumKeyExW(h, i, k, &c, NULL, NULL, NULL, NULL); i++) {
        if (!reg_text(h, k, L"MatchedExeFullPath", exe, MAX_PATH) || GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) continue;
        int known = 0;
        for (int j = 0; j < *n; j++) if (inside(exe, g[j].dir)) { known = 1; if (!g[j].exe[0]) lstrcpyW(g[j].exe, exe); }
        if (known || wcsstr(exe, L"\\steamapps\\")) continue;     /* Steam's own list already said what is a game */
        lstrcpyW(dir, exe); WCHAR *s = wcsrchr(dir, '\\'); if (!s) continue;
        lstrcpynW(name, s + 1, 200); *s = 0;
        if ((s = wcsrchr(name, '.'))) *s = 0;
        narrow(k, id + 1, sizeof id - 1); id[0] = 'w';
        Game *x = add_game(g, n, id, name, dir);
        if (x) { lstrcpyW(x->exe, exe); lstrcpyW(x->open, exe); }
    }
    RegCloseKey(h);
}
static int by_name(const void *a, const void *b) {
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS, ((const Game *)a)->name, -1, ((const Game *)b)->name, -1, NULL, NULL, 0) - 2;
}
static void find_games(void) {
    Game *g = malloc(MAXGAMES * sizeof *g), *old; int n = 0;
    if (!g) return;
    steam_games(g, &n); epic_games(g, &n); registry_games(g, &n); windows_games(g, &n);
    qsort(g, n, sizeof *g, by_name);
    EnterCriticalSection(&lock);
    old = games; games = g; ngames = n;
    LeaveCriticalSection(&lock);
    free(old);
}

/* ---------- Pictures: each game's own icon, as a PNG ---------- */
static void biggest_exe(const WCHAR *dir, int deep, int *left, ULONGLONG *size, WCHAR *out) {
    static const WCHAR *not[] = {L"crash", L"unins", L"setup", L"redist", L"install", L"helper", L"report", L"cef", L"webview", NULL};
    WCHAR p[MAX_PATH * 2], low[MAX_PATH]; WIN32_FIND_DATAW f;
    swprintf(p, MAX_PATH * 2, L"%ls\\*", dir);
    HANDLE h = FindFirstFileExW(p, FindExInfoBasic, &f, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (f.cFileName[0] == '.' || --*left < 0) continue;
        if (lstrlenW(dir) + lstrlenW(f.cFileName) + 2 >= MAX_PATH) continue;
        swprintf(p, MAX_PATH * 2, L"%ls\\%ls", dir, f.cFileName);
        lstrcpynW(low, f.cFileName, MAX_PATH); CharLowerW(low);
        int skip = 0; for (int i = 0; not[i]; i++) skip |= !!wcsstr(low, not[i]);
        if (skip) continue;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (deep) biggest_exe(p, deep - 1, left, size, out); continue; }
        size_t n = wcslen(low); ULONGLONG s = (ULONGLONG)f.nFileSizeHigh << 32 | f.nFileSizeLow;
        if (n > 4 && !wcscmp(low + n - 4, L".exe") && s > *size) { *size = s; lstrcpyW(out, p); }
    } while (FindNextFileW(h, &f));
    FindClose(h);
}
int WINAPI GdipCreateBitmapFromScan0(int, int, int, int, BYTE *, void **);
int WINAPI GdipSaveImageToStream(void *, IStream *, const CLSID *, const void *);
int WINAPI GdipDisposeImage(void *);
static DWORD *icon_on(HICON ic, int side, DWORD back) {
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), side, -side, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0}}};
    void *px = NULL; HDC d = CreateCompatibleDC(NULL); DWORD *copy = malloc(side * side * 4);
    HBITMAP b = CreateDIBSection(d, &bi, DIB_RGB_COLORS, &px, NULL, 0);
    if (b && px && copy) {
        HGDIOBJ o = SelectObject(d, b);
        for (int i = 0; i < side * side; i++) ((DWORD *)px)[i] = back;
        DrawIconEx(d, 0, 0, ic, side, side, 0, NULL, DI_NORMAL); GdiFlush();
        memcpy(copy, px, side * side * 4);
        SelectObject(d, o);
    } else { free(copy); copy = NULL; }
    if (b) DeleteObject(b);
    DeleteDC(d);
    return copy;
}
/* Returns the PNG's size, 0 if the program has no icon */
static int icon_png(const WCHAR *exe, int SIDE, BYTE *out, int room) {
    static const CLSID png = {0x557CF406, 0x1A04, 0x11D3, {0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E}};
    
    HICON ic = NULL; UINT id; int n = 0;
    if (PrivateExtractIconsW(exe, 0, SIDE, SIDE, &ic, &id, 1, 0) != 1 || !ic) return 0;
    DWORD *a = icon_on(ic, SIDE, 0), *w = icon_on(ic, SIDE, 0x00FFFFFF);
    DestroyIcon(ic);
    if (a && w) {
        int alpha = 0;
        for (int i = 0; i < SIDE * SIDE; i++) alpha |= a[i] >> 24;
        if (!alpha) for (int i = 0; i < SIDE * SIDE; i++)        /* old icons have no transparency: compare it on black and on white */
            a[i] = (a[i] & 0xFFFFFF) | (DWORD)(255 - clampi((int)(w[i] & 255) - (int)(a[i] & 255), 0, 255)) << 24;
        void *img = NULL; IStream *s = NULL; STATSTG st; LARGE_INTEGER z = {{0}}; ULONG got = 0;
        if (!GdipCreateBitmapFromScan0(SIDE, SIDE, SIDE * 4, 0xE200B /* 32bpp, premultiplied */, (BYTE *)a, &img) &&
            !CreateStreamOnHGlobal(NULL, TRUE, &s) && !GdipSaveImageToStream(img, s, &png, NULL) &&
            !IStream_Stat(s, &st, STATFLAG_NONAME) && st.cbSize.QuadPart <= (ULONGLONG)room) {
            IStream_Seek(s, z, STREAM_SEEK_SET, NULL); IStream_Read(s, out, (ULONG)room, &got); n = (int)got;
        }
        if (s) IStream_Release(s);
        if (img) GdipDisposeImage(img);
    }
    free(a); free(w);
    return n;
}
static int base64(const BYTE *b, int n, char *out) {
    static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o = out;
    for (int i = 0; i < n; i += 3) {
        unsigned v = b[i] << 16 | (i + 1 < n ? b[i + 1] << 8 : 0) | (i + 2 < n ? b[i + 2] : 0);
        *o++ = set[v >> 18]; *o++ = set[v >> 12 & 63]; *o++ = i + 1 < n ? set[v >> 6 & 63] : '='; *o++ = i + 2 < n ? set[v & 63] : '=';
    }
    return (int)(o - out);
}

/* ---------- Telling the phone ---------- */
static int tell(const char *msg, int len) {
    EnterCriticalSection(&txlock);
    int ok = activeTx && knows == active && send_frame(active, activeTx, msg, len);
    LeaveCriticalSection(&txlock);
    return ok;
}
static int listening(void) {
    EnterCriticalSection(&txlock);
    int r = activeTx && knows == active;
    LeaveCriticalSection(&txlock);
    return r;
}
static HANDLE vigem_open(void);
static void pad_upgrade(void);
static void send_list(void) {
    char *b = malloc(60000), name[320]; int n;
    if (!b) return;
    HANDLE v = vigem_open();                       /* is the controller driver there? */
    n = sprintf(b, "L\t%d", v != INVALID_HANDLE_VALUE);
    if (v != INVALID_HANDLE_VALUE) { CloseHandle(v); pad_upgrade(); }
    for (int i = 0; i < ngames && n < 59000; i++) { narrow(games[i].name, name, sizeof name); n += sprintf(b + n, "\t%s\t%s", games[i].id, name); }
    tell(b, n);
    free(b);
}
static void send_pictures(void) {
    BYTE *png = malloc(44000); char *b = malloc(60000);
    for (int i = 0; png && b && i < ngames; i++) {
        Game *g = &games[i]; int left = 6000; ULONGLONG size = 0;
        if (!g->exe[0]) biggest_exe(g->dir, 5, &left, &size, g->exe);
        int n = 0;
        for (int side = 144; g->exe[0] && !n && side >= 72; side /= 2) n = icon_png(g->exe, side, png, 44000);
        if (!n) continue;                          /* the phone draws the first letter instead */
        int k = sprintf(b, "I\t%s\t", g->id);
        if (!tell(b, k + base64(png, n, b + k))) break;
    }
    free(png); free(b);
}

/* ---------- Which game is being played ----------
 * Looks only at the window in front, once every two seconds, and only while a phone that knows about games is connected. */
static char playing[140]; static DWORD playPid; static HWND playWin; static int gone;
static void send_playing(void) {
    char b[600], name[320] = "";
    for (int i = 0; i < ngames; i++) if (!strcmp(games[i].id, playing)) narrow(games[i].name, name, sizeof name);
    tell(b, sprintf(b, "Q\t%s\t%s", playing, name));
}
static void look_for_game(void) {
    WCHAR p[MAX_PATH]; DWORD pid = 0, n = MAX_PATH, code = 0; const char *now = "";
    HWND f = GetForegroundWindow();
    if (f) GetWindowThreadProcessId(f, &pid);
    HANDLE h = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : NULL;
    if (h) {
        if (QueryFullProcessImageNameW(h, 0, p, &n)) for (int i = 0; i < ngames; i++) if (inside(p, games[i].dir)) now = games[i].id;
        CloseHandle(h);
    }
    if (now[0]) { gone = 0; playPid = pid; playWin = f; if (strcmp(now, playing)) { strcpy(playing, now); send_playing(); } return; }
    if (!playing[0]) return;
    /* Something else is in front. The game counts as closed only when its program has ended, checked twice because launchers hand over. */
    h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, playPid);
    if (h) { if (!GetExitCodeProcess(h, &code)) code = STILL_ACTIVE; CloseHandle(h); if (code == STILL_ACTIVE) { gone = 0; return; } }
    if (++gone >= 3) { gone = 0; playing[0] = 0; send_playing(); }
}
/* The same as Alt+F4, but sent to the game's own window, so nothing else can be closed by mistake. The game may still ask to save. */
static void close_game(void) {
    DWORD pid = 0; HWND w = playWin;
    if (!playing[0] || !IsWindow(w)) return;
    GetWindowThreadProcessId(w, &pid);
    if (pid == playPid) PostMessageW(w, WM_SYSCOMMAND, SC_CLOSE, 0);
}
static DWORD WINAPI library(LPVOID arg) {
    (void)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    for (;;) {
        WaitForSingleObject(libEvent, listening() ? 2000 : INFINITE);
        LONG w = InterlockedExchange(&want, 0);
        if (w & 1) { find_games(); send_list(); if (playing[0]) send_playing(); }
        if (listening()) look_for_game();
        if (w & 2) { if (!games) find_games(); send_pictures(); }
    }
    return 0;
}
static DWORD WINAPI opener(LPVOID arg) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ShellExecuteW(NULL, L"open", arg, NULL, NULL, SW_SHOWNORMAL);
    free(arg);
    CoUninitialize();
    return 0;
}
/* Only ever opens something from our own list, whatever the phone sends. Called under lock. */
static void open_game(const char *id, int len) {
    for (int i = 0; i < ngames; i++) if ((int)strlen(games[i].id) == len && !memcmp(games[i].id, id, len)) {
        WCHAR *w = _wcsdup(games[i].open);
        AllowSetForegroundWindow(ASFW_ANY);
        HANDLE t = w ? CreateThread(NULL, 0, opener, w, 0, NULL) : NULL;
        if (t) CloseHandle(t); else free(w);
        return;
    }
}

/* ---------- Controller ----------
 * With the ViGEmBus driver (github.com/nefarius/ViGEmBus) Windows and every game see a real controller:
 * an Xbox 360 one, or a PlayStation 4 one, which is the newest PlayStation controller the driver can be.
 * Without it the same buttons press keyboard keys and move the mouse, so controller mode still works.
 * Message layouts are from ViGEmClient's BusShared.h (MIT licence). */
typedef struct { WORD b; BYTE lt, rt; short lx, ly, rx, ry; } Pad;         /* the same order as XUSB_REPORT */
typedef struct { ULONG size, serial; } VigHead;
typedef struct { ULONG size, serial; int type; USHORT vid, pid; } VigPlug;
typedef struct { ULONG size, serial; Pad r; } VigXbox;
typedef struct { ULONG size, serial; struct { BYTE lx, ly, rx, ry; USHORT b; BYTE special, lt, rt; } r; } VigPs;
typedef struct { ULONG size, serial; BYTE m[8]; } VigBuzz;                  /* Xbox: big motor, small motor, light. PlayStation: small, big, light's colour */
#define VIG(n) CTL_CODE(FILE_DEVICE_BUS_EXTENDER, 0x801 + (n), METHOD_BUFFERED, FILE_WRITE_DATA)
enum { PAD_TOUCH = 0x0800 };           /* a spare bit in Xbox's own list, used for PlayStation's touchpad button */

static Pad pad;                        /* everything here is protected by lock, except where noted */
static int padWant, padKind, padMode;  /* mode: 0 off, 1 keyboard and mouse, 2 real controller */
static ULONGLONG padUntil;             /* the phone has gone: unplug at this time unless it comes back */
static HANDLE vig = INVALID_HANDLE_VALUE, padEvent;
static ULONG vigSerial;

static int vig_do(HANDLE h, DWORD code, void *p, DWORD n) {
    OVERLAPPED o = {0}; DWORD got;
    o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    int ok = DeviceIoControl(h, code, p, n, p, n, &got, &o);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        ok = GetOverlappedResultEx(h, &o, &got, 2000, FALSE);
        if (!ok) { DWORD e = GetLastError(); if (e == WAIT_TIMEOUT) { CancelIoEx(h, &o); GetOverlappedResult(h, &o, &got, TRUE); } SetLastError(e); }
    }
    DWORD e = GetLastError(); CloseHandle(o.hEvent); SetLastError(e);
    return ok;
}
static HANDLE vigem_open(void) {
    static GUID bus = {0x96E42B22, 0xF5E9, 0x42F8, {0xB0, 0x43, 0xED, 0x0F, 0x93, 0x2F, 0x01, 0x4F}};
    WCHAR l[2048]; HANDLE h = INVALID_HANDLE_VALUE;
    if (CM_Get_Device_Interface_ListW(&bus, NULL, l, 2048, CM_GET_DEVICE_INTERFACE_LIST_PRESENT)) return h;
    for (WCHAR *p = l; *p; p += wcslen(p) + 1) {
        h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL);
        VigHead v = {sizeof v, 1};                 /* here the second number is the version of these messages */
        if (h != INVALID_HANDLE_VALUE && vig_do(h, VIG(2), &v, sizeof v)) return h;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    return h;
}
static void vig_send(void) {
    if (padKind == 0) { VigXbox x = {sizeof x, vigSerial, pad}; x.r.b &= ~PAD_TOUCH; vig_do(vig, VIG(0x201), &x, sizeof x); return; }
    static const BYTE way[16] = {8, 0, 4, 8, 6, 7, 5, 6, 2, 1, 3, 2, 8, 0, 4, 8};     /* up 1, down 2, left 4, right 8 -> clock position */
    static const WORD map[][2] = {{0x1000, 1 << 5}, {0x2000, 1 << 6}, {0x4000, 1 << 4}, {0x8000, 1 << 7}, {0x100, 1 << 8}, {0x200, 1 << 9},
                                  {0x20, 1 << 12}, {0x10, 1 << 13}, {0x40, 1 << 14}, {0x80, 1 << 15}};
    VigPs p; memset(&p, 0, sizeof p);
    p.size = sizeof p; p.serial = vigSerial;
    p.r.lx = (BYTE)((pad.lx + 32768) >> 8); p.r.ly = (BYTE)min(255, (32768 - pad.ly) >> 8);     /* PlayStation counts down as positive */
    p.r.rx = (BYTE)((pad.rx + 32768) >> 8); p.r.ry = (BYTE)min(255, (32768 - pad.ry) >> 8);
    p.r.b = way[pad.b & 15];
    for (int i = 0; i < 10; i++) if (pad.b & map[i][0]) p.r.b |= map[i][1];
    if (pad.lt) p.r.b |= 1 << 10;
    if (pad.rt) p.r.b |= 1 << 11;
    p.r.special = (BYTE)((pad.b & 0x400 ? 1 : 0) | (pad.b & PAD_TOUCH ? 2 : 0));
    p.r.lt = pad.lt; p.r.rt = pad.rt;
    vig_do(vig, VIG(0x202), &p, sizeof p);
}
/* Keyboard and mouse: the keys most games use for each button. The last four are the left stick. */
static const struct { DWORD bit; WORD vk; } PADKEYS[] = {
    {0x1, VK_UP}, {0x2, VK_DOWN}, {0x4, VK_LEFT}, {0x8, VK_RIGHT}, {0x10, VK_ESCAPE}, {0x20, VK_TAB}, {0x40, VK_LSHIFT}, {0x80, 'V'},
    {0x100, 'Q'}, {0x200, 'R'}, {0x1000, VK_SPACE}, {0x2000, VK_LCONTROL}, {0x4000, 'E'}, {0x8000, 'F'},
    {0x10000, 'W'}, {0x20000, 'S'}, {0x40000, 'A'}, {0x80000, 'D'},
};
static DWORD padKeys; static int turning;
static void pad_keys(void) {
    DWORD now = pad.b;
    #define PUSH(v, bit) ((v) > ((padKeys & (bit)) ? 9000 : 13000) ? (bit) : 0)     /* lets go later than it pressed, so it never flickers */
    now |= PUSH(pad.ly, 0x10000) | PUSH(-pad.ly, 0x20000) | PUSH(-pad.lx, 0x40000) | PUSH(pad.lx, 0x80000);
    for (unsigned i = 0; i < sizeof PADKEYS / sizeof *PADKEYS; i++)
        if ((now ^ padKeys) & PADKEYS[i].bit) key(PADKEYS[i].vk, now & PADKEYS[i].bit ? 0 : KEYEVENTF_KEYUP);
    padKeys = now;
    button(1, pad.lt > 60); button(0, pad.rt > 60);
}
static void pad_changed(void) {
    if (padMode == 2) vig_send();
    if (padMode == 1) { pad_keys(); if ((pad.rx || pad.ry) && !turning) SetEvent(padEvent); }
}
/* Lets go of everything. Called under lock, also when the phone disappears. */
static void pad_release(void) { memset(&pad, 0, sizeof pad); pad_changed(); }

/* The driver was installed while the phone was pressing keyboard keys: change to the real controller straight away */
static int padAgain;
static void pad_upgrade(void) {
    EnterCriticalSection(&lock);
    if (padMode == 1 && padWant) { padAgain = 1; SetEvent(padEvent); }
    LeaveCriticalSection(&lock);
}

/* ---------- Rumble ----------
 * The driver answers a waiting question each time the game changes the motors. Four questions wait at once, so a quick
 * "on, off" is never missed. The phone is told at most 33 times a second, and once a second while it lasts: it stops by
 * itself when it hears nothing more. */
static volatile LONG buzzOn;           /* the phone wants rumble; it asks again each time it connects */
static HANDLE buzzStop, buzzThread;
static DWORD WINAPI buzzer(LPVOID arg) {
    enum { RING = 4, CODES = 0x200 };
    int ps = (int)(INT_PTR)arg, want = 0, sent = 0, n = 0, at = 0;
    DWORD size = ps ? 16 : 12, code = ps ? VIG(0x203) : CTL_CODE(FILE_DEVICE_BUS_EXTENDER, 0x801 + CODES, METHOD_BUFFERED, FILE_WRITE_DATA | FILE_READ_DATA), got;
    OVERLAPPED o[RING]; VigBuzz m[RING]; ULONGLONG last = 0;
    #define ASK(i) (m[i] = (VigBuzz){size, vigSerial, {0}}, ResetEvent(o[i].hEvent), \
                    DeviceIoControl(vig, code, &m[i], size, &m[i], size, NULL, &o[i]) || GetLastError() == ERROR_IO_PENDING)
    memset(o, 0, sizeof o);
    for (int i = 0; i < RING; i++) o[i].hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    while (n < RING && ASK(n)) n++;
    while (n == RING) {
        int now = buzzOn ? want : 0;
        ULONGLONG t = GetTickCount64(), due = last + (now != sent ? 30 : 1000);
        if ((now != sent || now) && t >= due) {
            char b[24];
            if (buzzOn) tell(b, sprintf(b, "V\t%d\t%d", now >> 8, now & 255));
            sent = now; last = t; continue;
        }
        HANDLE w[2] = {buzzStop, o[at].hEvent};
        DWORD r = WaitForMultipleObjects(2, w, FALSE, now != sent || now ? (DWORD)(due - t) : want ? 500 : INFINITE);
        if (r == WAIT_TIMEOUT) continue;
        if (r != WAIT_OBJECT_0 + 1 || !GetOverlappedResult(vig, &o[at], &got, FALSE)) { if (r == WAIT_OBJECT_0 + 1 || !ASK(at)) n = at; break; }
        want = ps ? m[at].m[1] << 8 | m[at].m[0] : m[at].m[0] << 8 | m[at].m[1];
        if (!ASK(at)) break;
        at = (at + 1) % RING;
    }
    for (int i = 0; i < RING; i++) { if (CancelIoEx(vig, &o[i]) || GetLastError() != ERROR_NOT_FOUND) GetOverlappedResult(vig, &o[i], &got, TRUE); CloseHandle(o[i].hEvent); }
    #undef ASK
    if (sent && buzzOn) tell("V\t0\t0", 5);
    return 0;
}
static void buzz_start(int ps) { ResetEvent(buzzStop); buzzThread = CreateThread(NULL, 0, buzzer, (LPVOID)(INT_PTR)ps, 0, NULL); }
static void buzz_end(void) { if (buzzThread) { SetEvent(buzzStop); WaitForSingleObject(buzzThread, INFINITE); CloseHandle(buzzThread); buzzThread = NULL; } }

/* Plugs the controller in and out, which can take a moment, and moves the mouse for the right stick */
static DWORD WINAPI padder(LPVOID arg) {
    double fx = 0, fy = 0; int kind = 0; LARGE_INTEGER hz, was = {{0}}, is; (void)arg;
    QueryPerformanceFrequency(&hz);
    for (;;) {
        EnterCriticalSection(&lock);
        if (padUntil && GetTickCount64() > padUntil) { padUntil = 0; padWant = 0; }
        int need = padWant, newKind = padKind, mode = padMode, turn = mode == 1 && (pad.rx || pad.ry), waiting = padUntil != 0;
        turning = turn;
        if (turn) {
            double x = pad.rx / 32767.0, y = -pad.ry / 32767.0, ms;
            QueryPerformanceCounter(&is);
            ms = was.QuadPart ? min(40.0, (is.QuadPart - was.QuadPart) * 1000.0 / hz.QuadPart) : 8; was = is;
            double m = min(1.0, sqrt(x * x + y * y)) * 1.5 * ms;      /* gentle near the middle, 1500 dots a second at the edge */
            fx += x * m; fy += y * m;
            int ix = (int)fx, iy = (int)fy; fx -= ix; fy -= iy;
            if (ix || iy) mouse(MOUSEEVENTF_MOVE, ix, iy, 0);
        } else { fx = fy = 0; was.QuadPart = 0; }
        int swap = (need != 0) != (mode != 0) || (mode && kind != newKind) || (mode == 1 && padAgain);
        padAgain = 0;
        if (swap && mode) { pad_release(); padMode = 0; }
        LeaveCriticalSection(&lock);
        if (!swap) { WaitForSingleObject(padEvent, turn ? 4 : waiting ? 500 : INFINITE); continue; }

        buzz_end();
        if (vig != INVALID_HANDLE_VALUE) { VigHead u = {sizeof u, vigSerial}; vig_do(vig, VIG(1), &u, sizeof u); CloseHandle(vig); vig = INVALID_HANDLE_VALUE; }
        kind = newKind; mode = 0;
        if (need) {
            HANDLE h = vigem_open(); mode = 1;
            for (ULONG s = 1; h != INVALID_HANDLE_VALUE && s < 64; s++) {
                VigPlug p = {sizeof p, s, kind ? 2 : 0, kind ? 0x054C : 0x045E, kind ? 0x05C4 : 0x028E};
                if (!vig_do(h, VIG(0), &p, sizeof p)) continue;                /* that number is taken by another program */
                VigHead r = {sizeof r, s}; vig_do(h, VIG(3), &r, sizeof r);    /* wait until Windows has noticed it */
                vig = h; vigSerial = s; mode = 2;
                /* A new Xbox controller reports a slight drift until its first change, and the driver skips a report that equals its last one. So nudge it once; everything is sent as zero right after. */
                if (!kind) { VigXbox x = {sizeof x, s, {0}}; x.r.lx = 1; Sleep(60); vig_do(h, VIG(0x201), &x, sizeof x); Sleep(30); }
                break;
            }
            if (mode == 1 && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
        if (mode == 2) buzz_start(kind);
        EnterCriticalSection(&lock);
        padMode = mode; pad_changed();
        LeaveCriticalSection(&lock);
        char b[24]; tell(b, sprintf(b, "C\t%d\t%d\t1", mode, kind));      /* 1 = this app can pass on rumble */
    }
    return 0;
}
/* Only ever this page: the phone cannot choose what opens */
static void driver_page(void) {
    WCHAR *u = _wcsdup(L"https://github.com/nefarius/ViGEmBus/releases/latest"); HANDLE t;
    if (u && (t = CreateThread(NULL, 0, opener, u, 0, NULL))) CloseHandle(t); else free(u);
}
/* Messages from the phone, called under lock */
static void pad_mode(int on, int kind) { padWant = on; padKind = !!kind; padUntil = 0; if (!on) pad_release(); SetEvent(padEvent); }
static void pad_state(const BYTE *m) {
    if (!padWant) return;
    pad.b = (WORD)(m[0] << 8 | m[1]); pad.lt = m[2]; pad.rt = m[3];
    pad.lx = (short)i16(m + 4); pad.ly = (short)i16(m + 6); pad.rx = (short)i16(m + 8); pad.ry = (short)i16(m + 10);
    pad_changed();
}
/* A phone came or went: give it ten seconds to say it is still a controller */
static void pad_pause(void) { buzzOn = 0; pad_release(); if (padWant) { padUntil = GetTickCount64() + 10000; SetEvent(padEvent); } }
static void games_start(void) {
    libEvent = CreateEventW(NULL, FALSE, FALSE, NULL); padEvent = CreateEventW(NULL, FALSE, FALSE, NULL); buzzStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, library, NULL, 0, NULL));
    CloseHandle(CreateThread(NULL, 0, padder, NULL, 0, NULL));
}
