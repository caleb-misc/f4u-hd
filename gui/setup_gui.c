/* F4U AI HD setup (GUI, v2): looks at the screen, recommends a scale (A / B / C = x18 / x24 / x36) with examples, lets the player choose, and only then
 * copies the package from the folder of this program or downloads it (WinHTTP, resumable, SHA-256 checked), and installs it into the game folder.
 * Win32 only, no dependencies. Build: see build_gui.sh.
 *   install: winmm.dll + f4u_hd\x<scale>\*.bin + options.txt (never overwritten) + f4u_hd\INSTALLED_BY_HD.txt; a foreign winmm.dll is kept as winmm.dll.hd_backup
 *   remove : our winmm.dll, f4u_hd, f4u_blitlog; the backup is restored
 *   verify : SHA-256 of every installed file against manifest.json of the chosen scale
 * Source of the files, in this order: a package folder next to this program (F4U_HD_x<scale>_*, or this folder itself) with a manifest.json; else the base URL in
 * download_url.txt next to this program (or /source:URL) where <base>/x<scale>/manifest.json and <base>/x<scale>/<file> are served. Nothing else is sent anywhere.
 * The game folder can be typed, browsed or dropped on the window; a folder that needs administrator rights is announced in advance. */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <ctype.h>
#include "lzmadec.h"

enum { ID_PATH = 101, ID_BROWSE, ID_INSTALL, ID_REMOVE, ID_VERIFY, ID_STATUS, ID_BAR, ID_LOG, ID_SCREEN, ID_HOW, ID_RA, ID_RB, ID_RC, ID_LANG, ID_PREVIEW, ID_SUPPORT, ID_CHECK };
#define WM_LOGLINE (WM_APP + 1)
#define WM_PROGRESS (WM_APP + 2)
#define WM_DONE (WM_APP + 3)
#define WM_AUTO (WM_APP + 4)
#define MAXFILES 64

typedef struct { wchar_t rel[260]; char hash[65]; ULONGLONG size; } Item;

typedef struct { wchar_t file[120]; ULONGLONG size; char hash[65]; } Vol;
#define MAXVOLS 64
static Vol vols[MAXVOLS];
static int nvols = 0;
static ULONGLONG compbytes = 0;
static char pkgver[64] = "", avail_ver[64] = "";   /* version of the manifest that was loaded last; version known to be available online for avail_scale */
static int avail_scale = 0;

static const int SCALES[3] = { 18, 24, 36 };
static const double SIZE_GB[3] = { 5.4, 9.6, 21.7 };

static HWND hMain, hPath, hBrowse, hInstall, hRemove, hVerify, hStatus, hBar, hLog, hScreen, hRadio[3], hLang, hPreview, hSupport, hStep2, hRec, hStep3, hCheck;
static HFONT hFont;
static int scr_mon = 0, scr_mons = 1, user_picked = 0, force_pick = 0;   /* monitor number (DISPLAYn), number of monitors, the player chose a scale by hand, /scale: given */
static int open_prev = 0, zh = 1, scale = 0, nitems = 0, busy = 0, auto_action = 0, auto_quit = 0, exit_code = 0, recommended = 0, remote = 0;
static wchar_t pkg[MAX_PATH], srcdir[MAX_PATH], gamedir[MAX_PATH], baseurl[512];
static Item items[MAXFILES];
static ULONGLONG totalbytes = 0;
static int dpi = 96, scr_w = 0, scr_h = 0, scr_pct = 100;

#define S(x) MulDiv((x), dpi, 96)
static const wchar_t *T(const wchar_t *c, const wchar_t *e) { return zh ? c : e; }

static void logline(const wchar_t *fmt, ...) {
    wchar_t *b = (wchar_t *)malloc(1100 * sizeof(wchar_t));
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(b, 1000, fmt, ap);
    va_end(ap);
    b[1000] = 0;
    wcscat(b, L"\r\n");
    PostMessageW(hMain, WM_LOGLINE, 0, (LPARAM)b);
}
static void progress(ULONGLONG done, ULONGLONG total) { PostMessageW(hMain, WM_PROGRESS, (WPARAM)(total ? (done * 1000 / total) : 0), 0); }

static int file_exists(const wchar_t *p) { return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }
static void join(wchar_t *out, const wchar_t *a, const wchar_t *b) { swprintf(out, MAX_PATH, L"%ls\\%ls", a, b); }

static void make_dirs(const wchar_t *file) {
    wchar_t p[MAX_PATH];
    wcsncpy(p, file, MAX_PATH - 1);
    p[MAX_PATH - 1] = 0;
    for (wchar_t *c = p + 3; *c; c++) if (*c == L'\\') { *c = 0; CreateDirectoryW(p, NULL); *c = L'\\'; }
}

static void delete_tree(const wchar_t *dir) {
    wchar_t pat[MAX_PATH];
    join(pat, dir, L"*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            wchar_t p[MAX_PATH];
            join(p, dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) delete_tree(p);
            else { SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL); DeleteFileW(p); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

static int game_running(void) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    int found = 0;
    for (BOOL ok = Process32FirstW(s, &pe); ok; ok = Process32NextW(s, &pe)) if (!_wcsicmp(pe.szExeFile, L"Fantasy4U.exe")) found = 1;
    CloseHandle(s);
    return found;
}

static int is_elevated(void) {
    HANDLE t;
    TOKEN_ELEVATION e;
    DWORD n;
    int r = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) {
        if (GetTokenInformation(t, TokenElevation, &e, sizeof e, &n)) r = e.TokenIsElevated;
        CloseHandle(t);
    }
    return r;
}

/* can files be created in this folder with the rights this program has (a game under C:\Program Files needs administrator rights) */
static int can_write(const wchar_t *dir) {
    wchar_t p[MAX_PATH];
    join(p, dir, L"f4u_hd_write_test.tmp");
    HANDLE h = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(h);
    return 1;
}

static int valid_game(const wchar_t *d) {
    wchar_t p[MAX_PATH];
    if (!d[0]) return 0;
    join(p, d, L"F4U.bin");
    return file_exists(p);
}

/* ---- the screen and the recommendation ----
 * The HD picture is the 800 x 600 game picture times the scale: x18 = 1440 x 1080, x24 = 1920 x 1440, x36 = 2880 x 2160. It is sharpest when that height is about the height of the
 * screen (or of the game window): 1080 lines -> A, 1440 lines -> B, 2160 lines -> C. A bigger scale on a smaller screen is only slower. */
static int recommend(int h) { return h <= 1200 ? 0 : h <= 1700 ? 1 : 2; }

/* ---- the manifest (JSON written by build_package.py, one key per line) ---- */
static int parse_manifest(const char *j) {
    nitems = 0;
    totalbytes = 0;
    pkgver[0] = 0;
    {
        const char *v = strstr(j, "\"version\":");
        if (v) {
            const char *q = strchr(v + 10, '"');
            if (q) { q++; int n = 0; while (*q && *q != '"' && n < 60) pkgver[n++] = *q++; pkgver[n] = 0; }
        }
    }
    const char *p = j;
    while (nitems < MAXFILES && (p = strstr(p, "\"file\":"))) {
        p += 7;
        const char *q = strchr(p, '"');
        if (!q) break;
        q++;
        char rel[300];
        int n = 0;
        while (*q && *q != '"' && n < 290) {
            if (*q == '\\' && q[1] == '\\') { rel[n++] = '\\'; q += 2; }
            else if (*q == '\\' && q[1] == '/') { rel[n++] = '/'; q += 2; }
            else rel[n++] = *q++;
        }
        rel[n] = 0;
        const char *sz = strstr(q, "\"size\":"), *hs = strstr(q, "\"sha256\":");
        if (!sz || !hs) return 0;
        Item *it = &items[nitems];
        MultiByteToWideChar(CP_UTF8, 0, rel, -1, it->rel, 260);
        for (wchar_t *c = it->rel; *c; c++) if (*c == L'/') *c = L'\\';
        it->size = _strtoui64(sz + 7, NULL, 10);
        const char *hq = strchr(hs + 9, '"');
        if (!hq || strlen(hq + 1) < 64) return 0;
        memcpy(it->hash, hq + 1, 64);
        it->hash[64] = 0;
        totalbytes += it->size;
        nitems++;
        p = hs + 9;
    }
    return nitems > 0;
}

static char *read_file_text(const wchar_t *p) {
    FILE *f = _wfopen(p, L"rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = (char *)malloc(n + 1);
    size_t k = fread(b, 1, n, f);
    b[k] = 0;
    fclose(f);
    return b;
}

/* ---- WinHTTP ---- */
/* Where the files are downloaded from when neither /source: nor download_url.txt says otherwise: the newest release of the public repository. */
#define DEFAULT_SOURCE L"https://github.com/caleb-misc/f4u-hd/releases/latest/download"
static HINTERNET h_session = NULL;
/* Test mode for a PRIVATE GitHub release (source github://<owner>/<repo>/<tag>, token in the environment variable F4U_HD_TOKEN, never stored): asset names are looked up through the API
 * and downloaded from api.github.com with the token; the redirect to the storage server is followed by hand WITHOUT the token. A public release needs none of this. */
static char gh_token[300] = "";
static struct { wchar_t name[120]; wchar_t url[220]; } gh_map[100];
static int gh_n = 0, gh_loaded = 0;
static int http_open(const wchar_t *url, ULONGLONG from, HINTERNET *hc, HINTERNET *hr, DWORD *status) {
    URL_COMPONENTS uc;
    wchar_t host[256], path[1024];
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(url, 0, 0, &uc)) return 0;
    if (!h_session) {
        h_session = WinHttpOpen(L"F4U-HD-Setup/2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (h_session) {   /* Windows 7 needs TLS 1.2 asked for by hand (it works there with SP1 and update KB3140245); older flags are the fallback */
            DWORD proto = 0x800 | 0x200 | 0x80;
            if (!WinHttpSetOption(h_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof proto)) { proto = 0x200 | 0x80; WinHttpSetOption(h_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof proto); }
        }
    }
    if (!h_session) return 0;
    *hc = WinHttpConnect(h_session, host, uc.nPort, 0);
    if (!*hc) return 0;
    *hr = WinHttpOpenRequest(*hc, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!*hr) { WinHttpCloseHandle(*hc); return 0; }
    if (from > 0) {
        wchar_t hdr[80];
        swprintf(hdr, 80, L"Range: bytes=%I64u-", from);
        WinHttpAddRequestHeaders(*hr, hdr, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
    }
    int api = gh_token[0] && !_wcsicmp(host, L"api.github.com");
    if (api) {
        wchar_t hdr[420];
        swprintf(hdr, 420, L"Authorization: Bearer %hs", gh_token);
        WinHttpAddRequestHeaders(*hr, hdr, (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        WinHttpAddRequestHeaders(*hr, wcsstr(path, L"/releases/assets/") ? L"Accept: application/octet-stream" : L"Accept: application/vnd.github+json", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        DWORD pol = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(*hr, WINHTTP_OPTION_REDIRECT_POLICY, &pol, sizeof pol);
    }
    if (!WinHttpSendRequest(*hr, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(*hr, NULL)) { WinHttpCloseHandle(*hr); WinHttpCloseHandle(*hc); return 0; }
    DWORD sl = sizeof(DWORD);
    *status = 0;
    WinHttpQueryHeaders(*hr, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, status, &sl, WINHTTP_NO_HEADER_INDEX);
    if (api && (*status == 301 || *status == 302 || *status == 303 || *status == 307 || *status == 308)) {
        wchar_t loc[1600];
        DWORD ll = sizeof loc;
        if (WinHttpQueryHeaders(*hr, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc, &ll, WINHTTP_NO_HEADER_INDEX)) {
            WinHttpCloseHandle(*hr);
            WinHttpCloseHandle(*hc);
            return http_open(loc, from, hc, hr, status);   /* another host: no token goes with it */
        }
    }
    return 1;
}

static char *http_text(const wchar_t *url) {
    HINTERNET c, r;
    DWORD st;
    if (!http_open(url, 0, &c, &r, &st)) { logline(L"HTTP: cannot connect (error %lu): %ls", GetLastError(), url); return NULL; }
    if (st != 200) { logline(L"HTTP: answer %lu: %ls", st, url); WinHttpCloseHandle(r); WinHttpCloseHandle(c); return NULL; }
    char *b = (char *)malloc(1 << 20);
    size_t n = 0;
    DWORD got;
    while (n < (1 << 20) - 1 && WinHttpReadData(r, b + n, (DWORD)((1 << 20) - 1 - n), &got) && got) n += got;
    b[n] = 0;
    WinHttpCloseHandle(r);
    WinHttpCloseHandle(c);
    return b;
}

/* github://<owner>/<repo>/<tag>: the assets of that release by name (needs the token) */
static void gh_load(void) {
    if (gh_loaded) return;
    gh_loaded = 1;
    wchar_t o[100] = L"", r[100] = L"", tag[100] = L"", u[400];
    if (swscanf(baseurl + 9, L"%99l[^/]/%99l[^/]/%99ls", o, r, tag) != 3) { logline(L"github:// address not understood: %ls", baseurl); return; }
    if (!gh_token[0]) logline(L"No token in F4U_HD_TOKEN (needed for a private release).");
    swprintf(u, 400, L"https://api.github.com/repos/%ls/%ls/releases/tags/%ls", o, r, tag);
    char *j = http_text(u);
    if (!j) return;
    const char *p = j;
    while (gh_n < 100 && (p = strstr(p, "/releases/assets/"))) {
        const char *s = p;
        while (s > j && s[-1] != '"') s--;
        const char *e = p + 17;
        while (*e >= '0' && *e <= '9') e++;
        char url[300], nm[200];
        int n = (int)(e - s);
        if (n > 290) break;
        memcpy(url, s, n);
        url[n] = 0;
        const char *q = strstr(e, "\"name\":\"");
        if (!q) break;
        q += 8;
        int k = 0;
        while (*q && *q != '"' && k < 190) nm[k++] = *q++;
        nm[k] = 0;
        MultiByteToWideChar(CP_UTF8, 0, nm, -1, gh_map[gh_n].name, 120);
        MultiByteToWideChar(CP_UTF8, 0, url, -1, gh_map[gh_n].url, 220);
        gh_n++;
        p = e;
    }
    free(j);
}

static void url_of(wchar_t *out, int n, const wchar_t *name) {
    if (!_wcsnicmp(baseurl, L"github://", 9)) {
        gh_load();
        out[0] = 0;
        for (int i = 0; i < gh_n; i++) if (!_wcsicmp(gh_map[i].name, name)) { wcsncpy(out, gh_map[i].url, n - 1); out[n - 1] = 0; }
        return;
    }
    swprintf(out, n, L"%ls/%ls", baseurl, name);
    for (wchar_t *c = out; *c; c++) if (*c == L'\\') *c = L'/';
}

/* assets_x<scale>.json (make_assets.py): raw_bytes, compressed_bytes and the volumes (file, size, sha256) */
static int parse_assets(const char *j) {
    nvols = 0;
    compbytes = 0;
    const char *p = strstr(j, "\"volumes\":");
    if (!p) return 0;
    while (nvols < MAXVOLS && (p = strstr(p, "\"file\":"))) {
        p += 7;
        const char *q = strchr(p, '"');
        if (!q) return 0;
        q++;
        char nm[200];
        int n = 0;
        while (*q && *q != '"' && n < 190) nm[n++] = *q++;
        nm[n] = 0;
        const char *sz = strstr(q, "\"size\":"), *hs = strstr(q, "\"sha256\":");
        if (!sz || !hs) return 0;
        Vol *v = &vols[nvols];
        MultiByteToWideChar(CP_UTF8, 0, nm, -1, v->file, 120);
        v->size = _strtoui64(sz + 7, NULL, 10);
        const char *hq = strchr(hs + 9, '"');
        if (!hq || strlen(hq + 1) < 64) return 0;
        memcpy(v->hash, hq + 1, 64);
        v->hash[64] = 0;
        compbytes += v->size;
        nvols++;
        p = hs + 9;
    }
    return nvols > 0;
}

/* ---- the source of the chosen scale: a local package or the download address ---- */
static int load_local(int sc) {
    wchar_t p[MAX_PATH], pat[MAX_PATH];
    nitems = 0;
    remote = 0;
    srcdir[0] = 0;
    /* this folder itself, then F4U_HD_x<scale>_* next to this program */
    swprintf(p, MAX_PATH, L"%ls\\f4u_hd\\x%d", pkg, sc);
    if (file_exists(p)) {
        join(p, pkg, L"manifest.json");
        char *j = read_file_text(p);
        if (j) { int ok = parse_manifest(j); free(j); if (ok) { wcscpy(srcdir, pkg); return 1; } }
    }
    swprintf(pat, MAX_PATH, L"%ls\\F4U_HD_x%d_*", pkg, sc);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            wchar_t d[MAX_PATH];
            join(d, pkg, fd.cFileName);
            join(p, d, L"manifest.json");
            char *j = read_file_text(p);
            if (j) { int ok = parse_manifest(j); free(j); if (ok) { wcscpy(srcdir, d); FindClose(h); return 1; } }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    {   /* volumes downloaded by hand (for example from another site) and put next to this program: assets_x<scale>.json, manifest_x<scale>.json and the .lzma.NNN files */
        wchar_t nm[80];
        swprintf(nm, 80, L"manifest_x%d.json", sc);
        join(p, pkg, nm);
        char *j = read_file_text(p);
        int ok = 0;
        if (j) { ok = parse_manifest(j); free(j); }
        if (ok) {
            swprintf(nm, 80, L"assets_x%d.json", sc);
            join(p, pkg, nm);
            j = read_file_text(p);
            ok = 0;
            if (j) { ok = parse_assets(j); free(j); }
        }
        if (ok) { remote = 2; wcscpy(srcdir, pkg); return 1; }
    }
    return 0;
}

static int load_source(int sc) {
    if (load_local(sc)) return 1;
    if (baseurl[0]) {
        wchar_t u[1200], nm[80];
        swprintf(nm, 80, L"manifest_x%d.json", sc);
        url_of(u, 1200, nm);
        char *j = http_text(u);
        int ok = 0;
        if (j) { ok = parse_manifest(j); free(j); }
        if (ok) {
            swprintf(nm, 80, L"assets_x%d.json", sc);
            url_of(u, 1200, nm);
            j = http_text(u);
            ok = 0;
            if (j) { ok = parse_assets(j); free(j); }
        }
        if (ok) { remote = 1; return 1; }
        logline(T(L"無法從下載網址取得 x%d 的檔案清單：%ls", L"Could not get the file list of x%d from the download address: %ls"), sc, baseurl);
        return 0;
    }
    logline(T(L"這個資料夾裡沒有 x%d 的安裝套件，也還沒有設定下載網址（download_url.txt）。", L"The folder has no x%d package and no download address is set (download_url.txt)."), sc);
    return 0;
}

static void marker_text(const wchar_t *d, wchar_t *out, int n) {
    wchar_t p[MAX_PATH];
    join(p, d, L"f4u_hd\\INSTALLED_BY_HD.txt");
    out[0] = 0;
    FILE *f = _wfopen(p, L"rb");
    if (!f) return;
    char b[200];
    size_t k = fread(b, 1, sizeof b - 1, f);
    b[k] = 0;
    fclose(f);
    b[strcspn(b, "\r\n")] = 0;
    MultiByteToWideChar(CP_ACP, 0, b, -1, out, n);
}

static void cleaned_path(wchar_t *d) {
    GetWindowTextW(hPath, d, MAX_PATH);
    size_t n = wcslen(d);
    if (d[0] == L'"') { memmove(d, d + 1, n * sizeof(wchar_t)); n--; }
    while (n > 3 && (d[n - 1] == L'\\' || d[n - 1] == L'"')) d[--n] = 0;
}

static int chosen(void) {
    for (int i = 0; i < 3; i++) if (SendMessageW(hRadio[i], BM_GETCHECK, 0, 0) == BST_CHECKED) return SCALES[i];
    return 0;
}

/* f4u_hd\INSTALLED_BY_HD.txt: "F4U AI HD scale x18" and, since v43r1, "version v43r1" */
static int marker_info(const wchar_t *d, int *sc, char *ver) {
    wchar_t p[MAX_PATH];
    join(p, d, L"f4u_hd\\INSTALLED_BY_HD.txt");
    char *t = read_file_text(p);
    *sc = 0;
    ver[0] = 0;
    if (!t) return 0;
    const char *s = strstr(t, "scale x");
    if (s) *sc = atoi(s + 7);
    const char *v = strstr(t, "version ");
    if (v) { int n = 0; v += 8; while (*v && *v != '\r' && *v != '\n' && n < 60) ver[n++] = *v++; ver[n] = 0; }
    free(t);
    return 1;
}

/* compares versions like v43r1 and v44r2 by their numbers: < 0 older, 0 the same, > 0 newer */
static int ver_cmp(const char *a, const char *b) {
    for (;;) {
        while (*a && !isdigit((unsigned char)*a)) a++;
        while (*b && !isdigit((unsigned char)*b)) b++;
        if (!*a && !*b) return 0;
        long x = *a ? strtol(a, (char **)&a, 10) : 0, y = *b ? strtol(b, (char **)&b, 10) : 0;
        if (x != y) return x < y ? -1 : 1;
    }
}

static void wide_of(const char *s, wchar_t *w, int n) { MultiByteToWideChar(CP_ACP, 0, s, -1, w, n); }

/* the version that can be installed for the chosen scale: from the package or volumes next to this program, else what the last update check found; src = 1 local, 2 online */
static int available_version(int sc, char *ver) {
    ver[0] = 0;
    if (!sc) return 0;
    if (!busy && load_local(sc) && pkgver[0]) { strcpy(ver, pkgver); return 1; }
    if (avail_scale == sc && avail_ver[0]) { strcpy(ver, avail_ver); return 2; }
    return 0;
}

static void update_status(void) {
    wchar_t d[MAX_PATH], msg[1200], w1[80], w2[80];
    cleaned_path(d);
    if (!d[0]) swprintf(msg, 1200, L"%ls", T(L"請選擇遊戲資料夾（有 F4U.bin 的那個）", L"Choose the game folder (the one with F4U.bin)"));
    else if (!valid_game(d)) swprintf(msg, 1200, L"%ls", T(L"這不是遊戲資料夾（找不到 F4U.bin）", L"Not a game folder (F4U.bin not found)"));
    else {
        int isc = 0;
        char iver[64], aver[64];
        int has = marker_info(d, &isc, iver);
        wide_of(iver, w1, 80);
        if (has) swprintf(msg, 1200, T(L"遊戲資料夾正確。已安裝 AI HD：x%d，版本 %ls。", L"Game folder found. AI HD installed: x%d, version %ls."), isc, iver[0] ? w1 : T(L"（舊的安裝，沒有記錄版本）", L"(an older install without a recorded version)"));
        else swprintf(msg, 1200, L"%ls", T(L"遊戲資料夾正確。尚未安裝 HD。", L"Game folder found. HD is not installed."));
        int sc = chosen();
        int src = available_version(sc, aver);
        if (sc && src) {
            wide_of(aver, w2, 80);
            wchar_t l2[400];
            swprintf(l2, 400, T(L"\n可安裝：x%d 版本 %ls（%ls）", L"\nAvailable: x%d version %ls (%ls)"), sc, w2, src == 1 ? T(L"本資料夾", L"this folder") : T(L"網路", L"online"));
            wcscat(msg, l2);
            if (has && isc == sc) {
                int c = iver[0] ? ver_cmp(iver, aver) : -1;
                wcscat(msg, c < 0 ? T(L" → 有新版本，按「更新」就會換成新版", L" -> a newer version is available; press Update") : c == 0 ? T(L" → 已是最新版", L" -> up to date") : T(L" → 已安裝的版本比較新", L" -> the installed version is newer"));
            } else if (has) {
                swprintf(l2, 400, T(L" → 按「安裝」會把 x%d 換成 x%d", L" -> Install will switch x%d to x%d"), isc, sc);
                wcscat(msg, l2);
            }
        } else if (sc && baseurl[0]) wcscat(msg, T(L"\n可安裝的版本：還不知道，按「檢查更新」向網路查詢。", L"\nAvailable version: not known yet; press Check for updates to ask the network."));
        if (!can_write(d)) {
            wcscat(msg, is_elevated() ? T(L"\n⚠ 即使是系統管理員也無法寫入這個資料夾，請檢查資料夾權限。", L"\nWARNING: this folder cannot be written even as administrator; check its permissions.")
                                      : T(L"\n⚠ 這個資料夾需要系統管理員權限才能寫入；按「安裝」「移除」時會請你以系統管理員身分重新開啟本程式（會跳出 Windows 的權限詢問）。", L"\nWARNING: this folder needs administrator rights to write; Install / Remove will ask to reopen this program as administrator (Windows will show a permission prompt)."));
        }
    }
    SetWindowTextW(hStatus, msg);
}


/* ---- worker: copy or download, then install ---- */
static DWORD CALLBACK copy_cb(LARGE_INTEGER total, LARGE_INTEGER done, LARGE_INTEGER st, LARGE_INTEGER sd, DWORD sn, DWORD reason, HANDLE a, HANDLE b, LPVOID user) {
    ULONGLONG *base = (ULONGLONG *)user;
    progress(base[0] + (ULONGLONG)done.QuadPart, base[1]);
    return PROGRESS_CONTINUE;
}

static int same_file(const wchar_t *a, const wchar_t *b) {
    WIN32_FILE_ATTRIBUTE_DATA x, y;
    if (!GetFileAttributesExW(a, GetFileExInfoStandard, &x) || !GetFileAttributesExW(b, GetFileExInfoStandard, &y)) return 0;
    return x.nFileSizeHigh == y.nFileSizeHigh && x.nFileSizeLow == y.nFileSizeLow && CompareFileTime(&x.ftLastWriteTime, &y.ftLastWriteTime) == 0;
}

static ULONGLONG file_size(const wchar_t *p) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p, GetFileExInfoStandard, &a)) return (ULONGLONG)-1;
    return ((ULONGLONG)a.nFileSizeHigh << 32) | a.nFileSizeLow;
}

static int sha256_file(const wchar_t *p, char *hex, ULONGLONG *doneall, ULONGLONG total) {
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    HCRYPTPROV prov;
    HCRYPTHASH h;
    if (!CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) { CloseHandle(f); return 0; }
    CryptCreateHash(prov, CALG_SHA_256, 0, 0, &h);
    static unsigned char buf[8 << 20];
    DWORD n;
    while (ReadFile(f, buf, sizeof buf, &n, NULL) && n) {
        CryptHashData(h, buf, n, 0);
        if (doneall) { *doneall += n; progress(*doneall, total); }
    }
    unsigned char d[32];
    DWORD dl = 32;
    CryptGetHashParam(h, HP_HASHVAL, d, &dl, 0);
    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", d[i]);
    CryptDestroyHash(h);
    CryptReleaseContext(prov, 0);
    CloseHandle(f);
    return 1;
}

/* downloads one file to dst (through dst.part, resumable), checks size and SHA-256, adds its size to *done */
static int download_file(const wchar_t *url, const wchar_t *dst, ULONGLONG size, const char *hash, const wchar_t *shown, ULONGLONG *done, ULONGLONG total) {
    wchar_t part[MAX_PATH + 8];
    swprintf(part, MAX_PATH + 8, L"%ls.part", dst);
    make_dirs(dst);
    for (int attempt = 0; attempt < 4; attempt++) {
        ULONGLONG have = file_size(part);
        if (have == (ULONGLONG)-1) have = 0;
        if (have > size) { DeleteFileW(part); have = 0; }
        HINTERNET c = NULL, r = NULL;
        DWORD st = 0;
        if (have < size) {
            if (!http_open(url, have, &c, &r, &st)) { logline(T(L"連線失敗，重試（%d）……", L"Connection failed, retrying (%d) ..."), attempt + 1); Sleep(1500); continue; }
            if (st == 200 && have > 0) have = 0;                  /* the server ignored the range: start again */
            if (st != 200 && st != 206) { WinHttpCloseHandle(r); WinHttpCloseHandle(c); logline(T(L"伺服器回應 %lu：%ls", L"Server answered %lu: %ls"), st, shown); if (st == 404) return 0; Sleep(1500); continue; }
            HANDLE f = CreateFileW(part, GENERIC_WRITE, 0, NULL, have ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (f == INVALID_HANDLE_VALUE) { WinHttpCloseHandle(r); WinHttpCloseHandle(c); logline(T(L"無法寫入 %ls（錯誤 %lu）", L"Cannot write %ls (error %lu)"), shown, GetLastError()); return 0; }
            LARGE_INTEGER pos;
            pos.QuadPart = have;
            SetFilePointerEx(f, pos, NULL, FILE_BEGIN);
            SetEndOfFile(f);
            static char buf[256 << 10];
            DWORD got, wr;
            ULONGLONG got_total = have;
            while (WinHttpReadData(r, buf, sizeof buf, &got) && got) {
                WriteFile(f, buf, got, &wr, NULL);
                got_total += got;
                progress(*done + got_total, total);
            }
            CloseHandle(f);
            WinHttpCloseHandle(r);
            WinHttpCloseHandle(c);
        }
        if (file_size(part) != size) { logline(T(L"%ls 還沒收完，繼續（%d）……", L"%ls is not complete, continuing (%d) ..."), shown, attempt + 1); continue; }
        char hex[65];
        if (!sha256_file(part, hex, NULL, 0) || _stricmp(hex, hash)) { logline(T(L"%ls 的檢查碼不符，重新下載。", L"Checksum of %ls does not match, downloading again."), shown); DeleteFileW(part); continue; }
        SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(dst);
        if (!MoveFileW(part, dst)) { logline(T(L"無法完成 %ls（錯誤 %lu）", L"Cannot finish %ls (error %lu)"), shown, GetLastError()); return 0; }
        *done += size;
        return 1;
    }
    logline(T(L"下載失敗：%ls", L"Download failed: %ls"), shown);
    return 0;
}

/* ---- unpacking the volumes: one LZMA stream of  u16 name length, name, u64 size, data  records ---- */
typedef struct {
    wchar_t dir[MAX_PATH];
    int vi;
    HANDLE f;
    unsigned char buf[4 << 20];
} VolSrc;
static int vol_refill(void *c, const unsigned char **b, size_t *n) {
    VolSrc *s = (VolSrc *)c;
    for (;;) {
        if (s->f == INVALID_HANDLE_VALUE) {
            if (s->vi >= nvols) return 0;
            wchar_t p[MAX_PATH];
            join(p, s->dir, vols[s->vi++].file);
            s->f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
            if (s->f == INVALID_HANDLE_VALUE) return 0;
        }
        DWORD k = 0;
        if (ReadFile(s->f, s->buf, sizeof s->buf, &k, NULL) && k) { *b = s->buf; *n = k; return 1; }
        CloseHandle(s->f);
        s->f = INVALID_HANDLE_VALUE;
    }
}

typedef struct {
    int st, hn, nwritten, bad;
    unsigned char hdr[300];
    ULONGLONG left, done, total, basebytes;
    HANDLE f;
    HCRYPTPROV prov;
    HCRYPTHASH h;
    const Item *it;
    int skip;
} Ex;

static void ex_close(Ex *e) {
    if (e->f != INVALID_HANDLE_VALUE) { CloseHandle(e->f); e->f = INVALID_HANDLE_VALUE; }
    if (e->h) {
        unsigned char d[32];
        DWORD dl = 32;
        char hex[65];
        CryptGetHashParam(e->h, HP_HASHVAL, d, &dl, 0);
        for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", d[i]);
        CryptDestroyHash(e->h);
        e->h = 0;
        if (e->it && _stricmp(hex, e->it->hash)) { logline(T(L"解開後的檢查碼不符：%ls", L"Checksum mismatch after unpacking: %ls"), e->it->rel); e->bad = 1; }
    }
}

static int ex_sink(void *c, const unsigned char *d, size_t n) {
    Ex *e = (Ex *)c;
    while (n) {
        if (e->st == 0) {            /* name length */
            size_t k = 2 - e->hn < n ? 2 - e->hn : n;
            memcpy(e->hdr + e->hn, d, k); e->hn += (int)k; d += k; n -= k;
            if (e->hn == 2) { e->left = e->hdr[0] | (e->hdr[1] << 8); e->hn = 0; e->st = 1; if (e->left > 280) return 0; }
        } else if (e->st == 1) {     /* name */
            size_t k = e->left - e->hn < n ? (size_t)(e->left - e->hn) : n;
            memcpy(e->hdr + 2 + e->hn, d, k); e->hn += (int)k; d += k; n -= k;
            if ((ULONGLONG)e->hn == e->left) { e->st = 2; e->hdr[2 + e->hn] = 0; e->left = e->hn; e->hn = 0; }
        } else if (e->st == 2) {     /* size, then open the file */
            int nl = (int)e->left;
            size_t k = 8 - e->hn < n ? 8 - e->hn : n;
            memcpy(e->hdr + 2 + nl + 1 + e->hn, d, k); e->hn += (int)k; d += k; n -= k;
            if (e->hn == 8) {
                ULONGLONG sz = 0;
                for (int i = 0; i < 8; i++) sz |= (ULONGLONG)e->hdr[2 + nl + 1 + i] << (8 * i);
                wchar_t rel[260], dst[MAX_PATH];
                MultiByteToWideChar(CP_UTF8, 0, (char *)e->hdr + 2, -1, rel, 260);
                if (wcsstr(rel, L"..") || rel[0] == L'\\' || rel[1] == L':') { logline(T(L"套件裡有不安全的檔名：%ls", L"Unsafe file name in the package: %ls"), rel); return 0; }
                e->it = NULL;
                for (int i = 0; i < nitems; i++) if (!_wcsicmp(items[i].rel, rel)) e->it = &items[i];
                if (!e->it) { logline(T(L"套件裡有清單沒有的檔案：%ls", L"File not in the list: %ls"), rel); return 0; }
                join(dst, gamedir, rel);
                e->skip = !wcscmp(rel, L"f4u_hd\\options.txt") && file_exists(dst);
                e->f = INVALID_HANDLE_VALUE;
                if (!e->skip) {
                    make_dirs(dst);
                    SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
                    e->f = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
                    if (e->f == INVALID_HANDLE_VALUE) { logline(T(L"無法寫入 %ls（錯誤 %lu）%ls", L"Cannot write %ls (error %lu)%ls"), rel, GetLastError(), !wcscmp(rel, L"winmm.dll") ? T(L" 遊戲還在執行嗎？", L" Is the game still running?") : L""); return 0; }
                    CryptCreateHash(e->prov, CALG_SHA_256, 0, 0, &e->h);
                }
                logline(L"  %ls", rel);
                e->left = sz; e->hn = 0; e->st = 3;
                if (sz == 0) { ex_close(e); e->nwritten++; e->st = 0; }
            }
        } else {                     /* data */
            size_t k = e->left < n ? (size_t)e->left : n;
            if (e->f != INVALID_HANDLE_VALUE) {
                DWORD wr;
                if (!WriteFile(e->f, d, (DWORD)k, &wr, NULL) || wr != k) { logline(T(L"寫入失敗（磁碟滿了嗎？）", L"Write failed (is the disk full?)")); return 0; }
                CryptHashData(e->h, d, (DWORD)k, 0);
            }
            d += k; n -= k; e->left -= k; e->done += k;
            progress(e->basebytes + e->done, e->basebytes + e->total);
            if (!e->left) { ex_close(e); e->nwritten++; e->st = 0; if (e->bad) return 0; }
        }
    }
    return 1;
}

/* download the volumes, check them, unpack into the game folder; returns 1 on success */
static int install_remote(void) {
    wchar_t dld[MAX_PATH], vp[MAX_PATH], url[1200];
    if (remote == 2) wcscpy(dld, srcdir);   /* volumes already on this PC next to the program: checked, not downloaded, not deleted afterwards */
    else {
        join(dld, gamedir, L"f4u_hd\\_download");
        make_dirs(dld);
        CreateDirectoryW(dld, NULL);
    }
    ULONGLONG total = compbytes + totalbytes, done = 0;
    for (int i = 0; i < nvols; i++) {
        join(vp, dld, vols[i].file);
        url_of(url, 1200, vols[i].file);
        char hex[65];
        if (remote == 2) {
            if (file_size(vp) != vols[i].size || !sha256_file(vp, hex, &done, total) || _stricmp(hex, vols[i].hash)) { logline(T(L"分卷檔 %ls 不存在或內容不對（請重新下載這個檔案）。", L"Volume %ls is missing or wrong (download that file again)."), vols[i].file); return 0; }
            logline(T(L"分卷檔 %ls 檢查碼正確。", L"Volume %ls checked."), vols[i].file);
            continue;
        }
        if (file_size(vp) == vols[i].size && sha256_file(vp, hex, NULL, 0) && !_stricmp(hex, vols[i].hash)) { done += vols[i].size; progress(done, total); logline(T(L"%ls 已經下載好了。", L"%ls is already downloaded."), vols[i].file); continue; }
        logline(T(L"下載 %ls（%d / %d，%.2f GB）", L"Downloading %ls (%d / %d, %.2f GB)"), vols[i].file, i + 1, nvols, vols[i].size / 1e9);
        if (!download_file(url, vp, vols[i].size, vols[i].hash, vols[i].file, &done, total)) return 0;
    }
    logline(T(L"全部下載完成，檢查碼都正確。開始解開並安裝……", L"All volumes downloaded and checked. Unpacking and installing ..."));
    VolSrc *vs = (VolSrc *)calloc(1, sizeof(VolSrc));
    Ex *ex = (Ex *)calloc(1, sizeof(Ex));
    wcscpy(vs->dir, dld);
    vs->f = INVALID_HANDLE_VALUE;
    ex->f = INVALID_HANDLE_VALUE;
    ex->total = totalbytes;
    ex->basebytes = compbytes;
    ex->done = 0;
    if (!CryptAcquireContextW(&ex->prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) { free(vs); free(ex); return 0; }
    LzmaIn in = { vol_refill, vs, NULL, NULL, 0 };
    uint64_t outn = 0;
    int ok = lzma_decode_all(&in, ex_sink, ex, &outn);
    if (ex->f != INVALID_HANDLE_VALUE) { CloseHandle(ex->f); ex->f = INVALID_HANDLE_VALUE; }
    CryptReleaseContext(ex->prov, 0);
    if (vs->f != INVALID_HANDLE_VALUE) CloseHandle(vs->f);
    int skipped = 0;
    {   /* files that were skipped on purpose (options.txt kept) are counted as written by ex_sink too */
        (void)skipped;
    }
    if (!ok || ex->bad || ex->nwritten != nitems) {
        logline(T(L"解開失敗（%d / %d 個檔案）。下載的檔案還在，可以再按一次安裝重試。", L"Unpacking failed (%d / %d files). The downloaded volumes are kept; press Install to try again."), ex->nwritten, nitems);
        free(vs); free(ex);
        return 0;
    }
    free(vs);
    free(ex);
    if (remote == 1) {
        for (int i = 0; i < nvols; i++) { join(vp, dld, vols[i].file); DeleteFileW(vp); }
        RemoveDirectoryW(dld);
    }
    return 1;
}

static DWORD WINAPI do_install(LPVOID _) {
    wchar_t src[MAX_PATH], dst[MAX_PATH], bak[MAX_PATH], mk[MAX_PATH];
    int ok = 0;
    if (game_running()) { logline(T(L"請先關閉遊戲。", L"Close the game first.")); goto end; }
    if (!load_source(scale)) goto end;
    join(mk, gamedir, L"f4u_hd\\INSTALLED_BY_HD.txt");
    join(dst, gamedir, L"winmm.dll");
    join(bak, gamedir, L"winmm.dll.hd_backup");
    {   /* another scale already installed here: its packs stay, winmm.dll is replaced by this scale's DLL */
        wchar_t m[200];
        marker_text(gamedir, m, 200);
        if (m[0]) logline(T(L"這裡已安裝「%ls」，會換成 x%d。", L"Already installed here: \"%ls\"; it will be switched to x%d."), m, scale);
    }
    if (file_exists(dst) && !file_exists(mk)) {
        if (file_exists(bak)) { logline(T(L"已有一個不是我們的 winmm.dll，而且備份檔 winmm.dll.hd_backup 也已存在。請先自行處理。", L"There is a winmm.dll that is not ours and a winmm.dll.hd_backup already. Sort that out first.")); goto end; }
        if (!MoveFileW(dst, bak)) { logline(T(L"無法備份原有的 winmm.dll。", L"Could not back up the existing winmm.dll.")); goto end; }
        logline(T(L"原有的 winmm.dll 已備份為 winmm.dll.hd_backup", L"The existing winmm.dll was kept as winmm.dll.hd_backup"));
    }
    /* disk space: what still has to be copied or downloaded */
    ULONGLONG need = 0;
    for (int i = 0; i < nitems; i++) {
        join(dst, gamedir, items[i].rel);
        if (remote) need += items[i].size;
        else { join(src, srcdir, items[i].rel); if (!same_file(src, dst)) need += items[i].size; }
    }
    if (remote == 1) need += compbytes;
    ULARGE_INTEGER freeb;
    if (GetDiskFreeSpaceExW(gamedir, &freeb, NULL, NULL) && freeb.QuadPart < need + (200ULL << 20)) {
        logline(T(L"磁碟空間不足：需要約 %.1f GB，剩 %.1f GB。", L"Not enough disk space: about %.1f GB needed, %.1f GB free."), need / 1e9, freeb.QuadPart / 1e9);
        goto end;
    }
    logline(remote == 2 ? T(L"開始用資料夾裡的分卷檔安裝（解開後約 %.1f GB）……", L"Installing from the volumes in this folder (about %.1f GB unpacked) ...")
           : remote ? T(L"開始下載並安裝（約 %.1f GB），可以中途關閉，下次會接著下載。", L"Downloading and installing (about %.1f GB); you can stop and resume later.")
                   : T(L"開始複製（約 %.1f GB），請稍候……", L"Copying (about %.1f GB), please wait ..."), need / 1e9);
    ULONGLONG base[2] = { 0, need ? need : 1 }, done = 0;
    if (remote) {
        if (!install_remote()) goto end;
    } else
    for (int pass = 0; pass < 2; pass++) {     /* pass 0: winmm.dll first, pass 1: the rest */
        for (int i = 0; i < nitems; i++) {
            int dll = !wcscmp(items[i].rel, L"winmm.dll");
            if ((pass == 0) != dll) continue;
            join(dst, gamedir, items[i].rel);
            join(src, srcdir, items[i].rel);
            if (!wcscmp(items[i].rel, L"f4u_hd\\options.txt") && file_exists(dst)) continue;
            {
                if (same_file(src, dst)) continue;
                make_dirs(dst);
                SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
                if (!CopyFileExW(src, dst, copy_cb, base, NULL, 0)) {
                    DWORD e = GetLastError();
                    logline(T(L"複製失敗：%ls（錯誤 %lu）%ls", L"Copy failed: %ls (error %lu)%ls"), items[i].rel, e, dll ? T(L" 遊戲還在執行嗎？", L" Is the game still running?") : L"");
                    goto end;
                }
                base[0] += items[i].size;
                logline(L"  %ls", items[i].rel);
            }
        }
    }
    {
        FILE *f = _wfopen(mk, L"wb");
        if (f) { fprintf(f, "F4U AI HD scale x%d\r\nversion %s\r\n", scale, pkgver); fclose(f); }
    }
    logline(T(L"安裝完成。照平常啟動遊戲；End 鍵開關 HD。", L"Installed. Start the game as usual; the End key switches HD on and off."));
    ok = 1;
end:
    PostMessageW(hMain, WM_DONE, ok, 0);
    return 0;
}

static DWORD WINAPI do_remove(LPVOID _) {
    wchar_t dst[MAX_PATH], bak[MAX_PATH], mk[MAX_PATH], d[MAX_PATH];
    int ok = 0;
    if (game_running()) { logline(T(L"請先關閉遊戲。", L"Close the game first.")); goto end; }
    join(mk, gamedir, L"f4u_hd\\INSTALLED_BY_HD.txt");
    if (!file_exists(mk)) { logline(T(L"這裡沒有安裝 AI HD（找不到 f4u_hd\\INSTALLED_BY_HD.txt），沒有改動任何東西。", L"No AI HD installation here (f4u_hd\\INSTALLED_BY_HD.txt is missing). Nothing was changed.")); goto end; }
    join(dst, gamedir, L"winmm.dll");
    join(bak, gamedir, L"winmm.dll.hd_backup");
    if (file_exists(dst)) { SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL); if (!DeleteFileW(dst)) { logline(T(L"無法刪除 winmm.dll，遊戲還在執行嗎？", L"Could not delete winmm.dll. Is the game still running?")); goto end; } }
    if (file_exists(bak)) { MoveFileW(bak, dst); logline(T(L"已還原原有的 winmm.dll", L"The original winmm.dll was restored")); }
    join(d, gamedir, L"f4u_hd");
    delete_tree(d);
    join(d, gamedir, L"f4u_blitlog");
    if (file_exists(d)) delete_tree(d);
    logline(T(L"已移除。", L"Removed."));
    ok = 1;
end:
    PostMessageW(hMain, WM_DONE, ok, 0);
    return 0;
}

static DWORD WINAPI do_verify(LPVOID _) {
    int bad = 0, n = 0, ok = 0;
    ULONGLONG done = 0, total = 0;
    if (!load_source(scale)) goto end;
    for (int i = 0; i < nitems; i++) if (wcscmp(items[i].rel, L"f4u_hd\\options.txt")) total += items[i].size;
    if (!total) total = 1;
    logline(T(L"檢查中（要幾分鐘）……", L"Checking (a few minutes) ..."));
    for (int i = 0; i < nitems; i++) {
        if (!wcscmp(items[i].rel, L"f4u_hd\\options.txt")) continue;
        wchar_t p[MAX_PATH];
        char hex[65];
        join(p, gamedir, items[i].rel);
        n++;
        if (!file_exists(p)) { logline(T(L"缺少：%ls", L"MISSING: %ls"), items[i].rel); bad++; continue; }
        if (!sha256_file(p, hex, &done, total)) { logline(T(L"無法讀取：%ls", L"Cannot read: %ls"), items[i].rel); bad++; continue; }
        if (_stricmp(hex, items[i].hash)) { logline(T(L"不一致：%ls", L"DIFFERENT: %ls"), items[i].rel); bad++; }
    }
    logline(T(L"檢查了 %d 個檔案，有問題的：%d", L"Checked %d files, problems: %d"), n, bad);
    ok = bad == 0;
end:
    PostMessageW(hMain, WM_DONE, ok, 0);
    return 0;
}

static void start(LPTHREAD_START_ROUTINE fn) {
    wchar_t d[MAX_PATH];
    cleaned_path(d);
    if (!valid_game(d)) { MessageBoxW(hMain, T(L"請先選擇遊戲資料夾（有 F4U.bin 的那個）。", L"Choose the game folder first (the one with F4U.bin)."), L"F4U AI HD", MB_ICONWARNING); return; }
    scale = chosen();
    if (!scale && fn != do_remove) { MessageBoxW(hMain, T(L"請先選擇畫質倍數（A、B 或 C）。", L"Choose a scale first (A, B or C)."), L"F4U AI HD", MB_ICONWARNING); return; }
    wcscpy(gamedir, d);
    if (fn != do_verify && !can_write(d)) {
        if (is_elevated()) { MessageBoxW(hMain, T(L"即使是系統管理員也無法寫入這個資料夾，請檢查資料夾權限。", L"This folder cannot be written even as administrator; check its permissions."), L"F4U AI HD", MB_ICONERROR); return; }
        if (MessageBoxW(hMain, T(L"這個遊戲資料夾（例如在 C:\\Program Files 底下）需要系統管理員權限才能寫入。\n\n要以系統管理員身分重新開啟本程式嗎？接下來 Windows 會跳出權限詢問，請按「是」。", L"This game folder (for example under C:\\Program Files) needs administrator rights to write.\n\nReopen this program as administrator? Windows will show a permission prompt; choose Yes."), L"F4U AI HD", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        wchar_t exe[MAX_PATH], par[3 * MAX_PATH];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        swprintf(par, 3 * MAX_PATH, L"\"%ls\" %ls /scale:%d%ls", d, fn == do_install ? L"/install" : fn == do_remove ? L"/remove" : L"/verify", scale, zh ? L"" : L" /en");
        if ((INT_PTR)ShellExecuteW(hMain, L"runas", exe, par, pkg, SW_SHOWNORMAL) > 32) PostMessageW(hMain, WM_CLOSE, 0, 0);
        else logline(T(L"沒有取得系統管理員權限（詢問被取消）。", L"Administrator rights were not granted (the prompt was cancelled)."));
        return;
    }
    HKEY k;
    if (RegCreateKeyW(HKEY_CURRENT_USER, L"Software\\F4U_HD_Setup", &k) == ERROR_SUCCESS) { RegSetValueExW(k, L"LastPath", 0, REG_SZ, (BYTE *)d, (DWORD)((wcslen(d) + 1) * sizeof(wchar_t))); RegCloseKey(k); }
    busy = 1;
    EnableWindow(hInstall, FALSE); EnableWindow(hRemove, FALSE); EnableWindow(hVerify, FALSE); EnableWindow(hBrowse, FALSE);
    for (int i = 0; i < 3; i++) EnableWindow(hRadio[i], FALSE);
    SendMessageW(hBar, PBM_SETPOS, 0, 0);
    CloseHandle(CreateThread(NULL, 0, fn, NULL, 0, NULL));
}

static void browse(void) {
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = hMain;
    bi.lpszTitle = T(L"選擇遊戲資料夾（有 F4U.bin 的那個）", L"Choose the game folder (the one with F4U.bin)");
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST id = SHBrowseForFolderW(&bi);
    if (id) {
        wchar_t p[MAX_PATH];
        if (SHGetPathFromIDListW(id, p)) SetWindowTextW(hPath, p);
        CoTaskMemFree(id);
    }
}

static DWORD WINAPI do_check(LPVOID _) {
    int ok = 0;
    if (!baseurl[0]) logline(T(L"沒有設定下載網址，只能比對本機套件的版本。", L"No download address is set; only the version of a local package can be compared."));
    else {
        wchar_t u[1200], nm[80];
        swprintf(nm, 80, L"manifest_x%d.json", scale);
        url_of(u, 1200, nm);
        char *j = http_text(u);
        const char *v = j ? strstr(j, "\"version\":") : NULL;
        const char *q = v ? strchr(v + 10, '"') : NULL;
        if (q) {
            q++;
            int n = 0;
            while (*q && *q != '"' && n < 60) avail_ver[n++] = *q++;
            avail_ver[n] = 0;
            avail_scale = scale;
            wchar_t w[80];
            wide_of(avail_ver, w, 80);
            logline(T(L"網路上 x%d 的最新版本：%ls", L"Latest online version of x%d: %ls"), scale, w);
            ok = 1;
        } else logline(T(L"無法從下載網址取得版本：%ls", L"Could not get the version from the download address: %ls"), baseurl);
        free(j);
    }
    PostMessageW(hMain, WM_DONE, ok, 0);
    return 0;
}

static void start_check(void) {
    scale = chosen();
    if (!scale) return;
    busy = 1;
    EnableWindow(hInstall, FALSE); EnableWindow(hRemove, FALSE); EnableWindow(hVerify, FALSE); EnableWindow(hBrowse, FALSE); EnableWindow(hCheck, FALSE);
    for (int i = 0; i < 3; i++) EnableWindow(hRadio[i], FALSE);
    CloseHandle(CreateThread(NULL, 0, do_check, NULL, 0, NULL));
}

static HWND mk(const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), hMain, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)hFont, TRUE);
    return c;
}

/* ---- preview: the before / after pictures of the folder "preview" next to this program (GDI+ is loaded at run time) ---- */
typedef struct { UINT32 GdiplusVersion; void *DebugEventCallback; BOOL SuppressBackgroundThread; BOOL SuppressExternalCodecs; } GdipStartupInput;
static HMODULE h_gdip = NULL;
static ULONG_PTR gdip_token = 0;
static int (WINAPI *p_Startup)(ULONG_PTR *, const GdipStartupInput *, void *);
static int (WINAPI *p_LoadImage)(const WCHAR *, void **);
static int (WINAPI *p_Dispose)(void *);
static int (WINAPI *p_GetW)(void *, UINT *);
static int (WINAPI *p_GetH)(void *, UINT *);
static int (WINAPI *p_FromHDC)(HDC, void **);
static int (WINAPI *p_DelGraphics)(void *);
static int (WINAPI *p_SetInterp)(void *, int);
static int (WINAPI *p_DrawRect)(void *, void *, int, int, int, int);

static int gdip_ready(void) {
    if (h_gdip) return p_Startup != NULL;
    h_gdip = LoadLibraryW(L"gdiplus.dll");
    if (!h_gdip) return 0;
    *(FARPROC *)&p_Startup = GetProcAddress(h_gdip, "GdiplusStartup");
    *(FARPROC *)&p_LoadImage = GetProcAddress(h_gdip, "GdipLoadImageFromFile");
    *(FARPROC *)&p_Dispose = GetProcAddress(h_gdip, "GdipDisposeImage");
    *(FARPROC *)&p_GetW = GetProcAddress(h_gdip, "GdipGetImageWidth");
    *(FARPROC *)&p_GetH = GetProcAddress(h_gdip, "GdipGetImageHeight");
    *(FARPROC *)&p_FromHDC = GetProcAddress(h_gdip, "GdipCreateFromHDC");
    *(FARPROC *)&p_DelGraphics = GetProcAddress(h_gdip, "GdipDeleteGraphics");
    *(FARPROC *)&p_SetInterp = GetProcAddress(h_gdip, "GdipSetInterpolationMode");
    *(FARPROC *)&p_DrawRect = GetProcAddress(h_gdip, "GdipDrawImageRectI");
    if (!p_Startup || !p_LoadImage || !p_Dispose || !p_GetW || !p_GetH || !p_FromHDC || !p_DelGraphics || !p_DrawRect) { p_Startup = NULL; return 0; }
    GdipStartupInput in = { 1, NULL, FALSE, FALSE };
    if (p_Startup(&gdip_token, &in, NULL) != 0) { p_Startup = NULL; return 0; }
    return 1;
}

#define MAXPREV 40
typedef struct { wchar_t name[80]; wchar_t before[MAX_PATH], after[MAX_PATH]; } Pair;
static Pair pairs[MAXPREV];
static int npairs = 0, pidx = 0, pafter = 1;
static void *pimg = NULL;
static HWND hPrev, hPrevCap, hPrevBtn[4];

static const wchar_t *pretty(const wchar_t *n) {
    static const struct { const wchar_t *k, *c, *e; } names[] = {
        { L"dragon", L"龍", L"Dragon" }, { L"snake", L"蛇", L"Snake" }, { L"river", L"河流", L"River" },
        { L"magic1", L"魔法 1", L"Magic 1" }, { L"magic2", L"魔法 2", L"Magic 2" }, { L"magic3", L"魔法 3", L"Magic 3" },
        { L"magic4", L"魔法 4", L"Magic 4" }, { L"magic5", L"魔法 5", L"Magic 5" } };
    for (int i = 0; i < 8; i++) if (!_wcsicmp(n, names[i].k)) return T(names[i].c, names[i].e);
    return n;
}

static void scan_preview(void) {
    wchar_t pat[MAX_PATH], dir[MAX_PATH];
    join(dir, pkg, L"preview");
    join(pat, dir, L"*_be4.png");
    npairs = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (npairs >= MAXPREV) break;
        Pair *pr = &pairs[npairs];
        wcsncpy(pr->name, fd.cFileName, 79);
        pr->name[79] = 0;
        *wcsstr(pr->name, L"_be4.png") = 0;
        join(pr->before, dir, fd.cFileName);
        wchar_t a[MAX_PATH];
        swprintf(a, MAX_PATH, L"%ls\\%ls_after.png", dir, pr->name);
        if (!file_exists(a)) continue;
        wcscpy(pr->after, a);
        npairs++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void preview_show(void) {
    if (pimg) { p_Dispose(pimg); pimg = NULL; }
    if (npairs) p_LoadImage(pafter ? pairs[pidx].after : pairs[pidx].before, &pimg);
    wchar_t c[300];
    swprintf(c, 300, L"%ls　　%ls　（%d / %d）", pretty(pairs[pidx].name), pafter ? T(L"【AI 放大 HD】", L"[AI upscaled HD]") : T(L"【原圖】", L"[Original]"), pidx + 1, npairs);
    SetWindowTextW(hPrevCap, c);
    SetWindowTextW(hPrevBtn[2], pafter ? T(L"看原圖", L"Show original") : T(L"看 HD 效果", L"Show HD"));
    InvalidateRect(hPrev, NULL, TRUE);
}

static LRESULT CALLBACK prev_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case 1: pidx = (pidx + npairs - 1) % npairs; preview_show(); break;
        case 2: pidx = (pidx + 1) % npairs; preview_show(); break;
        case 3: pafter = !pafter; preview_show(); break;
        case 4: DestroyWindow(w); return 0;
        }
        SetFocus(w);
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_LEFT) { pidx = (pidx + npairs - 1) % npairs; preview_show(); }
        else if (wp == VK_RIGHT) { pidx = (pidx + 1) % npairs; preview_show(); }
        else if (wp == VK_SPACE || wp == VK_UP || wp == VK_DOWN) { pafter = !pafter; preview_show(); }
        else if (wp == VK_ESCAPE) DestroyWindow(w);
        return 0;
    case WM_SIZE: {
        int W = LOWORD(lp), H = HIWORD(lp), bh = S(40);
        SetWindowPos(hPrevCap, NULL, S(10), H - bh + S(8), W - S(10) - S(4 * 104 + 10), S(24), SWP_NOZORDER);
        for (int i = 0; i < 4; i++) SetWindowPos(hPrevBtn[i], NULL, W - S(4 * 104) + i * S(104), H - bh + S(4), S(98), S(30), SWP_NOZORDER);
        InvalidateRect(w, NULL, TRUE);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT rc;
        GetClientRect(w, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(24, 24, 28));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        int bh = S(40);
        if (pimg) {
            UINT iw = 0, ih = 0;
            p_GetW(pimg, &iw);
            p_GetH(pimg, &ih);
            int aw = rc.right, ah = rc.bottom - bh;
            if (iw && ih && aw > 0 && ah > 0) {
                double sc = (double)aw / iw < (double)ah / ih ? (double)aw / iw : (double)ah / ih;
                int dw = (int)(iw * sc), dh = (int)(ih * sc);
                void *g = NULL;
                if (p_FromHDC(dc, &g) == 0) {
                    if (p_SetInterp) p_SetInterp(g, 7);
                    p_DrawRect(g, pimg, (aw - dw) / 2, (ah - dh) / 2, dw, dh);
                    p_DelGraphics(g);
                }
            }
        }
        HBRUSH bar = CreateSolidBrush(GetSysColor(COLOR_BTNFACE));
        RECT br = { 0, rc.bottom - bh, rc.right, rc.bottom };
        FillRect(dc, &br, bar);
        DeleteObject(bar);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_DESTROY:
        if (pimg) { p_Dispose(pimg); pimg = NULL; }
        hPrev = NULL;
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static void open_preview(void) {
    if (hPrev) { SetForegroundWindow(hPrev); return; }
    if (!npairs) { MessageBoxW(hMain, T(L"找不到預覽圖片（本程式旁邊的 preview 資料夾）。", L"No preview pictures found (the folder \"preview\" next to this program)."), L"F4U AI HD", MB_ICONINFORMATION); return; }
    if (!gdip_ready()) { MessageBoxW(hMain, T(L"這台電腦無法顯示預覽圖片（缺少 gdiplus.dll）。", L"This PC cannot show the preview pictures (gdiplus.dll is missing)."), L"F4U AI HD", MB_ICONINFORMATION); return; }
    static int registered = 0;
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = prev_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = L"F4UHDPreview";
        RegisterClassW(&wc);
        registered = 1;
    }
    hPrev = CreateWindowExW(0, L"F4UHDPreview", T(L"預覽：原圖與 AI 放大的比較（← → 換圖，空白鍵切換原圖／HD）", L"Preview: original and AI upscaled (left / right: next picture, space: switch original / HD)"), WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, S(1000), S(720), hMain, NULL, GetModuleHandleW(NULL), NULL);
    hPrevCap = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hPrev, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(hPrevCap, WM_SETFONT, (WPARAM)hFont, TRUE);
    const wchar_t *bt[4] = { T(L"◀ 上一張", L"◀ Previous"), T(L"下一張 ▶", L"Next ▶"), L"", T(L"關閉", L"Close") };
    for (int i = 0; i < 4; i++) {
        hPrevBtn[i] = CreateWindowExW(0, L"BUTTON", bt[i], WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, hPrev, (HMENU)(INT_PTR)(i + 1), GetModuleHandleW(NULL), NULL);
        SendMessageW(hPrevBtn[i], WM_SETFONT, (WPARAM)hFont, TRUE);
    }
    pidx = 0;
    pafter = 1;
    RECT rc;
    GetClientRect(hPrev, &rc);
    SendMessageW(hPrev, WM_SIZE, 0, MAKELPARAM(rc.right, rc.bottom));
    preview_show();
    SetFocus(hPrev);
}


static void update_buttons_text(void) {
    int sc = chosen();
    wchar_t d[MAX_PATH];
    char iver[64] = "", aver[64];
    int isc = 0;
    cleaned_path(d);
    int has = valid_game(d) && marker_info(d, &isc, iver);
    int src = available_version(sc, aver);
    const wchar_t *cap = T(L"安裝", L"Install");
    if (has && isc == sc && src) {
        int c = iver[0] ? ver_cmp(iver, aver) : -1;
        cap = c < 0 ? (src == 2 ? T(L"更新（下載）", L"Update (download)") : T(L"更新", L"Update")) : c == 0 ? T(L"重新安裝", L"Reinstall") : T(L"安裝", L"Install");
    } else if (sc && !src && baseurl[0]) cap = T(L"下載並安裝", L"Download and install");
    else if (sc && src == 2) cap = T(L"下載並安裝", L"Download and install");
    SetWindowTextW(hInstall, cap);
}

/* The monitor this window is on (a player with several monitors must move the window to the one the game is played on). The size is the real pixel size of that monitor, not of the primary one.
 * Returns 1 when something changed. */
typedef HRESULT (WINAPI *GetDpiForMonitor_t)(HMONITOR, int, UINT *, UINT *);
struct monscan { HMONITOR target; int cnt, idx; };
static BOOL CALLBACK count_mon(HMONITOR m, HDC d, LPRECT r, LPARAM p) {   /* counts the monitors and finds the position of the wanted one (1, 2, 3 ...) */
    struct monscan *s = (struct monscan *)p;
    (void)d; (void)r;
    s->cnt++;
    if (m == s->target) s->idx = s->cnt;
    return TRUE;
}
static int read_screen(void) {
    int w = 0, h = 0, pct = 0, idx = 0, cnt = 0;
    HMONITOR m = MonitorFromWindow(hMain, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (m && GetMonitorInfoW(m, (MONITORINFO *)&mi)) {
        DEVMODEW dm;
        memset(&dm, 0, sizeof dm);
        dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth && dm.dmPelsHeight) { w = (int)dm.dmPelsWidth; h = (int)dm.dmPelsHeight; }
        else { w = mi.rcMonitor.right - mi.rcMonitor.left; h = mi.rcMonitor.bottom - mi.rcMonitor.top; }
        HMODULE sh = LoadLibraryW(L"shcore.dll");   /* Windows 8.1 and later: the scaling of that monitor */
        if (sh) {
            GetDpiForMonitor_t f = (GetDpiForMonitor_t)GetProcAddress(sh, "GetDpiForMonitor");
            UINT dx = 0, dy = 0;
            if (f && f(m, 0, &dx, &dy) == S_OK && dx) pct = (int)(dx * 100 / 96);
            FreeLibrary(sh);
        }
    }
    if (!w || !h) { w = GetSystemMetrics(SM_CXSCREEN); h = GetSystemMetrics(SM_CYSCREEN); }
    if (!pct) pct = dpi * 100 / 96;
    {
        struct monscan sc = { m, 0, 0 };
        EnumDisplayMonitors(NULL, NULL, count_mon, (LPARAM)&sc);
        cnt = sc.cnt < 1 ? 1 : sc.cnt;
        idx = sc.idx;
    }
    int hh = h < w * 3 / 4 ? h : w * 3 / 4;   /* the game picture is 4:3: on a portrait or narrow screen the width limits it */
    int changed = w != scr_w || h != scr_h || pct != scr_pct || idx != scr_mon || cnt != scr_mons;
    scr_w = w; scr_h = h; scr_pct = pct; scr_mon = idx; scr_mons = cnt;
    recommended = recommend(hh);
    return changed;
}

static void update_screen_ui(void) {
    wchar_t line[700], where[80] = L"";
    if (scr_mons > 1) swprintf(where, 80, T(L"（顯示器 %d，共 %d 個）", L" (display %d of %d)"), scr_mon, scr_mons);
    swprintf(line, 700, T(L"步驟 1：這個視窗所在的螢幕%ls是 %d × %d（Windows 縮放 %d%%）。\n請把這個視窗移到你平常玩 F4U 的螢幕，程式每 5 秒重新偵測一次，才能推薦合適的選項。",
                          L"Step 1: the screen this window is on%ls is %d x %d (Windows scaling %d%%).\nPlease move this window to the monitor you normally play F4U on; the screen is checked again every 5 seconds, so the recommendation fits that monitor."),
             where, scr_w, scr_h, scr_pct);
    SetWindowTextW(hScreen, line);
    swprintf(line, 700, T(L"依這個螢幕建議：%lc（x%d）", L"Recommended for this screen: %lc (x%d)"), L'A' + recommended, SCALES[recommended]);
    SetWindowTextW(hRec, line);
}

/* after a change of screen: the preselected scale follows the recommendation until the player has chosen one by hand */
static void screen_changed(void) {
    update_screen_ui();
    if (user_picked || force_pick || busy) return;
    for (int i = 0; i < 3; i++) SendMessageW(hRadio[i], BM_SETCHECK, i == recommended ? BST_CHECKED : BST_UNCHECKED, 0);
    update_buttons_text();
    update_status();
}

static wchar_t rtext[3][420];
static void apply_language(void) {
    wchar_t title[200];
    swprintf(title, 200, T(L"F4U AI HD 畫質安裝程式%ls", L"F4U AI HD setup%ls"), is_elevated() ? T(L" － 系統管理員", L" - administrator") : L"");
    SetWindowTextW(hMain, title);
    SetWindowTextW(hSupport, T(L"適用於 OEM 原裝客戶端。使用 HD 畫質不會改變你原來啟動 C 服／P 服 Launcher 的方法，目前已經測試可以在 C 服、P 服運行。進遊戲後按 End 鍵，可以隨時開關 AI 放大（用來和原圖比較）。",
                               L"For the OEM original client. Using the HD picture does not change how you start the C or P server launcher; it has been tested on the C and P servers. In the game, press the End key to switch the AI upscale on and off (to compare with the original)."));
    SetWindowTextW(hPreview, T(L"預覽效果…", L"Preview..."));
    update_screen_ui();
    SetWindowTextW(hStep2, T(L"步驟 2：選擇畫質倍數。HD 畫面是 800×600 的遊戲畫面乘上倍數，螢幕（或遊戲視窗）的高度愈接近，畫面愈清楚；倍數太大只會變慢。建議的已先選好，你可以改選：",
                             L"Step 2: choose the scale. The HD picture is the 800x600 game picture times the scale; it is sharpest when its height is close to the height of your screen (or game window). A larger scale only makes it slower. The recommended one is preselected; you may change it:"));
    swprintf(rtext[0], 420, T(L"A　x18（1.8 倍，畫面 1440×1080）　適合螢幕高度 1080 以下：筆電、1366×768、1600×900、1920×1080（全螢幕）。電腦要求最低。檔案 %.1f GB。",
                              L"A  x18 (1.8x, picture 1440x1080)  for screens up to 1080 lines: laptops, 1366x768, 1600x900, 1920x1080 (full screen). Lowest PC demand. Files %.1f GB."), SIZE_GB[0]);
    swprintf(rtext[1], 420, T(L"B　x24（2.4 倍，畫面 1920×1440）　適合 2560×1440（QHD）或 2560×1600，也適合想在 1920×1080 看更細緻的人。需要中階以上顯示卡。檔案 %.1f GB。",
                              L"B  x24 (2.4x, picture 1920x1440)  for 2560x1440 (QHD) or 2560x1600, or for 1920x1080 if you want finer detail. Needs a mid-range graphics card or better. Files %.1f GB."), SIZE_GB[1]);
    swprintf(rtext[2], 420, T(L"C　x36（3.6 倍，畫面 2880×2160）　適合 3840×2160（4K）。需要高階電腦與顯示卡，硬碟要有 %.0f GB 以上。",
                              L"C  x36 (3.6x, picture 2880x2160)  for 3840x2160 (4K). Needs a high-end PC and graphics card and %.0f GB or more of disk."), SIZE_GB[2] + 0.5);
    for (int i = 0; i < 3; i++) SetWindowTextW(hRadio[i], rtext[i]);
    SetWindowTextW(hStep3, T(L"步驟 3：遊戲資料夾（有 F4U.bin 的那個），可以輸入、瀏覽或直接拖進來：", L"Step 3: the game folder (the one with F4U.bin): type, browse or drop it here:"));
    SetWindowTextW(hBrowse, T(L"瀏覽…", L"Browse..."));
    SetWindowTextW(hRemove, T(L"移除", L"Remove"));
    SetWindowTextW(hVerify, T(L"檢查檔案", L"Verify files"));
    SetWindowTextW(hCheck, T(L"檢查更新（網路）", L"Check for updates (online)"));
    update_buttons_text();
    update_status();
}


static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_BROWSE: if (!busy) browse(); break;
        case ID_INSTALL: if (!busy) start(do_install); break;
        case ID_REMOVE: if (!busy) start(do_remove); break;
        case ID_VERIFY: if (!busy) start(do_verify); break;
        case ID_PATH: if (HIWORD(wp) == EN_CHANGE) update_status(); break;
        case ID_RA: case ID_RB: case ID_RC: if (HIWORD(wp) == BN_CLICKED) { user_picked = 1; update_buttons_text(); update_status(); } break;
        case ID_CHECK: if (!busy) start_check(); break;
        case ID_PREVIEW: open_preview(); break;
        case ID_LANG:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                zh = SendMessageW(hLang, CB_GETCURSEL, 0, 0) == 0;
                HKEY k;
                if (RegCreateKeyW(HKEY_CURRENT_USER, L"Software\\F4U_HD_Setup", &k) == ERROR_SUCCESS) { DWORD v = zh ? 0 : 1; RegSetValueExW(k, L"Lang", 0, REG_DWORD, (BYTE *)&v, sizeof v); RegCloseKey(k); }
                apply_language();
            }
            break;
        }
        return 0;
    case WM_DROPFILES: {
        wchar_t p[MAX_PATH];
        if (DragQueryFileW((HDROP)wp, 0, p, MAX_PATH)) {
            DWORD a = GetFileAttributesW(p);
            if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) { wchar_t *s = wcsrchr(p, L'\\'); if (s) *s = 0; }
            SetWindowTextW(hPath, p);
        }
        DragFinish((HDROP)wp);
        return 0;
    }
    case WM_LOGLINE: {
        wchar_t *b = (wchar_t *)lp;
        {   /* the same lines go to %TEMP%\F4U_HD_Setup.log (for support and for the /install /remove /verify /quit switches) */
            wchar_t lp2[MAX_PATH];
            GetTempPathW(MAX_PATH, lp2);
            wcscat(lp2, L"F4U_HD_Setup.log");
            FILE *lf = _wfopen(lp2, L"ab");
            if (lf) { int n = WideCharToMultiByte(CP_UTF8, 0, b, -1, NULL, 0, NULL, NULL); char *u = (char *)malloc(n + 1); WideCharToMultiByte(CP_UTF8, 0, b, -1, u, n, NULL, NULL); fwrite(u, 1, n - 1, lf); free(u); fclose(lf); }
        }
        int len = GetWindowTextLengthW(hLog);
        SendMessageW(hLog, EM_SETSEL, len, len);
        SendMessageW(hLog, EM_REPLACESEL, FALSE, (LPARAM)b);
        free(b);
        return 0;
    }
    case WM_TIMER:   /* every 5 seconds: the monitor the window is on may have changed (moved by the player, or the display settings changed) */
    case WM_EXITSIZEMOVE:
    case WM_DISPLAYCHANGE:
        if (read_screen()) screen_changed();
        return 0;
    case WM_PROGRESS: SendMessageW(hBar, PBM_SETPOS, wp, 0); return 0;
    case WM_AUTO:
        start(auto_action == 1 ? do_install : auto_action == 2 ? do_remove : do_verify);
        return 0;
    case WM_DONE:
        busy = 0;
        exit_code = wp ? 0 : 1;
        if (auto_quit) { PostMessageW(w, WM_CLOSE, 0, 0); }
        EnableWindow(hInstall, TRUE); EnableWindow(hRemove, TRUE); EnableWindow(hVerify, TRUE); EnableWindow(hBrowse, TRUE);
        for (int i = 0; i < 3; i++) EnableWindow(hRadio[i], TRUE);
        SendMessageW(hBar, PBM_SETPOS, wp ? 1000 : 0, 0);
        EnableWindow(hCheck, TRUE);
        update_buttons_text();
        update_status();
        return 0;
    case WM_CLOSE:
        if (busy && MessageBoxW(w, T(L"還在處理中，現在關閉會中斷（下載可以下次接著做）。確定要關閉嗎？", L"Work is in progress; closing now interrupts it (a download resumes next time). Close anyway?"), L"F4U AI HD", MB_YESNO | MB_ICONWARNING) != IDYES) return 0;
        DestroyWindow(w);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE prev, LPWSTR cmd, int show) {
    zh = 1;   /* the players read Chinese: Traditional Chinese by default, English with the switch /en */
    int argc = 0, force_scale = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t argpath[MAX_PATH] = L"";
    for (int i = 1; i < argc; i++) {
        if (!_wcsicmp(argv[i], L"/en")) zh = 0;
        else if (!_wcsicmp(argv[i], L"/install")) auto_action = 1;
        else if (!_wcsicmp(argv[i], L"/remove")) auto_action = 2;
        else if (!_wcsicmp(argv[i], L"/verify")) auto_action = 3;
        else if (!_wcsicmp(argv[i], L"/quit")) auto_quit = 1;
        else if (!_wcsicmp(argv[i], L"/preview")) open_prev = 1;
        else if (!_wcsnicmp(argv[i], L"/scale:", 7)) force_scale = _wtoi(argv[i] + 7);
        else if (!_wcsnicmp(argv[i], L"/source:", 8)) wcsncpy(baseurl, argv[i] + 8, 500);
        else if (argv[i][0] != L'/') { wcsncpy(argpath, argv[i], MAX_PATH - 1); argpath[MAX_PATH - 1] = 0; }
    }
    SetProcessDPIAware();   /* no manifest resource: the MinGW runtime already embeds one, so the scale is set here and the layout is multiplied by S() */
    {   /* the language the user chose last time (Traditional Chinese is the default; /en forces English) */
        HKEY k;
        DWORD v = 0, sz2 = sizeof v;
        if (zh && RegOpenKeyW(HKEY_CURRENT_USER, L"Software\\F4U_HD_Setup", &k) == ERROR_SUCCESS) {
            if (RegQueryValueExW(k, L"Lang", NULL, NULL, (BYTE *)&v, &sz2) == ERROR_SUCCESS && v == 1) zh = 0;
            RegCloseKey(k);
        }
    }
    HDC dc = GetDC(NULL);
    dpi = GetDeviceCaps(dc, LOGPIXELSX);
    scr_w = GetDeviceCaps(dc, DESKTOPHORZRES);
    scr_h = GetDeviceCaps(dc, DESKTOPVERTRES);
    ReleaseDC(NULL, dc);
    if (!scr_w || !scr_h) { scr_w = GetSystemMetrics(SM_CXSCREEN); scr_h = GetSystemMetrics(SM_CYSCREEN); }
    scr_pct = dpi * 100 / 96;
    recommended = recommend(scr_h);
    CoInitialize(NULL);
    INITCOMMONCONTROLSEX ic = { sizeof ic, ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&ic);
    GetModuleFileNameW(NULL, pkg, MAX_PATH);
    *wcsrchr(pkg, L'\\') = 0;
    if (!baseurl[0]) {
        wchar_t p[MAX_PATH];
        join(p, pkg, L"download_url.txt");
        char *t = read_file_text(p);
        if (t) {
            t[strcspn(t, "\r\n")] = 0;
            if (t[0] == (char)0xEF) memmove(t, t + 3, strlen(t) - 2);
            MultiByteToWideChar(CP_UTF8, 0, t, -1, baseurl, 500);
            free(t);
        }
    }
    if (!baseurl[0]) wcscpy(baseurl, DEFAULT_SOURCE);   /* a lone exe from the download page: no download_url.txt next to it */
    size_t bl = wcslen(baseurl);
    while (bl && baseurl[bl - 1] == L'/') baseurl[--bl] = 0;
    GetEnvironmentVariableA("F4U_HD_TOKEN", gh_token, sizeof gh_token);   /* only for the private test release (see http_open); never written anywhere */
    NONCLIENTMETRICSW ncm;
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    hFont = CreateFontIndirectW(&ncm.lfMessageFont);
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"F4UHDSetup";
    wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));   /* the icon in setup_gui.rc */
    if (!wc.hIcon) wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    RegisterClassW(&wc);
    const int dy = 28;   /* extra room for the two-line screen text */
    RECT r = { 0, 0, S(600), S(648 + dy) };
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    hMain = CreateWindowExW(WS_EX_ACCEPTFILES, L"F4UHDSetup", L"F4U AI HD", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, hi, NULL);
    hSupport = mk(L"STATIC", L"", 0, 14, 8, 444, 66, ID_SUPPORT);
    hLang = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 466, 10, 120, 120, ID_LANG);
    SendMessageW(hLang, CB_ADDSTRING, 0, (LPARAM)L"繁體中文");
    SendMessageW(hLang, CB_ADDSTRING, 0, (LPARAM)L"English");
    SendMessageW(hLang, CB_SETCURSEL, zh ? 0 : 1, 0);
    hPreview = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 466, 42, 120, 28, ID_PREVIEW);
    hScreen = mk(L"STATIC", L"", SS_NOPREFIX, 14, 78, 572, 20 + dy, ID_SCREEN);
    hStep2 = mk(L"STATIC", L"", 0, 14, 102 + dy, 572, 52, ID_HOW);
    for (int i = 0; i < 3; i++) hRadio[i] = mk(L"BUTTON", L"", BS_AUTORADIOBUTTON | BS_MULTILINE | WS_TABSTOP | (i == 0 ? WS_GROUP : 0), 24, 158 + dy + i * 48, 562, 44, ID_RA + i);
    hRec = mk(L"STATIC", L"", SS_NOPREFIX, 14, 306 + dy, 572, 20, 0);
    hStep3 = mk(L"STATIC", L"", 0, 14, 334 + dy, 572, 20, 0);
    hPath = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 14, 358 + dy, 470, 26, ID_PATH);
    hBrowse = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 494, 357 + dy, 92, 28, ID_BROWSE);
    hStatus = mk(L"STATIC", L"", 0, 14, 392 + dy, 572, 66, ID_STATUS);
    hInstall = mk(L"BUTTON", L"", BS_DEFPUSHBUTTON | WS_TABSTOP, 14, 464 + dy, 170, 36, ID_INSTALL);
    hRemove = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 192, 464 + dy, 90, 36, ID_REMOVE);
    hVerify = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 290, 464 + dy, 120, 36, ID_VERIFY);
    hCheck = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 418, 464 + dy, 168, 36, ID_CHECK);
    hBar = mk(PROGRESS_CLASSW, L"", 0, 14, 508 + dy, 572, 18, ID_BAR);
    SendMessageW(hBar, PBM_SETRANGE32, 0, 1000);
    hLog = mk(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 14, 534 + dy, 572, 106, ID_LOG);
    force_pick = force_scale != 0;
    read_screen();   /* the monitor the window opened on */
    {
        int pick = recommended;
        if (force_scale) for (int i = 0; i < 3; i++) if (SCALES[i] == force_scale) pick = i;
        SendMessageW(hRadio[pick], BM_SETCHECK, BST_CHECKED, 0);
    }
    scan_preview();
    apply_language();
    logline(T(L"選好倍數和遊戲資料夾後，按「安裝」才會開始複製／下載。", L"Nothing is copied or downloaded until you press Install."));

    wchar_t last[MAX_PATH] = L"";
    HKEY k;
    DWORD sz = sizeof last;
    if (RegOpenKeyW(HKEY_CURRENT_USER, L"Software\\F4U_HD_Setup", &k) == ERROR_SUCCESS) { RegQueryValueExW(k, L"LastPath", NULL, NULL, (BYTE *)last, &sz); RegCloseKey(k); }
    /* which game folder: the one given on the command line, else the current folder, this program's folder, the last one used, the usual places */
    wchar_t cwd[MAX_PATH] = L"", cand[4][MAX_PATH], pf[MAX_PATH], pf86[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, cwd);
    if (!GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH)) wcscpy(pf, L"C:\\Program Files");
    if (!GetEnvironmentVariableW(L"ProgramFiles(x86)", pf86, MAX_PATH)) wcscpy(pf86, L"C:\\Program Files (x86)");
    swprintf(cand[0], MAX_PATH, L"%ls\\E-yagi. inc\\Fantasy for you", pf86);
    swprintf(cand[1], MAX_PATH, L"%ls\\E-yagi. inc\\Fantasy for you", pf);
    swprintf(cand[2], MAX_PATH, L"%ls\\E-yagi.inc\\Fantasy for you", pf86);
    swprintf(cand[3], MAX_PATH, L"%ls\\E-yagi.inc\\Fantasy for you", pf);
    const wchar_t *pick = NULL;
    if (argpath[0]) pick = argpath;
    else if (valid_game(cwd)) { pick = cwd; logline(T(L"偵測到目前資料夾就是遊戲資料夾（有 F4U.bin）。", L"The current folder is a game folder (F4U.bin found).")); }
    else if (valid_game(pkg)) { pick = pkg; logline(T(L"偵測到本程式所在的資料夾就是遊戲資料夾。", L"The folder of this program is a game folder.")); }
    else if (last[0] && valid_game(last)) pick = last;
    else for (int i = 0; i < 4 && !pick; i++) if (valid_game(cand[i])) { pick = cand[i]; logline(T(L"在常見位置找到遊戲資料夾：%ls", L"Game folder found in a usual place: %ls"), cand[i]); }
    if (pick) SetWindowTextW(hPath, pick);
    update_status();
    ShowWindow(hMain, show);
    if (open_prev) PostMessageW(hMain, WM_COMMAND, MAKEWPARAM(ID_PREVIEW, BN_CLICKED), 0);
    if (auto_action) PostMessageW(hMain, WM_AUTO, 0, 0);
    update_buttons_text();   /* the text of the install button (download or copy) */
    SetTimer(hMain, 1, 5000, NULL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        if (!IsDialogMessageW(hMain, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return exit_code;
}
