/* PC Remote - Windows side.
 * Listens on your home network and turns messages from the phone into mouse and keyboard input.
 *
 * Figma analogy: the phone app is the design, this file is the prototype wiring.
 * KEYS below is a table of named Variables; each phone button just refers to one by number.
 */
#define COBJMACROS
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <bcrypt.h>
#include <powrprof.h>
#include <stdio.h>
#include <initguid.h>
#include <uiautomationclient.h>

#define PORT 48765
#define APP L"PC Remote"
#define REGPATH L"Software\\PCRemote"
#define RUNPATH L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define WM_TRAY (WM_APP + 1)
#define WM_STATE (WM_APP + 2)
enum { ID_AUTO = 10, ID_NEW, ID_OPEN, ID_QUIT };

static HWND last;                      /* the control that had keyboard focus */
static HWND win, chkAuto, btnNew, txt[5];
static HFONT fSmall, fBig, fTitle, fIcon;
static CRITICAL_SECTION txlock;        /* one writer at a time; always taken before lock */
static CRITICAL_SECTION lock;          /* protects everything below */
static SOCKET active = INVALID_SOCKET; /* the one phone in control */
static int owed[3];                    /* releases Windows refused (lock screen appeared mid-drag) */
static int held[3];                    /* mouse buttons currently pressed by the phone */
static BYTE master[32];                /* secret key made from the pairing code */
static WCHAR code[9], pcid[17];
static WCHAR peer[64];
static volatile LONG clients;
static BCRYPT_ALG_HANDLE aAes, aHmac;
static HANDLE lookEvent;               /* "the phone just clicked, check for a text box" */

/* ---------- Input ---------- */
typedef struct { WORD k[3]; } Combo;
static const Combo KEYS[] = {
    {{VK_UP}}, {{VK_DOWN}}, {{VK_LEFT}}, {{VK_RIGHT}}, {{VK_RETURN}},          /* 0-4 */
    {{VK_BROWSER_BACK}}, {{VK_LWIN}}, {{VK_LWIN, VK_TAB}}, {{VK_ESCAPE}},      /* 5-8 */
    {{VK_VOLUME_MUTE}}, {{VK_VOLUME_DOWN}}, {{VK_VOLUME_UP}},                  /* 9-11 */
    {{VK_MEDIA_PLAY_PAUSE}}, {{VK_TAB}}, {{VK_CONTROL, 'A'}},                  /* 12-14 */
    {{VK_CONTROL, 'C'}}, {{VK_CONTROL, 'V'}}, {{VK_CONTROL, 'Z'}},             /* 15-17 */
    {{VK_CONTROL, 'L'}}, {{VK_DELETE}}, {{VK_BACK}},                           /* 18-20 */
};

static void key(WORD vk, DWORD flags) {
    INPUT i = {0};
    i.type = INPUT_KEYBOARD;
    i.ki.wVk = vk;
    i.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if ((vk >= VK_LEFT && vk <= VK_DOWN) || vk == VK_LWIN || vk == VK_DELETE ||
        (vk >= VK_BROWSER_BACK && vk <= VK_MEDIA_PLAY_PAUSE)) flags |= KEYEVENTF_EXTENDEDKEY;
    i.ki.dwFlags = flags;
    SendInput(1, &i, sizeof i);
}
static void combo(const Combo *c) {
    int n = 0;
    while (n < 3 && c->k[n]) key(c->k[n++], 0);
    while (n--) key(c->k[n], KEYEVENTF_KEYUP);
}
static UINT mouse(DWORD flags, LONG x, LONG y, DWORD data) {
    INPUT i = {0};
    i.type = INPUT_MOUSE;
    i.mi.dx = x; i.mi.dy = y; i.mi.mouseData = data; i.mi.dwFlags = flags;
    return SendInput(1, &i, sizeof i);
}
static void button(int b, int down) {
    static const DWORD f[3][2] = {{MOUSEEVENTF_LEFTUP, MOUSEEVENTF_LEFTDOWN},
        {MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_RIGHTDOWN}, {MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_MIDDLEDOWN}};
    if (b < 0 || b > 2 || held[b] == down) return;
    held[b] = down;
    /* Left-handed Windows setting swaps the buttons again, so undo it */
    int real = (b < 2 && GetSystemMetrics(SM_SWAPBUTTON)) ? 1 - b : b;
    owed[b] = !mouse(f[real][down], 0, 0, 0) && !down;
}
static void release_all(void) { for (int b = 0; b < 3; b++) button(b, 0); }

static void type_text(const char *utf8, int len) {
    WCHAR w[4096];
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, len, w, 4096);
    for (int j = 0; j < n; j++) {
        if (w[j] == '\r') continue;
        if (w[j] == '\n') { key(VK_RETURN, 0); key(VK_RETURN, KEYEVENTF_KEYUP); continue; }
        if (w[j] == '\t') { key(VK_TAB, 0); key(VK_TAB, KEYEVENTF_KEYUP); continue; }
        if (w[j] < 32 || w[j] == 0x200B) continue;
        INPUT i[2] = {{0}};
        i[0].type = i[1].type = INPUT_KEYBOARD;
        i[0].ki.wScan = i[1].ki.wScan = w[j];
        i[0].ki.dwFlags = KEYEVENTF_UNICODE;
        i[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        SendInput(2, i, sizeof(INPUT));
    }
}

/* ---------- Monitors (each one is a Frame placed on the big virtual canvas) ---------- */
typedef struct { int n; RECT r[8]; } Mons;
static BOOL CALLBACK mon_cb(HMONITOR m, HDC d, LPRECT r, LPARAM p) {
    Mons *a = (Mons *)p; (void)m; (void)d;
    if (a->n < 8) a->r[a->n++] = *r;
    return TRUE;
}
static Mons monitors(void) {
    Mons a = {0};
    EnumDisplayMonitors(NULL, NULL, mon_cb, (LPARAM)&a);
    for (int i = 0; i < a.n; i++)            /* screen 1 = leftmost */
        for (int j = i + 1; j < a.n; j++)
            if (a.r[j].left < a.r[i].left || (a.r[j].left == a.r[i].left && a.r[j].top < a.r[i].top)) {
                RECT t = a.r[i]; a.r[i] = a.r[j]; a.r[j] = t;
            }
    return a;
}
static RECT canvas(void) {
    RECT r;
    r.left = GetSystemMetrics(SM_XVIRTUALSCREEN); r.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    r.right = r.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    r.bottom = r.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return r;
}
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static void point_at(int screen, double nx, double ny) {
    Mons a = monitors();
    RECT v = canvas(), r = (screen >= 1 && screen <= a.n) ? a.r[screen - 1] : v;
    double half = (r.right - r.left) / 2.0;
    int x = clampi((int)(r.left + half + nx * half), r.left, r.right - 1);
    int y = clampi((int)((r.top + r.bottom) / 2.0 + ny * half), r.top, r.bottom - 1);
    /* Monitors of different sizes leave empty corners on the canvas: snap to the nearest screen */
    POINT p = {x, y};
    MONITORINFO mi = {sizeof mi};
    if (GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi)) {
        x = clampi(x, mi.rcMonitor.left, mi.rcMonitor.right - 1);
        y = clampi(y, mi.rcMonitor.top, mi.rcMonitor.bottom - 1);
    }
    int vw = v.right - v.left, vh = v.bottom - v.top;
    if (vw < 2 || vh < 2) return;
    mouse(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK,
          (LONG)(((x - v.left) * 65536.0 + 32768) / vw), (LONG)(((y - v.top) * 65536.0 + 32768) / vh), 0);
}

/* 0 = fine, 1 = locked or a permission prompt is showing, 2 = an administrator window is in front */
static int blocked(void) {
    HDESK d = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
    if (!d) return 1;
    CloseDesktop(d);
    HANDLE t; TOKEN_ELEVATION e = {0}; DWORD n, pid = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) {
        GetTokenInformation(t, TokenElevation, &e, sizeof e, &n); CloseHandle(t);
        if (e.TokenIsElevated) return 0;
    }
    HWND f = GetForegroundWindow();
    if (!f) return 0;
    GetWindowThreadProcessId(f, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return 0;
    int r = 0;
    if (OpenProcessToken(p, TOKEN_QUERY, &t)) {
        e.TokenIsElevated = 0;
        if (GetTokenInformation(t, TokenElevation, &e, sizeof e, &n) && e.TokenIsElevated) r = 2;
        CloseHandle(t);
    } else if (GetLastError() == ERROR_ACCESS_DENIED) r = 2;
    CloseHandle(p);
    return r;
}

/* ---------- Encryption ---------- */
static void hmac(const BYTE *k, const char *label, const BYTE *a, const BYTE *b, BYTE out[32]) {
    BCRYPT_HASH_HANDLE h;
    BCryptCreateHash(aHmac, &h, NULL, 0, (BYTE *)k, 32, 0);
    BCryptHashData(h, (BYTE *)label, 3, 0);
    BCryptHashData(h, (BYTE *)a, 16, 0);
    BCryptHashData(h, (BYTE *)b, 16, 0);
    BCryptFinishHash(h, out, 32, 0);
    BCryptDestroyHash(h);
}
typedef struct { BCRYPT_KEY_HANDLE k; unsigned long long n; } Chan;
static int crypt(Chan *c, BYTE *buf, int len, BYTE tag[16], int enc) {
    BYTE nonce[12] = {0};
    for (int i = 0; i < 8; i++) nonce[11 - i] = (BYTE)(c->n >> (8 * i));
    c->n++;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO m;
    BCRYPT_INIT_AUTH_MODE_INFO(m);
    m.pbNonce = nonce; m.cbNonce = 12; m.pbTag = tag; m.cbTag = 16;
    ULONG out;
    return (enc ? BCryptEncrypt(c->k, buf, len, &m, NULL, 0, buf, len, &out, 0)
                : BCryptDecrypt(c->k, buf, len, &m, NULL, 0, buf, len, &out, 0)) == 0;
}
static int recvn(SOCKET s, void *p, int n) {
    for (char *c = p; n > 0;) { int r = recv(s, c, n, 0); if (r <= 0) return 0; c += r; n -= r; }
    return 1;
}
static int send_frame(SOCKET s, Chan *c, const char *msg, int len) {
    BYTE few[1024 + 18], *f = few; int ok = 0;
    if (len > 60000 || (len > 1024 && !(f = malloc(len + 18)))) return 0;
    memcpy(f + 2, msg, len);
    if (crypt(c, f + 2, len, f + 2 + len, 1)) {
        f[0] = (BYTE)((len + 16) >> 8); f[1] = (BYTE)(len + 16);
        ok = send(s, (char *)f, len + 18, 0) == len + 18;
    }
    if (f != few) free(f);
    return ok;
}
static int send_info(SOCKET s, Chan *c, char kind) {
    char name[256] = "", b[700];
    WCHAR wn[64]; DWORD nn = 64;
    if (GetComputerNameW(wn, &nn)) WideCharToMultiByte(CP_UTF8, 0, wn, -1, name, sizeof name, NULL, NULL);
    RECT v = canvas(); Mons a = monitors();
    int n = sprintf(b, "%c\t%s\t%d\t%ld,%ld", kind, name, blocked(), v.right - v.left, v.bottom - v.top);
    for (int i = 0; i < a.n; i++)
        n += sprintf(b + n, "\t%ld,%ld", a.r[i].right - a.r[i].left, a.r[i].bottom - a.r[i].top);
    EnterCriticalSection(&txlock);
    n = send_frame(s, c, b, n);
    LeaveCriticalSection(&txlock);
    return n;
}

static int i16(const BYTE *p) { return (short)(p[0] << 8 | p[1]); }
static int i32(const BYTE *p) { return (int)((unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]); }

/* ---------- Text box detection ----------
 * Runs only just after the phone clicks or presses a key, never in a loop, so it costs nothing when idle. */
static Chan *activeTx;
static int prop(IUIAutomationElement *e, PROPERTYID id) {
    VARIANT v; int r = 0;
    VariantInit(&v);
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPropertyValue(e, id, &v))) {
        if (v.vt == VT_BOOL) r = v.boolVal != VARIANT_FALSE;
        if (v.vt == VT_I4) r = v.lVal;
    }
    VariantClear(&v);
    return r;
}
/* 0 = not a text box, 1 = text box, 2 = password box */
static int text_box(IUIAutomation *ui) {
    IUIAutomationElement *e = NULL;
    int r = 0;
    if (ui && SUCCEEDED(IUIAutomation_GetFocusedElement(ui, &e)) && e) {
        int t = prop(e, UIA_ControlTypePropertyId), val = prop(e, UIA_IsValuePatternAvailablePropertyId);
        int txt = prop(e, UIA_IsTextPatternAvailablePropertyId);
        int ro = val && prop(e, UIA_ValueIsReadOnlyPropertyId);
        if (!val && txt) {                       /* e.g. Word: ask the text itself if it can be edited */
            IUIAutomationTextPattern *tp = NULL; IUIAutomationTextRange *rg = NULL; VARIANT v;
            VariantInit(&v);
            if (SUCCEEDED(IUIAutomationElement_GetCurrentPatternAs(e, UIA_TextPatternId, &IID_IUIAutomationTextPattern, (void **)&tp)) && tp) {
                if (SUCCEEDED(IUIAutomationTextPattern_get_DocumentRange(tp, &rg)) && rg) {
                    if (SUCCEEDED(IUIAutomationTextRange_GetAttributeValue(rg, 40015 /* IsReadOnly */, &v)) && v.vt == VT_BOOL)
                        ro = v.boolVal != VARIANT_FALSE;
                    VariantClear(&v); IUIAutomationTextRange_Release(rg);
                }
                IUIAutomationTextPattern_Release(tp);
            }
        }
        int typ = t == UIA_EditControlTypeId || t == UIA_DocumentControlTypeId;
        if (!ro && (typ || (val && txt)) && prop(e, UIA_IsEnabledPropertyId)) r = prop(e, UIA_IsPasswordPropertyId) ? 2 : 1;
        IUIAutomationElement_Release(e);
    }
    if (r) return r;
    /* Older programs don't describe themselves, but a blinking text cursor gives them away */
    GUITHREADINFO g = {sizeof g};
    return GetGUIThreadInfo(0, &g) && g.hwndCaret;
}
static DWORD WINAPI looker(LPVOID arg) {
    IUIAutomation *ui = NULL; (void)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ui);
    for (;;) {
        WaitForSingleObject(lookEvent, INFINITE);
        /* Wait for things to settle; another click restarts the wait */
        while (WaitForSingleObject(lookEvent, 300) == WAIT_OBJECT_0) {}
        for (int i = 0, was = -1; i < 2; i++) {           /* look twice: web pages can be slow to move focus */
            int now = text_box(ui);
            if (now != was) {
                char b[2] = {'E', (char)('0' + now)};
                EnterCriticalSection(&txlock);
                if (activeTx) send_frame(active, activeTx, b, 2);
                LeaveCriticalSection(&txlock);
            }
            was = now;
            if (WaitForSingleObject(lookEvent, 500) == WAIT_OBJECT_0) { SetEvent(lookEvent); break; }
        }
    }
    return 0;
}

#include "games.h"

/* One message from the phone -> one action on the PC */
static void handle(const BYTE *m, int n) {
    switch (m[0]) {
    case 'M': if (n == 10) point_at(m[1], i32(m + 2) / 1e6, i32(m + 6) / 1e6); break;
    case 'R': if (n == 5) mouse(MOUSEEVENTF_MOVE, i16(m + 1), i16(m + 3), 0); break;
    case 'B': if (n == 3) { button(m[1], !!m[2]); if (!m[2] && m[1] == 0) SetEvent(lookEvent); } break;
    case 'S': if (n == 5) {
        if (i16(m + 1)) mouse(MOUSEEVENTF_WHEEL, 0, 0, (DWORD)i16(m + 1));
        if (i16(m + 3)) mouse(MOUSEEVENTF_HWHEEL, 0, 0, (DWORD)i16(m + 3)); } break;
    case 'K': if (n == 2 && m[1] < sizeof KEYS / sizeof *KEYS) { combo(&KEYS[m[1]]); if (m[1] < 9 || m[1] == 13 || m[1] == 18) SetEvent(lookEvent); } break;
    case 'T': type_text((const char *)m + 1, n - 1); if (memchr(m + 1, '\n', n - 1)) SetEvent(lookEvent); break;
    case 'D': if (n == 3) for (int i = min(i16(m + 1), 4000); i > 0; i--) combo(&KEYS[20]); break;
    case 'X': release_all(); pad_release(); break;
    case 'L': InterlockedOr(&want, 1); SetEvent(libEvent); break;
    case 'I': InterlockedOr(&want, 2); SetEvent(libEvent); break;
    case 'A': open_game((const char *)m + 1, n - 1); break;
    case 'F': if (n == 1) close_game(); break;
    case 'G': if (n == 1) driver_page(); break;
    case 'J': if (n == 3) pad_mode(!!m[1], m[2]); break;
    case 'Y': if (n == 13) pad_state(m + 1); break;
    case 'V': if (n == 2) buzzOn = !!m[1]; break;
    case 'Z': release_all(); pad_release();
        if (n == 2 && m[1] == 0) LockWorkStation();
        if (n == 2 && m[1] == 1) SetSuspendState(FALSE, FALSE, FALSE);
        break;
    }
}

static DWORD WINAPI serve(LPVOID arg) {
    SOCKET s = (SOCKET)arg;
    Chan rx = {0}, tx = {0};
    BYTE hi[20], me[20] = "PCR1", buf[9000], k[32], mk[32];
    int ok = 0, one = 1; DWORD to = 5000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&to, sizeof to);  /* phone pings every 1.5s */
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char *)&to, sizeof to);
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof one);
    if (!recvn(s, hi, 20) || memcmp(hi, "PCR1", 4)) goto done;
    BCryptGenRandom(NULL, me + 4, 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (send(s, (char *)me, 20, 0) != 20) goto done;
    EnterCriticalSection(&lock); memcpy(mk, master, 32); LeaveCriticalSection(&lock);
    hmac(mk, "c2s", hi + 4, me + 4, k); BCryptGenerateSymmetricKey(aAes, &rx.k, NULL, 0, k, 32, 0);
    hmac(mk, "s2c", hi + 4, me + 4, k); BCryptGenerateSymmetricKey(aAes, &tx.k, NULL, 0, k, 32, 0);
    for (;;) {
        BYTE l[2];
        if (!recvn(s, l, 2)) break;
        int n = l[0] << 8 | l[1];
        if (n < 17 || n > (int)sizeof buf || !recvn(s, buf, n)) break;
        if (!ok && n != 18) break;                 /* the first message has one valid size */
        n -= 16;
        if (!crypt(&rx, buf, n, buf + n, 0)) {
            if (!ok) { Sleep(1000); send(s, "\0\0", 2, 0); }   /* wrong pairing code */
            break;
        }
        if (!ok) {
            if (buf[0] != 'H') break;
            ok = 1;
            struct sockaddr_in a; int al = sizeof a;
            getpeername(s, (struct sockaddr *)&a, &al);
            EnterCriticalSection(&txlock);
            EnterCriticalSection(&lock);
            if (memcmp(mk, master, 32)) {      /* the code was changed while this phone was joining */
                LeaveCriticalSection(&lock); LeaveCriticalSection(&txlock); break;
            }
            if (activeTx) send_frame(active, activeTx, "G", 1);  /* newest phone wins; tell the old one */
            release_all(); pad_pause();
            active = s; activeTx = &tx; knows = INVALID_SOCKET;
            LeaveCriticalSection(&txlock);
            InetNtopW(AF_INET, &a.sin_addr, peer, 64);
            LeaveCriticalSection(&lock);
            PostMessageW(win, WM_STATE, 0, 0);
            if (!send_info(s, &tx, 'W')) break;
            continue;
        }
        if (buf[0] == 'P') { if (!send_info(s, &tx, 'O')) break; continue; }
        if (buf[0] == 'L') { EnterCriticalSection(&txlock); if (active == s) knows = s; LeaveCriticalSection(&txlock); }
        EnterCriticalSection(&lock);
        int mine = active == s;
        if (mine) handle(buf, n);
        LeaveCriticalSection(&lock);
        if (!mine) continue;                       /* replaced: ignore it until it hangs up */
    }
done:
    EnterCriticalSection(&txlock);
    EnterCriticalSection(&lock);
    if (activeTx == &tx) { activeTx = NULL; knows = INVALID_SOCKET; }
    LeaveCriticalSection(&txlock);
    if (active == s) { release_all(); pad_pause(); active = INVALID_SOCKET; }  /* never leave a click stuck down */
    closesocket(s);
    LeaveCriticalSection(&lock);
    if (rx.k) BCryptDestroyKey(rx.k);
    if (tx.k) BCryptDestroyKey(tx.k);
    InterlockedDecrement(&clients);
    if (ok) PostMessageW(win, WM_STATE, 0, 0);
    return 0;
}
static DWORD WINAPI acceptor(LPVOID arg) {
    for (;;) {
        SOCKET s = accept((SOCKET)arg, NULL, NULL);
        if (s == INVALID_SOCKET) { Sleep(200); continue; }
        if (InterlockedIncrement(&clients) > 16) { InterlockedDecrement(&clients); closesocket(s); continue; }
        HANDLE h = CreateThread(NULL, 0, serve, (LPVOID)s, 0, NULL);
        if (h) CloseHandle(h); else { closesocket(s); InterlockedDecrement(&clients); }
    }
    return 0;
}
/* Answers "is there a PC here?" so you never have to type an address */
static DWORD WINAPI finder(LPVOID arg) {
    SOCKET u = (SOCKET)arg;
    char b[64], r[400], id[40], name[256] = "PC"; WCHAR wn[64]; DWORD nn = 64;
    if (GetComputerNameW(wn, &nn)) WideCharToMultiByte(CP_UTF8, 0, wn, -1, name, sizeof name, NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, pcid, -1, id, sizeof id, NULL, NULL);
    int len = sprintf(r, "PCR1!\t%s\t%s", id, name);
    for (;;) {
        struct sockaddr_in a; int al = sizeof a;
        int n = recvfrom(u, b, sizeof b, 0, (struct sockaddr *)&a, &al);
        if (n < 0) { Sleep(50); continue; }
        if (n == 5 && !memcmp(b, "PCR1?", 5)) sendto(u, r, len, 0, (struct sockaddr *)&a, al);
    }
    return 0;
}

/* ---------- Settings ---------- */
static void random_text(WCHAR *out, int n) {
    static const WCHAR set[] = L"ABCDEFGHJKLMNPQRSTUVWXYZ23456789";  /* 32 letters, no 0 O 1 I */
    BYTE b[16];
    BCryptGenRandom(NULL, b, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    for (int i = 0; i < n; i++) out[i] = set[b[i] & 31];
    out[n] = 0;
}
static void setting(const WCHAR *name, WCHAR *val, int n, int fresh) {
    DWORD sz = (n + 1) * sizeof(WCHAR);
    if (!fresh && !RegGetValueW(HKEY_CURRENT_USER, REGPATH, name, RRF_RT_REG_SZ, NULL, val, &sz) &&
        (int)wcslen(val) == n) return;
    random_text(val, n);
    RegSetKeyValueW(HKEY_CURRENT_USER, REGPATH, name, REG_SZ, val, (n + 1) * sizeof(WCHAR));
}
static void load_code(int fresh) {
    BYTE k[32]; char c[9]; WCHAR w[9];
    setting(L"Code", w, 8, fresh);
    for (int i = 0; i < 9; i++) c[i] = (char)w[i];
    BCryptDeriveKeyPBKDF2(aHmac, (BYTE *)c, 8, (BYTE *)"pc-remote-v1", 12, 100000, k, 32, 0);
    EnterCriticalSection(&lock);
    memcpy(master, k, 32); memcpy(code, w, sizeof w);
    if (fresh && active != INVALID_SOCKET) shutdown(active, SD_BOTH);
    LeaveCriticalSection(&lock);
}
static int autostart(int set, int on) {
    WCHAR p[MAX_PATH + 16];
    if (!set) return !RegGetValueW(HKEY_CURRENT_USER, RUNPATH, L"PCRemote", RRF_RT_REG_SZ, NULL, NULL, NULL);
    if (!on) { RegDeleteKeyValueW(HKEY_CURRENT_USER, RUNPATH, L"PCRemote"); return 0; }
    WCHAR exe[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    int n = wsprintfW(p, L"\"%s\" /tray", exe);
    RegSetKeyValueW(HKEY_CURRENT_USER, RUNPATH, L"PCRemote", REG_SZ, p, (n + 1) * sizeof(WCHAR));
    return 1;
}
static void my_ip(WCHAR *out) {
    SOCKET u = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {0}; int al = sizeof a;
    a.sin_family = AF_INET; a.sin_port = htons(9); a.sin_addr.s_addr = inet_addr("8.8.8.8");
    lstrcpyW(out, L"No network");
    if (!connect(u, (struct sockaddr *)&a, sizeof a) && !getsockname(u, (struct sockaddr *)&a, &al))
        InetNtopW(AF_INET, &a.sin_addr, out, 64);   /* connect on UDP sends nothing */
    closesocket(u);
}

/* ---------- Look: Fluent, Windows' own design system ----------
 * Colour Variables with two Modes, light and dark, following the Windows setting.
 * Values are WinUI's theme resources, flattened to solid colours. High contrast themes use system colours instead. */
typedef struct { COLORREF bg, card, cardLine, ctl, hover, press, line, strong, text, muted, accent, onAccent; } Look;
static const Look LOOKS[2] = {
    {RGB(243,243,243), RGB(251,251,251), RGB(229,229,229), RGB(251,251,251), RGB(246,246,246), RGB(245,245,245),
     RGB(204,204,204), RGB(134,134,134), RGB(27,27,27), RGB(93,93,93), RGB(0,95,184), RGB(255,255,255)},
    {RGB(32,32,32), RGB(43,43,43), RGB(29,29,29), RGB(45,45,45), RGB(50,50,50), RGB(39,39,39),
     RGB(53,53,53), RGB(154,154,154), RGB(255,255,255), RGB(207,207,207), RGB(96,205,255), RGB(0,0,0)},
};
static Look look;
static int contrast;                               /* a high contrast theme is on */
static HBRUSH bBg, bCard;
/* GDI+ draws the smooth rounded corners. mingw's header is C++ only, so the few calls are declared here. */
typedef struct { UINT32 v; void *cb; BOOL a, b; } GpInput;
int WINAPI GdiplusStartup(ULONG_PTR *, const GpInput *, void *);
int WINAPI GdipCreateFromHDC(HDC, void **);
int WINAPI GdipDeleteGraphics(void *);
int WINAPI GdipSetSmoothingMode(void *, int);
int WINAPI GdipCreatePath(int, void **);
int WINAPI GdipDeletePath(void *);
int WINAPI GdipAddPathArc(void *, float, float, float, float, float, float);
int WINAPI GdipClosePathFigure(void *);
int WINAPI GdipCreateSolidFill(DWORD, void **);
int WINAPI GdipDeleteBrush(void *);
int WINAPI GdipFillPath(void *, void *, void *);
int WINAPI GdipCreatePen1(DWORD, float, int, void **);
int WINAPI GdipDeletePen(void *);
int WINAPI GdipDrawPath(void *, void *, void *);
static DWORD argb(COLORREF c) { return 0xFF000000u | GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c); }
/* A rounded rectangle; fill or line can be CLR_INVALID for none */
static void box(HDC d, RECT r, int radius, COLORREF fill, COLORREF line, int w) {
    void *g = NULL, *p = NULL, *b = NULL;
    float h = w / 2.0f, x = r.left + h - .5f, y = r.top + h - .5f, e = r.right - h - .5f, f = r.bottom - h - .5f, a = radius * 2.0f;
    if (GdipCreateFromHDC(d, &g)) return;
    GdipSetSmoothingMode(g, 4);
    GdipCreatePath(0, &p);
    GdipAddPathArc(p, x, y, a, a, 180, 90); GdipAddPathArc(p, e - a, y, a, a, 270, 90);
    GdipAddPathArc(p, e - a, f - a, a, a, 0, 90); GdipAddPathArc(p, x, f - a, a, a, 90, 90);
    GdipClosePathFigure(p);
    if (fill != CLR_INVALID) { GdipCreateSolidFill(argb(fill), &b); GdipFillPath(g, b, p); GdipDeleteBrush(b); }
    if (line != CLR_INVALID) { GdipCreatePen1(argb(line), (float)w, 2, &b); GdipDrawPath(g, b, p); GdipDeletePen(b); }
    GdipDeletePath(p); GdipDeleteGraphics(g);
}
static void theme(void) {
    DWORD light = 1, n = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &n);
    HIGHCONTRASTW hc = {sizeof hc};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0);
    contrast = !!(hc.dwFlags & HCF_HIGHCONTRASTON);
    BOOL dark = !light && !contrast;
    look = LOOKS[dark];
    if (contrast) { look.bg = look.card = GetSysColor(COLOR_WINDOW); look.text = look.muted = look.accent = GetSysColor(COLOR_WINDOWTEXT); }
    if (bBg) { DeleteObject(bBg); DeleteObject(bCard); }
    bBg = CreateSolidBrush(look.bg); bCard = CreateSolidBrush(look.card);
    COLORREF bar = contrast ? 0xFFFFFFFF : look.bg;            /* the title bar joins the window; -1 = Windows' default */
    DwmSetWindowAttribute(win, 20, &dark, sizeof dark);        /* light or dark title bar buttons */
    DwmSetWindowAttribute(win, 35, &bar, sizeof bar);          /* Windows 11 only; older versions ignore it */
    RedrawWindow(win, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

/* ---------- Window and tray icon ---------- */
static UINT dpi = 96, WM_TASKBAR;
static UINT textscale = 100;                       /* Windows Settings > Accessibility > Text size */
#define S(x) MulDiv(x, dpi * textscale, 9600)
static void tray(DWORD what) {
    NOTIFYICONDATAW t = {sizeof t};
    t.hWnd = win; t.uID = 1; t.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP; t.uCallbackMessage = WM_TRAY;
    t.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
    lstrcpyW(t.szTip, active != INVALID_SOCKET ? L"PC Remote - phone connected" : L"PC Remote - waiting for phone");
    Shell_NotifyIconW(what, &t);
}
static int CALLBACK font_cb(const LOGFONTW *f, const TEXTMETRICW *t, DWORD k, LPARAM p) {
    (void)f; (void)t; (void)k; *(int *)p = 1; return 0;
}
static int has_font(const WCHAR *name) {
    LOGFONTW f = {0}; int yes = 0; HDC d = GetDC(NULL);
    f.lfCharSet = DEFAULT_CHARSET; lstrcpyW(f.lfFaceName, name);
    EnumFontFamiliesExW(d, &f, font_cb, (LPARAM)&yes, 0);
    ReleaseDC(NULL, d);
    return yes;
}
/* The buttons stay real Windows buttons, so Narrator and the keyboard work as before. Only the drawing is ours. */
static LRESULT draw_button(NMCUSTOMDRAW *c) {
    if (contrast) return CDRF_DODEFAULT;
    if (c->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND b = c->hdr.hwndFrom; HDC d = c->hdc; RECT r = c->rc; WCHAR t[64];
    int hot = !!(c->uItemState & CDIS_HOT), down = !!(c->uItemState & CDIS_SELECTED);
    int cues = !(SendMessageW(b, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
    int keys = !(SendMessageW(b, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL);
    UINT how = DT_SINGLELINE | DT_VCENTER | (keys ? 0 : DT_HIDEPREFIX);
    GetWindowTextW(b, t, 64);
    FillRect(d, &r, bBg);
    SetBkMode(d, TRANSPARENT); SelectObject(d, fSmall);
    if (cues && (c->uItemState & CDIS_FOCUS)) box(d, r, S(6), CLR_INVALID, look.text, S(2));
    InflateRect(&r, -S(3), -S(3));
    if (b == btnNew) {
        box(d, r, S(4), down ? look.press : hot ? look.hover : look.ctl, look.line, S(1));
        SetTextColor(d, down ? look.muted : look.text);
        DrawTextW(d, t, -1, &r, how | DT_CENTER);
    } else {
        int on = SendMessageW(b, BM_GETCHECK, 0, 0) == BST_CHECKED, side = S(20);
        RECT q = r; q.top = (r.top + r.bottom - side) / 2; q.bottom = q.top + side; q.right = q.left + side;
        box(d, q, S(4), on ? look.accent : down ? look.press : hot ? look.hover : look.bg, on ? look.accent : look.strong, S(1));
        if (on) {
            HGDIOBJ o = SelectObject(d, fIcon);
            SetTextColor(d, look.onAccent); DrawTextW(d, L"\xE73E", 1, &q, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
            SelectObject(d, o);
        }
        r.left = q.right + S(8);
        SetTextColor(d, look.text); DrawTextW(d, t, -1, &r, how);
    }
    return CDRF_SKIPDEFAULT;
}
static void layout(void) {
    LOGFONTW f = {0};
    if (fSmall) { DeleteObject(fSmall); DeleteObject(fBig); DeleteObject(fTitle); DeleteObject(fIcon); }
    int v = has_font(L"Segoe UI Variable Text");       /* Windows 11's font; Windows 10 has Segoe UI */
    f.lfQuality = CLEARTYPE_QUALITY;
    lstrcpyW(f.lfFaceName, has_font(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
    f.lfHeight = -S(12); fIcon = CreateFontIndirectW(&f);
    /* Fluent's type ramp: Body 14, Subtitle 20 semibold, Title Large 40 semibold */
    lstrcpyW(f.lfFaceName, v ? L"Segoe UI Variable Text" : L"Segoe UI");
    f.lfHeight = -S(14); fSmall = CreateFontIndirectW(&f);
    lstrcpyW(f.lfFaceName, v ? L"Segoe UI Variable Display" : L"Segoe UI");
    f.lfHeight = -S(20); f.lfWeight = 600; fTitle = CreateFontIndirectW(&f);
    f.lfHeight = -S(40); fBig = CreateFontIndirectW(&f);
    SendMessageW(chkAuto, WM_SETFONT, (WPARAM)fSmall, TRUE);
    SendMessageW(btnNew, WM_SETFONT, (WPARAM)fSmall, TRUE);
    static const int at[5][2] = {{20, 30}, {64, 22}, {84, 54}, {150, 24}, {186, 124}};
    for (int i = 0; i < 5; i++) {
        SendMessageW(txt[i], WM_SETFONT, (WPARAM)(i == 0 ? fTitle : i == 2 ? fBig : fSmall), TRUE);
        MoveWindow(txt[i], S(24), S(at[i][0]), S(352), S(at[i][1]), TRUE);
    }
    MoveWindow(chkAuto, S(21), S(319), S(196), S(34), TRUE);   /* 3 px all round for the focus ring */
    MoveWindow(btnNew, S(253), S(317), S(126), S(38), TRUE);
}
/* Text lives in real labels so Narrator can read it; only changed text is updated */
static void put(int i, const WCHAR *t) {
    WCHAR old[300];
    GetWindowTextW(txt[i], old, 300);
    if (lstrcmpW(old, t)) SetWindowTextW(txt[i], t);
}
static void refresh(void) {
    WCHAR t[200], ip[64], c[9], who[64]; int on;
    EnterCriticalSection(&lock);
    on = active != INVALID_SOCKET; memcpy(c, code, sizeof c); lstrcpynW(who, peer, 64);
    LeaveCriticalSection(&lock);
    my_ip(ip);
    if (on) wsprintfW(t, L"Phone connected (%s)", who); else lstrcpyW(t, L"Waiting for your phone");
    put(0, t);
    wsprintfW(t, L"%.4s %.4s", c, c + 4); put(2, t);
    wsprintfW(t, L"This PC's address: %s", ip); put(3, t);
}
static void show(void) { refresh(); ShowWindow(win, SW_SHOWNORMAL); SetForegroundWindow(win); }
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TASKBAR && m) { tray(NIM_ADD); return 0; }   /* Explorer restarted: put the icon back */
    switch (m) {
    case WM_CTLCOLORBTN: return (LRESULT)bBg;
    case WM_CTLCOLORSTATIC: {
        int i = 0; while (i < 5 && (HWND)l != txt[i]) i++;
        int card = i >= 1 && i <= 3;
        SetTextColor((HDC)w, i == 2 ? look.accent : i == 1 || i == 4 ? look.muted : look.text);
        SetBkColor((HDC)w, card ? look.card : look.bg);
        return (LRESULT)(card ? bCard : bBg); }
    case WM_ERASEBKGND: { RECT r; GetClientRect(h, &r); FillRect((HDC)w, &r, bBg); return 1; }
    case WM_PAINT: {                                /* the card behind the pairing code */
        PAINTSTRUCT p; HDC d = BeginPaint(h, &p);
        RECT r = {S(12), S(54), S(388), S(180)};
        if (!contrast) box(d, r, S(8), look.card, look.cardLine, S(1));
        EndPaint(h, &p); return 0; }
    case WM_NOTIFY: if (((NMHDR *)l)->code == (UINT)NM_CUSTOMDRAW) return draw_button((NMCUSTOMDRAW *)l); break;
    case WM_SETTINGCHANGE: case WM_THEMECHANGED: case WM_SYSCOLORCHANGE: theme(); break;
    case WM_STATE: tray(NIM_MODIFY); refresh(); return 0;
    case WM_TIMER:
        EnterCriticalSection(&lock);
        for (int b = 0; b < 3; b++) if (owed[b]) { held[b] = 1; button(b, 0); }
        LeaveCriticalSection(&lock);
        if (IsWindowVisible(h)) refresh();
        return 0;
    case WM_SETFOCUS: SetFocus(last ? last : chkAuto); return 0;
    case WM_DPICHANGED: {
        RECT *r = (RECT *)l; dpi = HIWORD(w); layout();
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        return 0; }
    case WM_TRAY:
        if (l == WM_LBUTTONUP) show();
        if (l == WM_RBUTTONUP) {
            POINT p; GetCursorPos(&p); HMENU q = CreatePopupMenu();
            AppendMenuW(q, 0, ID_OPEN, L"Open"); AppendMenuW(q, 0, ID_QUIT, L"Quit PC Remote");
            SetForegroundWindow(h); TrackPopupMenu(q, 0, p.x, p.y, 0, h, NULL); DestroyMenu(q);
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(w) == ID_AUTO) SendMessageW(chkAuto, BM_SETCHECK,
            autostart(1, SendMessageW(chkAuto, BM_GETCHECK, 0, 0) != BST_CHECKED), 0);
        if (LOWORD(w) == ID_NEW && MessageBoxW(h, L"Your phone will need the new code to connect again.",
            L"Make a new code?", MB_OKCANCEL) == IDOK) { load_code(1); refresh(); }
        if (LOWORD(w) == ID_OPEN) show();
        if (LOWORD(w) == IDCANCEL) ShowWindow(h, SW_HIDE);          /* Esc */
        if (LOWORD(w) == ID_QUIT) DestroyWindow(h);
        return 0;
    case WM_CLOSE: ShowWindow(h, SW_HIDE); return 0;
    case WM_ENDSESSION: if (w) { EnterCriticalSection(&lock); release_all(); pad_release(); LeaveCriticalSection(&lock); } return 0;
    case WM_DESTROY:
        EnterCriticalSection(&lock); release_all(); pad_release(); LeaveCriticalSection(&lock);
        tray(NIM_DELETE); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE in, HINSTANCE x, LPWSTR cmd, int sh) {
    (void)x; (void)sh;
    CreateMutexW(NULL, TRUE, L"PCRemoteSingle");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {         /* already running: just show it */
        HWND o = FindWindowW(L"PCRemoteWin", NULL);
        if (o) { AllowSetForegroundWindow(ASFW_ANY); PostMessageW(o, WM_COMMAND, ID_OPEN, 0); }
        return 0;
    }
    InitializeCriticalSection(&lock);
    InitializeCriticalSection(&txlock);
    lookEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    BCryptOpenAlgorithmProvider(&aAes, BCRYPT_AES_ALGORITHM, NULL, 0);
    BCryptSetProperty(aAes, BCRYPT_CHAINING_MODE, (BYTE *)BCRYPT_CHAIN_MODE_GCM, sizeof BCRYPT_CHAIN_MODE_GCM, 0);
    BCryptOpenAlgorithmProvider(&aHmac, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    setting(L"Id", pcid, 16, 0);
    load_code(0);

    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_port = htons(PORT); a.sin_addr.s_addr = INADDR_ANY;
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0), u = socket(AF_INET, SOCK_DGRAM, 0);
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 8) || bind(u, (struct sockaddr *)&a, sizeof a)) {
        MessageBoxW(NULL, L"Another program is already using port 48765. Close it and try again.", APP, MB_ICONERROR);
        return 1;
    }
    GpInput gi = {1, NULL, FALSE, FALSE}; ULONG_PTR gt;
    GdiplusStartup(&gt, &gi, NULL);
    WNDCLASSW c = {0};
    c.lpfnWndProc = proc; c.hInstance = in; c.lpszClassName = L"PCRemoteWin";
    c.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); c.hCursor = LoadCursorW(NULL, IDC_ARROW);
    c.hIcon = LoadIconW(in, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
    WM_TASKBAR = RegisterWindowMessageW(L"TaskbarCreated");
    dpi = GetDpiForSystem();
    DWORD ts = 0, tn = sizeof ts;
    if (!RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor", RRF_RT_REG_DWORD, NULL, &ts, &tn))
        textscale = (UINT)clampi((int)ts, 100, 175);
    DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = {0, 0, S(400), S(372)};
    AdjustWindowRectExForDpi(&r, st, FALSE, 0, dpi);
    win = CreateWindowW(c.lpszClassName, APP, st | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                        r.right - r.left, r.bottom - r.top, NULL, NULL, in, NULL);
    static const WCHAR *say[5] = {L"", L"Pairing code", L"", L"",
        L"Open PC Remote on your phone and type the code once. Both must be on the same router.\n\n"
        L"If Windows Firewall asks, allow access. Closing this window keeps the remote running by the clock."};
    for (int i = 0; i < 5; i++)
        txt[i] = CreateWindowW(L"STATIC", say[i], WS_CHILD | WS_VISIBLE | SS_NOPREFIX, 0, 0, 0, 0, win, NULL, in, NULL);
    chkAuto = CreateWindowW(L"BUTTON", L"&Start with Windows", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_CHECKBOX,
                            0, 0, 0, 0, win, (HMENU)ID_AUTO, in, NULL);
    btnNew = CreateWindowW(L"BUTTON", L"&New code", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, win, (HMENU)ID_NEW, in, NULL);
    SendMessageW(chkAuto, BM_SETCHECK, autostart(0, 0) ? autostart(1, 1) : 0, 0);  /* refresh the path if the exe moved */
    dpi = GetDpiForWindow(win);
    RECT wa;                                           /* large text must still fit a small screen */
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0))
        while (textscale > 100 && S(420) > wa.bottom - wa.top) textscale--;
    r = (RECT){0, 0, S(400), S(372)};
    AdjustWindowRectExForDpi(&r, st, FALSE, 0, dpi);
    SetWindowPos(win, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    layout();
    theme();
    games_start();
    CloseHandle(CreateThread(NULL, 0, acceptor, (LPVOID)s, 0, NULL));
    CloseHandle(CreateThread(NULL, 0, looker, NULL, 0, NULL));
    CloseHandle(CreateThread(NULL, 0, finder, (LPVOID)u, 0, NULL));
    tray(NIM_ADD);
    SetTimer(win, 1, 5000, NULL);
    if (!wcsstr(cmd, L"/tray")) show();
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        HWND f = GetFocus();
        if (f && IsChild(win, f)) last = f;
        if (!IsDialogMessageW(win, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    return 0;
}
