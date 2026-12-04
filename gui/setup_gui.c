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
#include "hd_options.h"   /* the all_cores / threads lines of options.txt and the rotation of the old summary.txt */

enum { ID_PATH = 101, ID_BROWSE, ID_INSTALL, ID_REMOVE, ID_VERIFY, ID_STATUS, ID_BAR, ID_LOG, ID_SCREEN, ID_HOW, ID_RA, ID_RB, ID_RC, ID_LANG, ID_PREVIEW, ID_SUPPORT, ID_CHECK, ID_ABOUT, ID_NEWS, ID_HOOKUP, ID_TUNE, ID_MORE };
#define WM_LOGLINE (WM_APP + 1)
#define WM_PROGRESS (WM_APP + 2)
#define WM_DONE (WM_APP + 3)
#define WM_AUTO (WM_APP + 4)
#define WM_STARTCHECK (WM_APP + 5)
/* The build number of this installer: the release has F4U_HD_installer.json with the newest build; a higher one is downloaded and replaces this program (self_update). Override with -DINSTALLER_BUILD=n for tests. */
#ifndef INSTALLER_BUILD
#define INSTALLER_BUILD 13
#endif
#define MAXFILES 64

typedef struct { wchar_t rel[260]; char hash[65]; ULONGLONG size; } Item;

typedef struct { wchar_t file[120]; ULONGLONG size; char hash[65]; } Vol;
#define MAXVOLS 64
static Vol vols[MAXVOLS];
static int nvols = 0;
static ULONGLONG compbytes = 0;
static wchar_t vol_base[500] = L"";   /* where the volumes are (F4U_HD_assets_x<N>.json: "base"): the data release; empty = next to the other files */
static char pkgver[64] = "";   /* version of the manifest that was loaded last */
static char av_ver[3][64], av_hook[3][64];   /* the newest data version and drawing-hook version found online, per scale (index as SCALES), "" = not known */
static int no_update = 0, was_updated = 0;   /* /noupdate: no check at start; /updated: this process was started by the self-update */
static wchar_t g_cmdargs[1000] = L"";       /* the command line without the program name and without /updated (given to the new copy after a self-update) */
static char wn_zh[9000] = "", wn_en[9000] = "";   /* what is new, from whatsnew_zh-TW.txt / whatsnew_en.txt of the release (UTF-8); empty = not fetched */
static int latest_build = 0;                 /* the installer build found online */

static const int SCALES[3] = { 18, 24, 36 };
static const double SIZE_GB[3] = { 5.4, 9.6, 21.7 };   /* unpacked size per scale (GB, 1e9: raw_bytes of F4U_HD_assets_x<N>.json, data release v43r1) */
static const double DL_GB[3] = { 1.5, 2.6, 5.2 };       /* what is downloaded (compressed_bytes of the same files: 1.541 / 2.551 / 5.239 GB); change both when the data release changes */
static int sidx(int sc) { for (int i = 0; i < 3; i++) if (SCALES[i] == sc) return i; return -1; }

static HWND hMain, hPath, hBrowse, hInstall, hRemove, hVerify, hStatus, hBar, hLog, hScreen, hRadio[3], hLang, hPreview, hSupport, hEndB, hEndR, hStep2, hRec, hStep3, hCheck;
static HFONT hFont, hBold;
static HWND hNotice, hHookBtn;   /* the red notice and the button "update the HD program" (shown only when the network has a newer hook than the installed one) */
static HWND hAbout, hAboutWin, hAboutEdit;   /* the "what is this" button, its window and the text box in it */
static int scr_mon = 0, scr_mons = 1, user_picked = 0, force_pick = 0;   /* monitor number (DISPLAYn), number of monitors, the player chose a scale by hand, /scale: given */
static int open_more = 0, open_tune = 0, open_abt = 0, open_prev = 0, zh = 1, scale = 0, nitems = 0, busy = 0, auto_action = 0, auto_quit = 0, exit_code = 0, recommended = 0, remote = 0;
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
        if (h_session) WinHttpSetTimeouts(h_session, 8000, 8000, 20000, 40000);   /* no network: the start-up check gives up in seconds */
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

static int http_quiet = 0;   /* 1: a missing optional file (the HD program of an older release) is not reported */
static char *http_text(const wchar_t *url) {
    HINTERNET c, r;
    DWORD st;
    if (!http_open(url, 0, &c, &r, &st)) { if (!http_quiet) logline(L"HTTP: cannot connect (error %lu): %ls", GetLastError(), url); return NULL; }
    if (st != 200) { if (!http_quiet) logline(L"HTTP: answer %lu: %ls", st, url); WinHttpCloseHandle(r); WinHttpCloseHandle(c); return NULL; }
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

/* the address of a volume: the data release named in F4U_HD_assets_x<scale>.json ("base"), else the same address as the other files */
static void vol_url(wchar_t *out, int n, const wchar_t *name) {
    if (vol_base[0] && _wcsnicmp(baseurl, L"github://", 9)) { swprintf(out, n, L"%ls/%ls", vol_base, name); return; }
    url_of(out, n, name);
}
static int json_str(const char *j, const char *key, char *out, int n);

/* F4U_HD_assets_x<scale>.json (make_assets.py): raw_bytes, compressed_bytes and the volumes (file, size, sha256) */
static int parse_assets(const char *j) {
    nvols = 0;
    vol_base[0] = 0;
    { char b[500]; if (json_str(j, "base", b, 500)) MultiByteToWideChar(CP_UTF8, 0, b, -1, vol_base, 500); }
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
        swprintf(nm, 80, L"F4U_HD_manifest_x%d.json", sc);
        join(p, pkg, nm);
        char *j = read_file_text(p);
        int ok = 0;
        if (j) { ok = parse_manifest(j); free(j); }
        if (ok) {
            swprintf(nm, 80, L"F4U_HD_assets_x%d.json", sc);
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
        swprintf(nm, 80, L"F4U_HD_manifest_x%d.json", sc);
        url_of(u, 1200, nm);
        char *j = http_text(u);
        int ok = 0;
        if (j) { ok = parse_manifest(j); free(j); }
        if (ok) {
            swprintf(nm, 80, L"F4U_HD_assets_x%d.json", sc);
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

/* ---- the HD program as a small separate file (since the hook version v44r1) ----
 * The volumes of a release hold winmm.dll as it was when they were made. A newer hook is published as two small files per scale, hook_x<N>.json (version, file, size, sha256) and the DLL itself, and
 * replaces winmm.dll after the volumes were unpacked; if the pictures of the installed version are current, an update downloads only these (about 0.1 MB). The marker keeps "hook <version>" and "hooksha <sha256>"
 * so that "Verify files" knows the hash of the DLL that was installed. */
static char hk_ver[64] = "", hk_file[120] = "", hk_hash[65] = "";
static ULONGLONG hk_size = 0;
static int hk_local = 0;
static char inst_hook[64] = "", inst_hooksha[65] = "";   /* what do_install is installing (written to the marker) */

static int json_str(const char *j, const char *key, char *out, int n) {
    char k[40];
    snprintf(k, sizeof k, "\"%s\":", key);
    const char *p = strstr(j, k);
    if (!p) return 0;
    p = strchr(p + strlen(k), '"');
    if (!p) return 0;
    p++;
    int i = 0;
    while (*p && *p != '"' && i < n - 1) out[i++] = *p++;
    out[i] = 0;
    return i > 0;
}
static int parse_hook(const char *j) {
    hk_ver[0] = hk_file[0] = hk_hash[0] = 0;
    hk_size = 0;
    if (!json_str(j, "hook", hk_ver, 64) || !json_str(j, "file", hk_file, 120) || !json_str(j, "sha256", hk_hash, 65)) return 0;
    const char *z = strstr(j, "\"size\":");
    hk_size = z ? _strtoui64(z + 7, NULL, 10) : 0;
    return strlen(hk_hash) == 64 && hk_size > 0 && !strchr(hk_file, '\\') && !strchr(hk_file, '/');
}
/* hook_x<scale>.json next to this program, else (online = 1) at the download address; 0 when there is none (an older release) */
static int load_hook(int sc, int online) {
    wchar_t nm[80], p[MAX_PATH];
    swprintf(nm, 80, L"F4U_HD_hook_x%d.json", sc);
    hk_local = 0;
    join(p, pkg, nm);
    char *j = read_file_text(p);
    if (j) { int ok = parse_hook(j); free(j); if (ok) { hk_local = 1; return 1; } }
    if (online && baseurl[0]) {
        wchar_t u[1200];
        url_of(u, 1200, nm);
        if (!u[0]) return 0;
        int pq = http_quiet;
        http_quiet = 1;
        j = http_text(u);
        http_quiet = pq;
        if (j) { int ok = parse_hook(j); free(j); if (ok) return 1; }
    }
    return 0;
}
static void marker_hook(const wchar_t *d, char *hv, char *hs) {
    wchar_t p[MAX_PATH];
    join(p, d, L"f4u_hd\\INSTALLED_BY_HD.txt");
    char *t = read_file_text(p);
    hv[0] = hs[0] = 0;
    if (!t) return;
    const char *v = strstr(t, "\nhook ");
    if (v) { v += 6; int n = 0; while (*v && *v != '\r' && *v != '\n' && n < 60) hv[n++] = *v++; hv[n] = 0; }
    const char *s = strstr(t, "\nhooksha ");
    if (s) { s += 9; int n = 0; while (*s && *s != '\r' && *s != '\n' && n < 64) hs[n++] = *s++; hs[n] = 0; }
    free(t);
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
/* The HD program version that is really in the game folder's winmm.dll: the hook carries its version as a NUL-delimited string "v<2 digits>r<digits>[letter]" (HOOK_VERSION). A hook that was put there by hand
   (the .cmd packages, a test copy) does not change the install marker, so the marker can say an older version than the file. Returns 1 and the version when the file is there and has such a string. */
static int dll_hook_version(const wchar_t *d, char *out) {
    wchar_t p[MAX_PATH];
    join(p, d, L"winmm.dll");
    out[0] = 0;
    FILE *f = _wfopen(p, L"rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 8 * 1024 * 1024) { fclose(f); return 0; }
    unsigned char *b = (unsigned char *)malloc((size_t)n + 1);
    size_t k = b ? fread(b, 1, (size_t)n, f) : 0;
    fclose(f);
    int found = 0;
    for (size_t i = 0; b && i + 4 < k && !found; i++) {
        if (b[i] != 'v' || !isdigit(b[i + 1]) || !isdigit(b[i + 2]) || (i && b[i - 1] != 0)) continue;
        size_t j = i + 3;
        if (j < k && b[j] == 'r') {
            j++;
            size_t dg = 0;
            while (j < k && isdigit(b[j])) { j++; dg++; }
            if (!dg) continue;
            if (j < k && b[j] >= 'a' && b[j] <= 'z') j++;
        } else continue;                       /* only the "v45r30" form: a plain "v43" may be a picture data version */
        if (j >= k || b[j] != 0 || j - i > 12) continue;
        memcpy(out, b + i, j - i);
        out[j - i] = 0;
        found = 1;
    }
    free(b);
    return found;
}

/* the version of the hook that is installed: the one inside winmm.dll when it can be read, else the one in the install marker */
static void effective_hook(const wchar_t *d, char *hv, char *hs) {
    char real[64];
    marker_hook(d, hv, hs);
    if (dll_hook_version(d, real)) strcpy(hv, real);
}

/* the one scale whose pictures are in f4u_hd (x18 / x24 / x36 with ui_hd.bin), when there is no install marker (a folder prepared by hand): 0 when none or several */
static int scale_from_folders(const wchar_t *d) {
    int n = 0, last = 0;
    static const int sc[3] = { 18, 24, 36 };
    for (int i = 0; i < 3; i++) {
        wchar_t rel[80], p[MAX_PATH];
        swprintf(rel, 80, L"f4u_hd\\x%d\\ui_hd.bin", sc[i]);
        join(p, d, rel);
        if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) { n++; last = sc[i]; }
    }
    return n == 1 ? last : 0;
}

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
    int si = sidx(sc);
    if (si >= 0 && av_ver[si][0]) { strcpy(ver, av_ver[si]); return 2; }
    return 0;
}

/* an online check found a newer HD program for this scale than the installed one (the hook version, or else the version of the volumes it came with) */
static int hook_newer(int sc, const char *iver, const wchar_t *d) {
    char hv[64], hs[65];
    int si = sidx(sc);
    if (si < 0 || !av_hook[si][0]) return 0;
    effective_hook(d, hv, hs);
    return ver_cmp(hv[0] ? hv : iver, av_hook[si]) < 0;
}

/* A newer HD program on the network than the one installed here: a red notice and a button of its own (the main button keeps installing / switching the chosen scale). Pressing it selects the
   installed scale and starts the normal install, which then replaces only the hook (about 0.1 MB) when the pictures are current. Needs the install marker; shown after an update check has found the hook. */
static int hook_update_scale(wchar_t *d, char *iver, int *dnew, char *newhook) {
    int isc = 0;
    int has = valid_game(d) && marker_info(d, &isc, iver);
    if (!has && valid_game(d) && (isc = scale_from_folders(d)) != 0) { has = 1; iver[0] = 0; }   /* no marker: a folder prepared by hand */
    if (!has || sidx(isc) < 0 || !hook_newer(isc, iver, d)) return 0;
    char aver[64];
    int src = available_version(isc, aver);
    *dnew = src && iver[0] ? ver_cmp(iver, aver) < 0 : 0;
    strcpy(newhook, av_hook[sidx(isc)]);
    return isc;
}

static void update_hook_notice(void) {
    wchar_t d[MAX_PATH], t[400], w1[80], w2[80];
    char iver[64] = "", nh[64] = "", hv[64], hs[65];
    int dnew = 0;
    cleaned_path(d);
    int isc = hook_update_scale(d, iver, &dnew, nh);
    if (!isc) { ShowWindow(hNotice, SW_HIDE); ShowWindow(hHookBtn, SW_HIDE); return; }
    effective_hook(d, hv, hs);
    wide_of(nh, w1, 80);
    wide_of(hv[0] ? hv : iver, w2, 80);
    if (dnew) swprintf(t, 400, T(L"▶ x%d 有新版（圖片資料和畫質程式 %ls，你的是 %ls）。強烈建議按右邊的「套用更新」，會下載新圖片，換成最新的所有優化。", L"> A newer x%d is available (pictures and HD program %ls; yours is %ls). Strongly recommended: press Apply update; new pictures are downloaded, all the latest optimizations apply."), isc, w1, w2);
    else swprintf(t, 400, T(L"▶ 有新版畫質程式 %ls（你的是 %ls），包含最新的所有優化。強烈建議按右邊的「套用更新」，只下載約 0.25 MB。", L"> Strongly recommended: HD program update %ls (yours: %ls) with all the latest optimizations. Press Apply update (0.25 MB)."), w1, w2);
    SetWindowTextW(hNotice, t);
    SetWindowTextW(hHookBtn, dnew ? T(L"套用更新（需下載）", L"Apply update (download)") : T(L"套用更新（約 0.25 MB）", L"Apply update (about 0.25 MB)"));
    ShowWindow(hNotice, SW_SHOW);
    ShowWindow(hHookBtn, SW_SHOW);
}

/* f4u_hd\x<scale>_COMPLETE.txt: written when the pictures of that scale were installed completely ("version v43r1"). It is what lets the program switch back to a scale whose
   pictures are still on disk without downloading them again. */
static ULONGLONG file_size(const wchar_t *p);
static int sha256_file(const wchar_t *p, char *hex, ULONGLONG *doneall, ULONGLONG total);

static void scale_record_path(wchar_t *out, const wchar_t *d, int sc) {
    wchar_t rel[80];
    swprintf(rel, 80, L"f4u_hd\\x%d_COMPLETE.txt", sc);
    join(out, d, rel);
}

/* f4u_hd\options.txt lines managed here (hd_options.h; plan 2026-12-02): "all_cores=1" (default ON when the line is missing) and "threads=N" (the hook's row-job threads; the starting number depends on the scale,
   cut to the logical processors of this PC). A switch from another scale moves threads to the new scale's starting number only when it still holds the old scale's one; an edited value stays. The summary.txt
   of the scale that was in use is renamed first, so that the next run starts a new one. old_sc = the scale installed before (0 = none). Called after a successful install / switch / hook update. */
static void apply_scale_options(int old_sc) {
    wchar_t p[MAX_PATH], stamp[32];
    SYSTEM_INFO si;
    SYSTEMTIME st;
    char rep[200];
    GetSystemInfo(&si);
    GetLocalTime(&st);
    swprintf(stamp, 32, L"%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    if (hdo_rotate_summary(gamedir, old_sc, scale, stamp))
        logline(T(L"上一個倍數（x%d）的分析記錄 summary.txt 已改名保存（f4u_blitlog 資料夾，summary_x%d_…）。", L"The analysis log summary.txt of the previous scale (x%d) was kept under a new name (folder f4u_blitlog, summary_x%d_...)."), old_sc, old_sc);
    join(p, gamedir, L"f4u_hd\\options.txt");
    if (hdo_apply_options(p, old_sc, scale, (int)si.dwNumberOfProcessors, rep, sizeof rep)) {
        wchar_t w[200];
        for (size_t k = strlen(rep); k > 0 && rep[k - 1] == ' '; k--) rep[k - 1] = 0;
        MultiByteToWideChar(CP_ACP, 0, rep, -1, w, 200);
        logline(T(L"這台電腦有 %d 個邏輯處理器；options.txt 已寫入：%ls（all_cores=1：解除遊戲被限制在單一處理器上的限制，自訂的執行緒數才會生效；threads：繪圖執行緒數，可以自己改，0 = 由外掛決定）。", L"This PC has %d logical processors; options.txt now has: %ls (all_cores=1: lifts the single-processor limit so your thread number applies; threads: the drawing threads, you may edit it, 0 = the hook decides)."), (int)si.dwNumberOfProcessors, w);
    }
    {   /* the feature lines of an older build are reset once, the thread settings stay (hd_options.h, hdo_migrate) */
        int did = 0, nrem = hdo_migrate(p, HDO_OPTIONS_BUILD, &did);
        if (did && nrem > 0) logline(T(L"這是新版的功能更新：options.txt 裡舊版留下的功能設定（%d 行）已重設為最新版預設，你自訂的執行緒數（threads、all_cores）保留；之後在「其他調整」做的選擇會一直保留。", L"This is a feature update: %d old feature setting line(s) in options.txt were reset to the new defaults; your own thread settings (threads, all_cores) are kept; choices you make later in \"Other tweaks\" stay."), nrem);
    }
}

static void scale_record_write(int sc, const char *ver) {
    wchar_t p[MAX_PATH];
    scale_record_path(p, gamedir, sc);
    FILE *f = _wfopen(p, L"wb");
    if (!f) return;
    fprintf(f, "F4U AI HD scale x%d complete\r\nversion %s\r\n", sc, ver);
    fclose(f);
}

static int scale_record_ver(const wchar_t *d, int sc, char *ver) {
    wchar_t p[MAX_PATH];
    scale_record_path(p, d, sc);
    char *t = read_file_text(p);
    ver[0] = 0;
    if (!t) return 0;
    const char *v = strstr(t, "version ");
    if (v) { int n = 0; v += 8; while (*v && *v != '\r' && *v != '\n' && n < 60) ver[n++] = *v++; ver[n] = 0; }
    free(t);
    return 1;
}

/* the pictures of the loaded package (items[]) are all in the game folder with the right size, and with the right SHA-256 when `hash` is set; winmm.dll (the HD program is a
   separate matter) and options.txt (the player's own) are left out. */
static int scale_files_ok(int hash) {
    ULONGLONG total = 0, done = 0;
    for (int i = 0; i < nitems; i++) if (wcscmp(items[i].rel, L"winmm.dll") && wcscmp(items[i].rel, L"f4u_hd\\options.txt")) total += items[i].size;
    if (!total) total = 1;
    for (int i = 0; i < nitems; i++) {
        wchar_t p[MAX_PATH];
        char hex[65];
        if (!wcscmp(items[i].rel, L"winmm.dll") || !wcscmp(items[i].rel, L"f4u_hd\\options.txt")) continue;
        join(p, gamedir, items[i].rel);
        if (file_size(p) != items[i].size) return 0;
        if (hash) {
            if (!sha256_file(p, hex, &done, total) || _stricmp(hex, items[i].hash)) return 0;
        }
    }
    return 1;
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
        else {
            int anyx = 0;
            for (int k = 0; k < 3; k++) { wchar_t q[MAX_PATH]; swprintf(q, MAX_PATH, L"%ls\\f4u_hd\\x%d", d, SCALES[k]); if (file_exists(q)) anyx = 1; }
            swprintf(msg, 1200, L"%ls", anyx ? T(L"遊戲資料夾正確。這裡有 HD 圖片，但沒有安裝記錄（不是用本程式安裝的）；按「檢查檔案」可以判斷目前用的是哪個倍數。", L"Game folder found. HD pictures are here but there is no install record (not installed by this program); press Verify files to find out which scale is in use.")
                          : T(L"遊戲資料夾正確。尚未安裝 HD。", L"Game folder found. HD is not installed."));
        }
        int sc = chosen();
        int src = available_version(sc, aver);
        if (sc && src) {
            wide_of(aver, w2, 80);
            wchar_t l2[400];
            swprintf(l2, 400, T(L"\n可安裝：x%d 版本 %ls（%ls）", L"\nAvailable: x%d version %ls (%ls)"), sc, w2, src == 1 ? T(L"本資料夾", L"this folder") : T(L"網路", L"online"));
            wcscat(msg, l2);
            if (has && isc == sc) {
                int c = iver[0] ? ver_cmp(iver, aver) : -1;
                int hn = c == 0 && hook_newer(sc, iver, d);
                wcscat(msg, c < 0 ? T(L" → 有新版本，按「套用更新」就會換成新版", L" -> a newer version is available; press Apply update") : c == 0 ? (hn ? T(L" → 圖片已是最新；有新版畫質程式（很小的檔案）", L" -> pictures up to date; a newer HD program (small file) is available") : T(L" → 已是最新版", L" -> up to date")) : T(L" → 已安裝的版本比較新", L" -> the installed version is newer"));
            } else if (has) {
                char rv[64];
                if (scale_record_ver(d, sc, rv)) swprintf(l2, 400, T(L" → 按「安裝」會把 x%d 換成 x%d（這裡已有 x%d 的圖片，只換畫質程式，不用重新下載）", L" -> Install will switch x%d to x%d (the x%d pictures are already here: only the HD program is replaced, nothing is downloaded again)"), isc, sc, sc);
                else swprintf(l2, 400, T(L" → 按「安裝」會把 x%d 換成 x%d（若這裡已有 x%d 的完整圖片，會先核對，不用重新下載）", L" -> Install will switch x%d to x%d (if complete x%d pictures are already here they are checked first and not downloaded again)"), isc, sc, sc);
                wcscat(msg, l2);
            }
        } else if (sc && baseurl[0]) wcscat(msg, T(L"\n可安裝的版本：還不知道，按「查詢新版本」上網問一下（只查詢，不會改任何檔案）。", L"\nAvailable version: not known yet; press Find new version to ask the network (it only asks, nothing is changed)."));
        if (!can_write(d)) {
            wcscat(msg, is_elevated() ? T(L"\n⚠ 即使是系統管理員也無法寫入這個資料夾，請檢查資料夾權限。", L"\nWARNING: this folder cannot be written even as administrator; check its permissions.")
                                      : T(L"\n⚠ 這個資料夾需要系統管理員權限才能寫入；按「安裝」「移除」時會請你以系統管理員身分重新開啟本程式（會跳出 Windows 的權限詢問）。", L"\nWARNING: this folder needs administrator rights to write; Install / Remove will ask to reopen this program as administrator (Windows will show a permission prompt)."));
        }
    }
    SetWindowTextW(hStatus, msg);
    update_hook_notice();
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
        vol_url(url, 1200, vols[i].file);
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

/* puts the HD program described by hk_* (see load_hook) in place of the game folder's winmm.dll: downloaded, or copied when the two files lie next to this program; size and SHA-256 are checked first */
static int install_hook(void) {
    wchar_t wf[120], wv[80], tmp[MAX_PATH], dst[MAX_PATH], dld[MAX_PATH], url[1200];
    char hex[65];
    MultiByteToWideChar(CP_UTF8, 0, hk_file, -1, wf, 120);
    wide_of(hk_ver, wv, 80);
    join(dld, gamedir, L"f4u_hd\\_download");
    make_dirs(dld);
    CreateDirectoryW(dld, NULL);
    join(tmp, dld, wf);
    if (hk_local) {
        wchar_t src[MAX_PATH];
        join(src, pkg, wf);
        if (file_size(src) != hk_size || !sha256_file(src, hex, NULL, 0) || _stricmp(hex, hk_hash)) { logline(T(L"畫質程式檔 %ls 不存在或內容不對。", L"The HD program file %ls is missing or wrong."), wf); return 0; }
        if (!CopyFileW(src, tmp, FALSE)) { logline(T(L"無法複製 %ls（錯誤 %lu）", L"Cannot copy %ls (error %lu)"), wf, GetLastError()); return 0; }
    } else {
        ULONGLONG done = 0;
        url_of(url, 1200, wf);
        if (!url[0]) { logline(T(L"找不到畫質程式檔 %ls。", L"The HD program file %ls was not found."), wf); return 0; }
        logline(T(L"下載畫質程式 %ls（%ls，%.2f MB）", L"Downloading the HD program %ls (%ls, %.2f MB)"), wf, wv, hk_size / 1e6);
        if (!download_file(url, tmp, hk_size, hk_hash, wf, &done, hk_size)) return 0;
    }
    join(dst, gamedir, L"winmm.dll");
    SetFileAttributesW(dst, FILE_ATTRIBUTE_NORMAL);
    if (file_exists(dst) && !DeleteFileW(dst)) { logline(T(L"無法換掉 winmm.dll，遊戲還在執行嗎？", L"Could not replace winmm.dll. Is the game still running?")); return 0; }
    if (!MoveFileW(tmp, dst)) { logline(T(L"無法完成 winmm.dll（錯誤 %lu）", L"Cannot finish winmm.dll (error %lu)"), GetLastError()); return 0; }
    RemoveDirectoryW(dld);   /* only when empty */
    strcpy(inst_hook, hk_ver);
    strcpy(inst_hooksha, hk_hash);
    logline(T(L"畫質程式已更新：%ls", L"HD program updated: %ls"), wv);
    return 1;
}

static void write_marker(const wchar_t *mk, int sc, const char *ver) {
    FILE *f = _wfopen(mk, L"wb");
    if (!f) return;
    fprintf(f, "F4U AI HD scale x%d\r\nversion %s\r\n", sc, ver);
    if (inst_hook[0]) fprintf(f, "hook %s\r\nhooksha %s\r\n", inst_hook, inst_hooksha);
    fclose(f);
}

static DWORD WINAPI do_install(LPVOID _) {
    wchar_t src[MAX_PATH], dst[MAX_PATH], bak[MAX_PATH], mk[MAX_PATH];
    int ok = 0;
    if (game_running()) { logline(T(L"請先關閉遊戲。", L"Close the game first.")); goto end; }
    if (!load_source(scale)) goto end;
    int old_sc = 0;
    { char ov[64]; marker_info(gamedir, &old_sc, ov); }   /* the scale installed before this run (0 = none) */
    inst_hook[0] = inst_hooksha[0] = 0;
    {   /* the pictures of the installed version are current: only a newer HD program (a small file) is needed */
        int isc = 0;
        char iv[64], ihv[64], ihs[65];
        int has = marker_info(gamedir, &isc, iv);
        effective_hook(gamedir, ihv, ihs);
        if (has && isc == scale && iv[0] && !ver_cmp(iv, pkgver) && load_hook(scale, remote == 1) && ver_cmp(ihv[0] ? ihv : iv, hk_ver) < 0) {
            wchar_t m2[MAX_PATH];
            join(m2, gamedir, L"f4u_hd\\INSTALLED_BY_HD.txt");
            logline(T(L"圖片已是最新版，只更新畫質程式（很小的檔案）。", L"The pictures are up to date; only the HD program (a small file) is updated."));
            if (!install_hook()) goto end;
            write_marker(m2, scale, iv);
            scale_record_write(scale, iv);
            apply_scale_options(scale);
            logline(T(L"更新完成。照平常啟動遊戲。", L"Updated. Start the game as usual."));
            ok = 1;
            goto end;
        }
    }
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
    if (remote == 1) {   /* the pictures of this scale are already on disk (the other scale was in use, or an older install): no download, only the HD program */
        char rv[64];
        int rec = scale_record_ver(gamedir, scale, rv);
        logline(T(L"檢查這裡是否已有 x%d 的完整圖片……", L"Checking whether the complete x%d pictures are already here ..."), scale);
        int have = rec ? (rv[0] && !ver_cmp(rv, pkgver) && scale_files_ok(0)) : scale_files_ok(1);
        if (have && load_hook(scale, 1)) {
            logline(T(L"x%d 的圖片已經在這裡，不用重新下載，只換畫質程式。", L"The x%d pictures are already here: nothing is downloaded, only the HD program is replaced."), scale);
            if (!install_hook()) goto end;
            write_marker(mk, scale, pkgver);
            scale_record_write(scale, pkgver);
            apply_scale_options(old_sc);
            logline(T(L"已切換到 x%d。照平常啟動遊戲；End 鍵開關 HD。", L"Switched to x%d. Start the game as usual; the End key switches HD on and off."), scale);
            ok = 1;
            goto end;
        }
        logline(T(L"沒有完整的 x%d 圖片，會下載。", L"No complete x%d pictures here; they will be downloaded."), scale);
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
    if (remote && load_hook(scale, remote == 1) && !install_hook()) logline(T(L"新版畫質程式沒有裝成，會留用分卷檔裡的版本（之後可以按「套用更新」再試）。", L"The newer HD program was not installed; the one from the volumes stays (press Apply update to try again later)."));
    write_marker(mk, scale, pkgver);
    scale_record_write(scale, pkgver);
    apply_scale_options(old_sc);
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

/* ---- Remove with more than one scale on disk: keep the scale in use, remove the ticked others ----
 * The scale in use = the scale whose published HD program is winmm.dll (else the scale in the install marker); the marker's scale is kept too. Only f4u_hd\x<N> (and its x<N>_COMPLETE.txt) of ticked
 * scales are deleted; nothing else is touched. /trim:18+36 does the same without the dialog (for tests and for the administrator restart). */
static int trim_sel[3];                     /* the scales to remove (dialog or /trim:) */

static ULONGLONG tree_size(const wchar_t *dir) {
    ULONGLONG t = 0;
    wchar_t pat[MAX_PATH];
    join(pat, dir, L"*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        wchar_t p[MAX_PATH];
        join(p, dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) t += tree_size(p);
        else t += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return t;
}

static int scale_dir(const wchar_t *gd, int sc, wchar_t *out) {
    swprintf(out, MAX_PATH, L"%ls\\f4u_hd\\x%d", gd, sc);
    return file_exists(out);
}

/* the scales that stay: keep[i] = 1 for the scale in use and for the one the marker names; returns the scale in use (0 = could not be found) */
static int keep_scales(const wchar_t *gd, int *keep) {
    wchar_t p[MAX_PATH];
    char wh[65];
    ULONGLONG dn = 0;
    int cur = 0, msc = 0;
    char mv[64];
    keep[0] = keep[1] = keep[2] = 0;
    join(p, gd, L"winmm.dll");
    if (file_exists(p) && file_size(p) && sha256_file(p, wh, &dn, file_size(p))) {
        for (int i = 0; i < 3 && !cur; i++) if (load_hook(SCALES[i], 1) && !_stricmp(wh, hk_hash)) cur = SCALES[i];
    }
    if (marker_info(gd, &msc, mv) && sidx(msc) >= 0) { keep[sidx(msc)] = 1; if (!cur) cur = msc; }
    if (cur) keep[sidx(cur)] = 1;
    return cur;
}

static int trim_done, trim_res, trim_has_marker, trim_nbox, trim_box_scale[3];
static HWND hTrim, hTrimChk[4];
static ULONGLONG trim_size_of[3];
static int trim_cur;

static LRESULT CALLBACK trim_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            for (int k = 0; k < trim_nbox; k++) if (SendMessageW(hTrimChk[k], BM_GETCHECK, 0, 0) == BST_CHECKED) trim_sel[sidx(trim_box_scale[k])] = 1;
            trim_res = (trim_has_marker && SendMessageW(hTrimChk[trim_nbox], BM_GETCHECK, 0, 0) == BST_CHECKED) ? 2 : 1;
            trim_done = 1;
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) { trim_res = 0; trim_done = 1; return 0; }
        break;
    case WM_CLOSE: trim_res = 0; trim_done = 1; return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

/* 0 = cancelled or nothing chosen, 1 = remove the ticked other scales (trim_sel), 2 = remove everything (the old Remove), 3 = no choice to offer (one scale only, or the scale in use is unknown): the old Remove */
static int trim_dialog(const wchar_t *d) {
    int keep[3], others = 0;
    wchar_t p[MAX_PATH], mk[MAX_PATH];
    memset(trim_sel, 0, sizeof trim_sel);
    int cur = keep_scales(d, keep);
    SendMessageW(hBar, PBM_SETPOS, 0, 0);
    if (!cur) return 3;
    trim_nbox = 0;
    for (int i = 0; i < 3; i++) {
        if (keep[i] || !scale_dir(d, SCALES[i], p)) continue;
        trim_box_scale[trim_nbox] = SCALES[i];
        trim_size_of[i] = tree_size(p);
        trim_nbox++;
        others++;
    }
    if (!others) return 3;
    join(mk, d, L"f4u_hd\\INSTALLED_BY_HD.txt");
    trim_has_marker = file_exists(mk);
    trim_cur = cur;
    static int registered = 0;
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = trim_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"F4UHDTrim";
        RegisterClassW(&wc);
        registered = 1;
    }
    int nrows = trim_nbox + (trim_has_marker ? 1 : 0);
    int cw = 460, ch = 16 + 96 + 30 * nrows + 16 + 36 + 14;
    RECT r = { 0, 0, S(cw), S(ch) };
    AdjustWindowRect(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE);
    RECT mr;
    GetWindowRect(hMain, &mr);
    int x = mr.left + ((mr.right - mr.left) - (r.right - r.left)) / 2, y = mr.top + 60;
    hTrim = CreateWindowExW(WS_EX_DLGMODALFRAME, L"F4UHDTrim", T(L"移除其他倍數", L"Remove other scales"), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, x, y, r.right - r.left, r.bottom - r.top, hMain, NULL, GetModuleHandleW(NULL), NULL);
    wchar_t txt[800], sz[80], keepl[120] = L"";
    for (int i = 0; i < 3; i++) if (keep[i]) { wchar_t t1[30]; swprintf(t1, 30, L"%lsx%d", keepl[0] ? L"、" : L"", SCALES[i]); wcscat(keepl, t1); }
    swprintf(txt, 800, T(L"這個遊戲資料夾裡有多個倍數的圖片。\n保留：%ls（目前使用的版本）。\n勾選要移除的其他倍數，沒勾的不會動；移除後要用的話得重新下載。", L"This game folder holds the pictures of more than one scale.\nKept: %ls (the version in use).\nTick the other scales to remove; unticked ones are left alone. A removed scale has to be downloaded again to use it."), keepl);
    HWND st = CreateWindowExW(0, L"STATIC", txt, WS_CHILD | WS_VISIBLE, S(16), S(12), S(cw - 32), S(84), hTrim, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(st, WM_SETFONT, (WPARAM)hFont, TRUE);
    for (int k = 0; k < trim_nbox; k++) {
        swprintf(sz, 80, T(L"移除 x%d 的圖片（約 %.1f GB）", L"Remove the x%d pictures (about %.1f GB)"), trim_box_scale[k], (double)trim_size_of[sidx(trim_box_scale[k])] / 1073741824.0);
        hTrimChk[k] = CreateWindowExW(0, L"BUTTON", sz, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(24), S(16 + 96 + 30 * k - 6), S(cw - 48), S(24), hTrim, NULL, GetModuleHandleW(NULL), NULL);
        SendMessageW(hTrimChk[k], WM_SETFONT, (WPARAM)hFont, TRUE);
    }
    if (trim_has_marker) {
        swprintf(txt, 800, T(L"連 x%d 一起移除（完整移除 AI HD，還原原版）", L"Also remove x%d in use (remove AI HD completely)"), cur);
        hTrimChk[trim_nbox] = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, S(24), S(16 + 96 + 30 * trim_nbox - 6), S(cw - 48), S(24), hTrim, NULL, GetModuleHandleW(NULL), NULL);
        SendMessageW(hTrimChk[trim_nbox], WM_SETFONT, (WPARAM)hFont, TRUE);
    }
    int by = 16 + 96 + 30 * nrows + 16;
    HWND ok = CreateWindowExW(0, L"BUTTON", T(L"移除勾選的", L"Remove ticked"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(cw - 16 - 100 - 8 - 140), S(by), S(140), S(34), hTrim, (HMENU)(INT_PTR)IDOK, GetModuleHandleW(NULL), NULL);
    HWND no = CreateWindowExW(0, L"BUTTON", T(L"取消", L"Cancel"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, S(cw - 16 - 100), S(by), S(100), S(34), hTrim, (HMENU)(INT_PTR)IDCANCEL, GetModuleHandleW(NULL), NULL);
    SendMessageW(ok, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(no, WM_SETFONT, (WPARAM)hFont, TRUE);
    trim_done = 0;
    EnableWindow(hMain, FALSE);
    MSG msg;
    while (!trim_done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hTrim, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(hMain, TRUE);
    DestroyWindow(hTrim);
    SetForegroundWindow(hMain);
    if (trim_res == 1) {
        int any = 0;
        for (int i = 0; i < 3; i++) any |= trim_sel[i];
        if (!any) { logline(T(L"沒有勾選任何倍數，沒有改動任何東西。", L"No scale was ticked. Nothing was changed.")); return 0; }
    }
    return trim_res;
}

static DWORD WINAPI do_trim(LPVOID _) {
    int ok = 0, keep[3], cur;
    wchar_t d[MAX_PATH], rec[MAX_PATH];
    if (game_running()) { logline(T(L"請先關閉遊戲。", L"Close the game first.")); goto end; }
    cur = keep_scales(gamedir, keep);
    if (!cur) { logline(T(L"找不到目前使用的是哪個倍數，為了安全，沒有移除任何東西。", L"The scale in use could not be found; to be safe nothing was removed.")); goto end; }
    for (int i = 0; i < 3; i++) {
        if (!trim_sel[i]) continue;
        int sc = SCALES[i];
        if (keep[i]) { logline(T(L"x%d 是目前使用（或安裝記錄登記）的倍數，保留，沒有移除。", L"x%d is the scale in use (or named by the install record): kept, not removed."), sc); continue; }
        if (!scale_dir(gamedir, sc, d)) { logline(T(L"x%d：這裡沒有圖片，略過。", L"x%d: no pictures here, skipped."), sc); continue; }
        ULONGLONG sz = tree_size(d);
        delete_tree(d);
        scale_record_path(rec, gamedir, sc);
        DeleteFileW(rec);
        if (file_exists(d)) logline(T(L"x%d：有些檔案無法刪除（遊戲還在執行嗎？）。", L"x%d: some files could not be deleted (is the game still running?)."), sc);
        else logline(T(L"已移除 x%d 的圖片，釋出約 %.1f GB。", L"Removed the x%d pictures, about %.1f GB freed."), sc, (double)sz / 1073741824.0);
    }
    logline(T(L"保留的版本沒有動。", L"The version in use was not touched."));
    ok = 1;
end:
    PostMessageW(hMain, WM_DONE, ok, 0);
    return 0;
}

/* "Verify files" without the marker: which scale's pictures and which HD program are in the game folder. The active scale is the one whose hook is winmm.dll (the hook is made per scale);
   pictures of other scales may be on disk too. Reads every scale's manifest and hook json (local or online) and compares file sizes, and the SHA-256 of winmm.dll with the published hooks and
   with the winmm.dll inside each scale's package. Returns the scale whose hook is installed (0 = none / unknown) and the hash of that hook in `wm_ok` (what a verify of winmm.dll accepts). */
static const wchar_t *pkgver_w(void) {
    static wchar_t w[80];
    wide_of(pkgver, w, 80);
    return pkgver[0] ? w : L"?";
}

static int detect_installed(char *wm_ok) {
    wchar_t p[MAX_PATH];
    char wh[65] = "";
    ULONGLONG dn = 0;
    int found = 0;
    wm_ok[0] = 0;
    join(p, gamedir, L"winmm.dll");
    int have_w = file_exists(p) && sha256_file(p, wh, &dn, file_size(p) ? file_size(p) : 1);
    logline(T(L"--- 這個資料夾裡有什麼 ---", L"--- What is in this folder ---"));
    for (int i = 0; i < 3; i++) {
        int sc = SCALES[i], tot = 0, same = 0, hook_is = 0, pkg_is = 0;
        char pkgw[65] = "", hv[64] = "";
        wchar_t w1[80];
        if (!load_source(sc)) { logline(T(L"x%d：取得不到檔案清單，略過。", L"x%d: the file list is not available, skipped."), sc); continue; }
        for (int k = 0; k < nitems; k++) {
            if (!wcscmp(items[k].rel, L"winmm.dll")) { strcpy(pkgw, items[k].hash); continue; }
            if (!wcscmp(items[k].rel, L"f4u_hd\\options.txt")) continue;
            tot++;
            join(p, gamedir, items[k].rel);
            if (file_size(p) == items[k].size) same++;
        }
        if (load_hook(sc, 1)) {
            strcpy(hv, hk_ver);
            hook_is = have_w && !_stricmp(wh, hk_hash);
        }
        pkg_is = have_w && pkgw[0] && !_stricmp(wh, pkgw);
        if (hook_is || pkg_is) { found = sc; strcpy(wm_ok, hook_is ? hk_hash : pkgw); }
        wide_of(hv, w1, 80);
        swprintf(p, MAX_PATH, L"%ls\\f4u_hd\\x%d", gamedir, sc);
        if (!same && !file_exists(p)) logline(T(L"x%d：沒有圖片。", L"x%d: no pictures."), sc);
        else if (same == tot) logline(T(L"x%d：圖片齊全（%d 個檔案，大小都相符）。", L"x%d: pictures complete (%d files, all sizes match)."), sc, tot);
        else logline(T(L"x%d：圖片 %d / %d 個檔案的大小與發布版相符。", L"x%d: %d of %d picture files have the size of the release."), sc, same, tot);
        if (same || file_exists(p)) {   /* the picture data version of this scale: its x<N>_COMPLETE.txt record, else the install marker if it names this scale */
            char rv[64], mv[64];
            int msc = 0, hasrec = scale_record_ver(gamedir, sc, rv) && rv[0];
            if (!hasrec && marker_info(gamedir, &msc, mv) && msc == sc && mv[0]) { strcpy(rv, mv); hasrec = 1; }
            wchar_t w2[80];
            wide_of(rv, w2, 80);
            if (!hasrec) logline(T(L"x%d：資料版本不明（沒有記錄，舊安裝或不是用本程式裝的）；網路上最新是 %ls。", L"x%d: picture data version unknown (no record: an older install or not installed by this program); the newest online is %ls."), sc, pkgver_w());
            else if (pkgver[0] && !ver_cmp(rv, pkgver)) logline(T(L"x%d：資料版本 %ls（已是最新）。", L"x%d: picture data version %ls (up to date)."), sc, w2);
            else if (pkgver[0]) logline(T(L"x%d：資料版本 %ls；網路上最新是 %ls，可以按「套用更新」。", L"x%d: picture data version %ls; the newest online is %ls (press Apply update)."), sc, w2, pkgver_w());
            else logline(T(L"x%d：資料版本 %ls。", L"x%d: picture data version %ls."), sc, w2);
        }
        if (hook_is) logline(T(L"x%d：winmm.dll 就是 x%d 的已發布畫質程式 %ls  ← 目前使用的倍數", L"x%d: winmm.dll is the published x%d HD program %ls  <- the scale in use"), sc, sc, w1);
        else if (pkg_is) logline(T(L"x%d：winmm.dll 是 x%d 套件內的畫質程式（舊版）  ← 目前使用的倍數", L"x%d: winmm.dll is the HD program inside the x%d package (older)  <- the scale in use"), sc, sc);
    }
    if (!have_w) logline(T(L"這個資料夾沒有 winmm.dll：沒有啟用 HD。", L"There is no winmm.dll here: HD is not active."));
    else if (!found) logline(T(L"winmm.dll 不是任何已發布的 x18 / x24 / x36 畫質程式（可能是開發版或別的外掛）。", L"winmm.dll is not any published x18 / x24 / x36 HD program (a development build or another plug-in)."));
    else logline(T(L"目前使用的是 x%d。", L"The scale in use is x%d."), found);
    logline(T(L"--- 逐檔核對 x%d ---", L"--- File check of x%d ---"), scale);
    return found;
}

static DWORD WINAPI do_verify(LPVOID _) {
    int bad = 0, n = 0, ok = 0;
    ULONGLONG done = 0, total = 0;
    char ihv[64], ihs[65], wmok[65];
    int active = detect_installed(wmok);
    if (active && active != scale) logline(T(L"注意：你選的是 x%d，但目前使用的是 x%d；下面是 x%d 的核對結果。", L"Note: you chose x%d but x%d is in use; the check below is for x%d."), scale, active, scale);
    if (!load_source(scale)) goto end;
    load_hook(scale, 1);
    marker_hook(gamedir, ihv, ihs);   /* a HD program installed later than the volumes: its hash is in the marker */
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
        if (!wcscmp(items[i].rel, L"winmm.dll")) {   /* the hook of the marker, of this scale's package or the published hook of this scale are all right */
            if (!_stricmp(hex, items[i].hash) || (ihs[0] && !_stricmp(hex, ihs)) || (hk_hash[0] && !_stricmp(hex, hk_hash))) continue;
            logline(T(L"不一致：%ls（這個倍數的畫質程式不是已發布版本）", L"DIFFERENT: %ls (not a published HD program of this scale)"), items[i].rel);
            bad++;
            continue;
        }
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
    if (!scale && fn != do_remove && fn != do_trim) { MessageBoxW(hMain, T(L"請先選擇畫質倍數（A、B 或 C）。", L"Choose a scale first (A, B or C)."), L"F4U AI HD", MB_ICONWARNING); return; }
    wcscpy(gamedir, d);
    if (fn == do_remove && !auto_action) {   /* more than one scale on disk: ask which other scales to remove */
        int r = trim_dialog(d);
        if (r == 0) return;
        if (r == 1) fn = do_trim;
    }
    if (fn != do_verify && !can_write(d)) {
        if (is_elevated()) { MessageBoxW(hMain, T(L"即使是系統管理員也無法寫入這個資料夾，請檢查資料夾權限。", L"This folder cannot be written even as administrator; check its permissions."), L"F4U AI HD", MB_ICONERROR); return; }
        if (MessageBoxW(hMain, T(L"這個遊戲資料夾（例如在 C:\\Program Files 底下）需要系統管理員權限才能寫入。\n\n要以系統管理員身分重新開啟本程式嗎？接下來 Windows 會跳出權限詢問，請按「是」。", L"This game folder (for example under C:\\Program Files) needs administrator rights to write.\n\nReopen this program as administrator? Windows will show a permission prompt; choose Yes."), L"F4U AI HD", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        wchar_t exe[MAX_PATH], par[3 * MAX_PATH];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        wchar_t act[40];
        if (fn == do_trim) swprintf(act, 40, L"/trim:%d+%d+%d", trim_sel[0] ? 18 : 0, trim_sel[1] ? 24 : 0, trim_sel[2] ? 36 : 0);
        else wcscpy(act, fn == do_install ? L"/install" : fn == do_remove ? L"/remove" : L"/verify");
        swprintf(par, 3 * MAX_PATH, L"\"%ls\" %ls /scale:%d%ls", d, act, scale, zh ? L"" : L" /en");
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
        swprintf(nm, 80, L"F4U_HD_manifest_x%d.json", scale);
        url_of(u, 1200, nm);
        char *j = http_text(u);
        const char *v = j ? strstr(j, "\"version\":") : NULL;
        const char *q = v ? strchr(v + 10, '"') : NULL;
        if (q) {
            q++;
            int n = 0, si = sidx(scale);
            char tmpv[64];
            while (*q && *q != '"' && n < 60) tmpv[n++] = *q++;
            tmpv[n] = 0;
            if (si >= 0) { strcpy(av_ver[si], tmpv); av_hook[si][0] = 0; }
            wchar_t w[80];
            wide_of(tmpv, w, 80);
            logline(T(L"網路上 x%d 的最新版本：%ls", L"Latest online version of x%d: %ls"), scale, w);
            if (si >= 0 && load_hook(scale, 1)) {
                strcpy(av_hook[si], hk_ver);
                wide_of(hk_ver, w, 80);
                logline(T(L"網路上 x%d 的最新畫質程式：%ls", L"Latest online HD program of x%d: %ls"), scale, w);
            }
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

/* ---- start-up check (a few small files; failures are silent) ----
 * 1. self_update: F4U_HD_installer.json of the release says the newest build of this program (build, file, size, sha256); a higher build is downloaded, checked, and replaces this program (the running
 *    exe is renamed to .old, the new one takes its place, it is started with the same arguments and the old process ends; the new copy deletes the .old file).
 * 2. the newest data version and drawing-hook version of every scale (manifest_x<N>.json, hook_x<N>.json): the status and the install button say when an update is waiting.
 * 3. whatsnew_zh-TW.txt / whatsnew_en.txt: the "What's new" window. */
static int self_update(void) {
    wchar_t self[MAX_PATH], neu[MAX_PATH + 8], old[MAX_PATH + 8], u[1200], wf[120];
    char hash[65] = "", file[120] = "";
    GetModuleFileNameW(NULL, self, MAX_PATH);
    swprintf(neu, MAX_PATH + 8, L"%ls.new", self);
    swprintf(old, MAX_PATH + 8, L"%ls.old", self);
    url_of(u, 1200, L"F4U_HD_installer.json");
    if (!u[0]) return 0;
    char *j = http_text(u);
    if (!j) return 0;
    int build = 0;
    ULONGLONG size = 0;
    const char *b = strstr(j, "\"installer\":"), *z = strstr(j, "\"size\":");
    if (b) build = atoi(b + 12);
    if (z) size = _strtoui64(z + 7, NULL, 10);
    int okf = json_str(j, "sha256", hash, 65) && json_str(j, "file", file, 120);
    free(j);
    latest_build = build;
    if (!okf || build <= INSTALLER_BUILD) return 0;
    if (strlen(hash) != 64 || size < 100000 || size > (200ULL << 20) || strchr(file, '\\') || strchr(file, '/')) return 0;
    MultiByteToWideChar(CP_UTF8, 0, file, -1, wf, 120);
    logline(T(L"有新版安裝程式（第 %d 版，你目前是第 %d 版），正在下載並自動更新……", L"A newer installer (build %d, yours is build %d) is available; downloading and updating ..."), build, INSTALLER_BUILD);
    url_of(u, 1200, wf);
    if (!u[0]) return 0;
    ULONGLONG done = 0;
    DeleteFileW(neu);
    if (!download_file(u, neu, size, hash, wf, &done, size)) { logline(T(L"新版安裝程式沒有下載成功，這次先用目前的版本。", L"The new installer could not be downloaded; this version keeps running.")); return 0; }
    {   /* a Windows program must start with MZ */
        FILE *f = _wfopen(neu, L"rb");
        unsigned char mz[2] = { 0, 0 };
        if (f) { size_t got = fread(mz, 1, 2, f); (void)got; fclose(f); }
        if (mz[0] != 'M' || mz[1] != 'Z') { DeleteFileW(neu); return 0; }
    }
    SetFileAttributesW(old, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(old);
    if (!MoveFileExW(self, old, MOVEFILE_REPLACE_EXISTING)) {
        logline(T(L"無法自動替換安裝程式（錯誤 %lu，可能放在需要系統管理員權限的資料夾）。請到下載頁手動下載新版。", L"The installer could not replace itself (error %lu, maybe it lies in a folder that needs administrator rights). Please download the new version from the download page."), GetLastError());
        DeleteFileW(neu);
        return 0;
    }
    if (!MoveFileExW(neu, self, 0)) {
        MoveFileExW(old, self, MOVEFILE_REPLACE_EXISTING);   /* put the old one back */
        DeleteFileW(neu);
        logline(T(L"替換安裝程式失敗，已保留原來的版本。", L"Replacing the installer failed; the old one was kept."));
        return 0;
    }
    wchar_t cl[1700];
    swprintf(cl, 1700, L"\"%ls\" %ls /updated", self, g_cmdargs);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessW(NULL, cl, NULL, NULL, FALSE, 0, NULL, pkg, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        ExitProcess(0);
    }
    logline(T(L"安裝程式已更新到新版，請關掉這個視窗再重新開啟。", L"The installer was updated; please close this window and open it again."));
    return 1;
}

static DWORD WINAPI cleanup_old(LPVOID _) {
    wchar_t me[MAX_PATH + 8];
    GetModuleFileNameW(NULL, me, MAX_PATH);
    wcscat(me, L".new");
    DeleteFileW(me);
    GetModuleFileNameW(NULL, me, MAX_PATH);
    wcscat(me, L".old");
    for (int i = 0; i < 40 && GetFileAttributesW(me) != INVALID_FILE_ATTRIBUTES; i++) {
        SetFileAttributesW(me, FILE_ATTRIBUTE_NORMAL);
        if (DeleteFileW(me)) break;
        Sleep(500);
    }
    return 0;
}

static DWORD WINAPI do_startup(LPVOID _) {
    http_quiet = 1;
    self_update();
    for (int i = 0; i < 3; i++) {
        wchar_t nm[80], u[1200];
        swprintf(nm, 80, L"F4U_HD_manifest_x%d.json", SCALES[i]);
        url_of(u, 1200, nm);
        char *j = u[0] ? http_text(u) : NULL;
        if (j) { char v[64] = ""; if (json_str(j, "version", v, 64)) strcpy(av_ver[i], v); free(j); }
        if (load_hook(SCALES[i], 1)) strcpy(av_hook[i], hk_ver);
    }
    for (int k = 0; k < 2; k++) {
        const wchar_t *nm = k ? L"F4U_HD_whatsnew_en.txt" : L"F4U_HD_whatsnew_zh-TW.txt";
        wchar_t u[1200];
        url_of(u, 1200, nm);
        char *j = u[0] ? http_text(u) : NULL;
        if (j) { char *dst = k ? wn_en : wn_zh; strncpy(dst, j, 8999); dst[8999] = 0; free(j); }
    }
    http_quiet = 0;
    {
        int si = sidx(chosen());
        if (si >= 0 && av_ver[si][0]) {
            wchar_t w1[80], w2[80];
            wide_of(av_ver[si], w1, 80);
            wide_of(av_hook[si][0] ? av_hook[si] : av_ver[si], w2, 80);
            logline(T(L"已檢查網路上的更新。最新版本：資料 %ls、畫質程式 %ls。", L"Checked for updates online. Newest: data %ls, HD program %ls."), w1, w2);
        }
    }
    PostMessageW(hMain, WM_DONE, 1, 1);
    return 0;
}

static void start_startup(void) {
    busy = 1;
    EnableWindow(hInstall, FALSE); EnableWindow(hRemove, FALSE); EnableWindow(hVerify, FALSE); EnableWindow(hBrowse, FALSE); EnableWindow(hCheck, FALSE);
    for (int i = 0; i < 3; i++) EnableWindow(hRadio[i], FALSE);
    CloseHandle(CreateThread(NULL, 0, do_startup, NULL, 0, NULL));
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
static int (WINAPI *p_FromStream)(IStream *, void **);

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
    *(FARPROC *)&p_FromStream = GetProcAddress(h_gdip, "GdipLoadImageFromStream");   /* the pictures built into this program (resources) */
    if (!p_Startup || !p_LoadImage || !p_Dispose || !p_GetW || !p_GetH || !p_FromHDC || !p_DelGraphics || !p_DrawRect) { p_Startup = NULL; return 0; }
    GdipStartupInput in = { 1, NULL, FALSE, FALSE };
    if (p_Startup(&gdip_token, &in, NULL) != 0) { p_Startup = NULL; return 0; }
    return 1;
}

#define MAXPREV 40
typedef struct { wchar_t name[80]; wchar_t before[MAX_PATH], after[MAX_PATH]; int rb, ra; } Pair;   /* rb / ra: resource ids of the built-in pictures (0 = use the files) */
static Pair pairs[MAXPREV];
static int npairs = 0, pidx = 0, pafter = 1;
static void *pimg = NULL;
static IStream *pstream = NULL;   /* keeps the memory of a built-in picture alive while GDI+ uses it */

static const wchar_t *const PREV_NAMES[8] = { L"dragon", L"snake", L"river", L"magic1", L"magic2", L"magic3", L"magic4", L"magic5" };   /* resource id 200 + 2 * i = original, +1 = AI */
static int load_resource_image(int id, void **img) {
    HRSRC r = FindResourceW(NULL, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    if (!r) return 0;
    HGLOBAL g = LoadResource(NULL, r);
    DWORD n = SizeofResource(NULL, r);
    const void *p = g ? LockResource(g) : NULL;
    if (!p || !n || !p_FromStream) return 0;
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, n);
    if (!m) return 0;
    memcpy(GlobalLock(m), p, n);
    GlobalUnlock(m);
    IStream *s = NULL;
    if (CreateStreamOnHGlobal(m, TRUE, &s) != S_OK) { GlobalFree(m); return 0; }
    if (p_FromStream(s, img) != 0) { s->lpVtbl->Release(s); *img = NULL; return 0; }
    pstream = s;
    return 1;
}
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
    npairs = 0;
    for (int i = 0; i < 8; i++) {   /* the pictures built into this program come first: no folder is needed next to it */
        if (!FindResourceW(NULL, MAKEINTRESOURCEW(200 + 2 * i), (LPCWSTR)RT_RCDATA) || !FindResourceW(NULL, MAKEINTRESOURCEW(201 + 2 * i), (LPCWSTR)RT_RCDATA)) continue;
        Pair *pr = &pairs[npairs++];
        memset(pr, 0, sizeof *pr);
        wcsncpy(pr->name, PREV_NAMES[i], 79);
        pr->rb = 200 + 2 * i;
        pr->ra = 201 + 2 * i;
    }
    if (npairs) return;
    join(dir, pkg, L"preview");
    join(pat, dir, L"*_be4.png");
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
    if (pstream) { pstream->lpVtbl->Release(pstream); pstream = NULL; }
    if (npairs) {
        int id = pafter ? pairs[pidx].ra : pairs[pidx].rb;
        if (id) load_resource_image(id, &pimg);
        else p_LoadImage(pafter ? pairs[pidx].after : pairs[pidx].before, &pimg);
    }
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
    char hiv[64], hnh[64];
    int hdn = 0;
    int hook_btn = hook_update_scale(d, hiv, &hdn, hnh);   /* the separate "update hook" button is shown: the main button then does not say Update as well */
    if (hook_btn && sc == hook_btn) cap = T(L"安裝／切換", L"Install / switch");
    else if (has && isc == sc && src) {
        int c = iver[0] ? ver_cmp(iver, aver) : -1;
        cap = c < 0 ? (src == 2 ? T(L"套用更新（需下載）", L"Apply update (download)") : T(L"套用更新", L"Apply update")) : c == 0 ? (hook_newer(sc, iver, d) ? T(L"套用更新（約 0.25 MB）", L"Apply update (about 0.25 MB)") : T(L"重新安裝", L"Reinstall")) : T(L"安裝", L"Install");
    } else if (sc && !src && baseurl[0]) cap = T(L"下載並安裝／切換", L"Download / switch");
    else if (sc && src == 2) cap = T(L"下載並安裝／切換", L"Download / switch");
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

/* ---- "What is this?": a plain explanation window with a diagram (drawn with GDI, arrows) and text ---- */
static void ab_text(HDC dc, int x, int y, int w, int h, const wchar_t *t, int center) {   /* logical (96 dpi) coordinates; vertically centred */
    RECT r = { S(x), S(y), S(x + w), S(y + h) }, m = r;
    UINT fl = DT_WORDBREAK | DT_NOPREFIX | (center ? DT_CENTER : 0);
    DrawTextW(dc, t, -1, &m, fl | DT_CALCRECT);
    r.top += (r.bottom - r.top - (m.bottom - m.top)) / 2;
    DrawTextW(dc, t, -1, &r, fl);
}
static void ab_box(HDC dc, int x, int y, int w, int h, COLORREF fill, const wchar_t *t, int dashed) {
    HBRUSH b = dashed ? (HBRUSH)GetStockObject(NULL_BRUSH) : CreateSolidBrush(fill);
    HPEN p = CreatePen(dashed ? PS_DASH : PS_SOLID, 1, dashed ? RGB(130, 130, 130) : RGB(70, 90, 120));
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, S(x), S(y), S(x + w), S(y + h), S(10), S(10));
    SelectObject(dc, ob);
    SelectObject(dc, op);
    if (!dashed) DeleteObject(b);
    DeleteObject(p);
    ab_text(dc, x + 4, y + 2, w - 8, h - 4, t, 1);
}
static void ab_line(HDC dc, int x1, int y1, int x2, int y2) { MoveToEx(dc, S(x1), S(y1), NULL); LineTo(dc, S(x2), S(y2)); }
static void ab_arrow(HDC dc, int x1, int y1, int x2, int y2) {   /* horizontal or vertical line with an arrow head at (x2, y2) */
    int hs = S(8), hw = S(4);
    POINT p[3];
    ab_line(dc, x1, y1, x2, y2);
    p[0].x = S(x2); p[0].y = S(y2);
    if (y1 == y2) { int sg = x2 > x1 ? -1 : 1; p[1].x = p[2].x = S(x2) + sg * hs; p[1].y = S(y2) - hw; p[2].y = S(y2) + hw; }
    else { int sg = y2 > y1 ? -1 : 1; p[1].y = p[2].y = S(y2) + sg * hs; p[1].x = S(x2) - hw; p[2].x = S(x2) + hw; }
    Polygon(dc, p, 3);
}
static void ab_paint(HDC dc) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(20, 20, 20));
    HGDIOBJ of = SelectObject(dc, hFont);
    HPEN pen = CreatePen(PS_SOLID, 2, RGB(50, 70, 110));
    HBRUSH br = CreateSolidBrush(RGB(50, 70, 110));
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, br);
    ab_text(dc, 10, 2, 580, 22, T(L"運作原理（簡圖）：遊戲要畫圖時，會先經過本工具的 winmm.dll", L"How it works: when the game draws a picture, it first goes through this tool's winmm.dll"), 0);
    ab_box(dc, 10, 30, 150, 54, RGB(230, 238, 250), T(L"遊戲\nFantasy4U.exe", L"The game\nFantasy4U.exe"), 0);
    ab_box(dc, 225, 30, 170, 54, RGB(255, 233, 190), T(L"winmm.dll（本工具）\n攔截「畫圖」這一步", L"winmm.dll (this tool)\nwatches the \"draw\" step"), 0);
    ab_box(dc, 455, 30, 135, 54, RGB(214, 240, 220), T(L"螢幕\nHD 高解析度畫面", L"Screen\nsharp HD picture"), 0);
    ab_box(dc, 225, 122, 120, 54, RGB(255, 247, 215), T(L"f4u_hd 資料夾\nAI 放大圖片", L"folder f4u_hd\nAI-upscaled pictures"), 0);
    ab_box(dc, 455, 122, 135, 54, RGB(236, 236, 236), T(L"系統原本的 winmm.dll\n聲音等功能照常", L"Windows' own winmm.dll\nsound etc. as usual"), 0);
    ab_arrow(dc, 160, 57, 225, 57);
    ab_arrow(dc, 395, 57, 455, 57);
    ab_arrow(dc, 270, 84, 270, 122);
    ab_line(dc, 370, 84, 370, 149);
    ab_arrow(dc, 370, 149, 455, 149);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);
    DeleteObject(br);
    ab_text(dc, 161, 34, 64, 20, T(L"① 要畫圖", L"1 draw"), 1);
    ab_text(dc, 396, 34, 58, 20, T(L"③ 畫出", L"3 shown"), 1);
    ab_text(dc, 278, 92, 90, 28, T(L"② 有放大圖嗎？", L"2 upscaled picture?"), 0);
    ab_text(dc, 10, 122, 200, 54, T(L"有 → 換成 AI 放大圖\n沒有 → 照原圖畫", L"yes: use the AI picture\nno: draw the original"), 0);
    ab_text(dc, 372, 118, 80, 28, T(L"其餘轉交", L"the rest is passed on"), 1);
    ab_box(dc, 10, 192, 580, 46, 0, T(L"網路、伺服器、Launcher、遊戲規則（移動／戰鬥／物品／視野）：完全不經過這裡，沒有任何改變", L"Network, servers, launcher, game rules (movement / combat / items / view range): none of this passes through here and nothing is changed"), 1);
    SelectObject(dc, of);
}
static const wchar_t *about_text(void) {
    static wchar_t b[9000];
    b[0] = 0;
#define AB(zhs, ens) wcscat(b, T(zhs, ens))
    AB(L"一、這個 AI 放大是怎麼做的\r\n"
       L"我們把遊戲裡的圖片（角色、怪物、地面、介面、特效）用 AI 放大成 1.8～3.6 倍的高解析度版本，存在遊戲資料夾裡的 f4u_hd 資料夾。遊戲每次要「畫圖」時，本工具的 winmm.dll 會先看一眼：有對應的 AI 放大圖，就換成放大圖再畫到螢幕；沒有就照原樣畫。\r\n\r\n",
       L"1. How is it made?\r\n"
       L"The pictures of the game (characters, monsters, ground, interface, effects) were upscaled by AI to 1.8 - 3.6 times and are stored in the folder f4u_hd in the game folder. Every time the game draws a picture, the winmm.dll of this tool looks first: if there is an AI-upscaled picture for it, that one is drawn on the screen; if not, the original is drawn.\r\n\r\n");
    AB(L"二、改了哪些檔案\r\n"
       L"只新增兩樣東西：\r\n"
       L"  1. winmm.dll：一個小程式（畫質程式），放在遊戲資料夾。\r\n"
       L"  2. f4u_hd 資料夾：AI 放大圖片（*.bin）和設定檔 options.txt。\r\n"
       L"遊戲執行時還會寫一個記錄資料夾 f4u_blitlog（最大 20 MB，裡面沒有帳號、角色名、聊天或伺服器位址）。\r\n"
       L"遊戲原本的檔案（F4U.bin、Fantasy4U.exe、Launcher 等）一個都不修改。如果資料夾裡本來就有 winmm.dll，會先備份成 winmm.dll.hd_backup，按「移除」就會還原。\r\n\r\n",
       L"2. Which files are changed?\r\n"
       L"Only two things are added:\r\n"
       L"  1. winmm.dll: a small program (the HD drawing program) in the game folder.\r\n"
       L"  2. The folder f4u_hd: the AI-upscaled pictures (*.bin) and the settings file options.txt.\r\n"
       L"While you play, a log folder f4u_blitlog is also written (20 MB at most; no account names, chat or server addresses in it).\r\n"
       L"The original files of the game (F4U.bin, Fantasy4U.exe, the launcher ...) are not modified at all. If the folder already had a winmm.dll, it is saved as winmm.dll.hd_backup first and restored by \"Remove\".\r\n\r\n");
    AB(L"三、對遊戲有什麼影響\r\n"
       L"  • 畫面更細緻（要用大一點的視窗才看得出來）。\r\n"
       L"  • 要多讀圖片，所以會用較多硬碟空間和記憶體；電腦較慢就選小一點的倍數。\r\n"
       L"  • 遊戲中按 End 鍵可以隨時開關 AI 放大，和原圖比較。\r\n"
       L"  • 新增 FPS 顯示：遊戲時間下方多一行「FPS 數字」。30 是 OEM 遊戲最高支援的速度，看到 30 就是滿速。\r\n\r\n",
       L"3. What does it change in the game?\r\n"
       L"  • The picture is sharper (you see it best in a large window).\r\n"
       L"  • More pictures are read, so it needs more disk space and memory; on a slower PC choose a smaller scale.\r\n"
       L"  • In the game, the End key switches the AI upscale on and off at any time, to compare with the original.\r\n"
       L"  • New: an FPS line under the in-game clock. 30 is the highest speed the OEM game supports, so 30 means full speed.\r\n\r\n");
    AB(L"四、不會受影響的功能\r\n"
       L"  • 不連線，不攔截、不改任何網路封包；啟動 C 服／P 服 Launcher 的方法不變。\r\n"
       L"  • 不改遊戲規則：移動、戰鬥、物品、商店、視野格數都和原來一樣。\r\n"
       L"  • 不加速，沒有任何外掛功能（自動打怪、穿牆等）。\r\n"
       L"  • 不修改遊戲本身的檔案；按「移除」就完全回到原狀。\r\n\r\n",
       L"4. What is not affected?\r\n"
       L"  • It does not connect anywhere and does not intercept or change any network packet; the way you start the C or P server launcher stays the same.\r\n"
       L"  • The game rules are unchanged: movement, combat, items, shops and the view range in cells are as before.\r\n"
       L"  • No speed-up and no cheat functions (auto-hunting, walking through walls ...).\r\n"
       L"  • The files of the game itself are not modified; \"Remove\" restores the original state completely.\r\n\r\n");
    AB(L"五、為什麼防毒軟體會警告？\r\n"
       L"winmm.dll 是 Windows 系統檔案的名字（聲音功能）。本工具的做法是：在遊戲資料夾放一個同名的 winmm.dll，讓遊戲先載入它，它再把其他工作交還給系統真正的 winmm.dll（見上圖）。外掛和木馬也常用同樣的方法，所以防毒軟體看到「同名的系統檔＋攔截畫圖」就容易誤報。另外安裝程式沒有數位簽章、會從網路下載並解壓大檔、還會寫進遊戲資料夾，也會被當成可疑。\r\n"
       L"解決方法：把遊戲資料夾（以及放安裝程式的資料夾）加入防毒軟體的「排除」清單，之後就可以如常使用。檔案有沒有被改過，可以用下載頁發佈說明裡的 SHA-256 核對。請只從官方下載頁取得。\r\n\r\n"
       L"六、自動更新\r\n"
       L"每次開啟安裝程式時，它會自動到官方下載頁檢查更新：安裝程式本身（有新版會自動下載、核對 SHA-256 後替換自己，再重新開啟）、圖片資料和畫質程式，並可在「最新版本新功能」按鈕看到新版的新功能。核對不符時不會替換，會保留原來的版本。沒有網路時會略過檢查，不影響使用。\r\n",
       L"5. Why does antivirus software warn?\r\n"
       L"winmm.dll is the name of a Windows system file (sound). This tool puts a file of the same name in the game folder, so the game loads it first, and it hands everything else back to the real winmm.dll of Windows (see the diagram). Cheats and trojans use the same trick, so an antivirus program that sees \"a system file name + watching the drawing\" easily gives a false alarm. The setup program is also not code-signed, downloads and unpacks big files and writes into the game folder, which looks suspicious too.\r\n"
       L"What to do: add the game folder (and the folder of the setup program) to the exclusions of your antivirus program; then it works as usual. You can check that a file is unchanged with the SHA-256 in the release notes of the download page. Please get it from the official download page only.\r\n\r\n"
       L"6. Automatic updates\r\n"
       L"Every time you open the installer it checks the official download page: the installer itself (a newer build is downloaded, checked with its SHA-256, replaces itself and restarts), the picture data and the HD program; the button \"What's new\" shows the news of the newest version. If a check does not match, nothing is replaced and the old version stays. Without a network the check is skipped and nothing else is affected.\r\n");
#undef AB
    return b;
}
static LRESULT CALLBACK about_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(w, &ps); ab_paint(dc); EndPaint(w, &ps); return 0; }
    case WM_SIZE:
        if (hAboutEdit) MoveWindow(hAboutEdit, S(10), S(250), LOWORD(lp) - S(20), HIWORD(lp) - S(250) - S(10), TRUE);
        return 0;
    case WM_DESTROY: hAboutWin = NULL; hAboutEdit = NULL; return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}
static void open_about(void) {
    if (hAboutWin) { SetForegroundWindow(hAboutWin); return; }
    static int registered = 0;
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = about_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
        wc.lpszClassName = L"F4UHDAbout";
        RegisterClassW(&wc);
        registered = 1;
    }
    RECT r = { 0, 0, S(620), S(250 + 330) };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    hAboutWin = CreateWindowExW(0, L"F4UHDAbout", T(L"這是什麼？AI 放大怎麼做、改了什麼、為什麼防毒會警告", L"What is this? How it is made, what it changes, why antivirus warns"), WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, hMain, NULL, GetModuleHandleW(NULL), NULL);
    hAboutEdit = CreateWindowExW(0, L"EDIT", about_text(), WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0, 10, 10, hAboutWin, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(hAboutEdit, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(hAboutEdit, EM_SETSEL, 0, 0);
    GetClientRect(hAboutWin, &r);
    SendMessageW(hAboutWin, WM_SIZE, 0, MAKELPARAM(r.right, r.bottom));
}

/* ---- "What's new": the text of the release (fetched at start) or, offline, the text built into this program ---- */
static HWND hNews, hNewsWin, hNewsEdit, hTuneBtn, hMoreBtn;   /* hTuneBtn: the "FPS tuning" button (the window is below) */
static LRESULT CALLBACK news_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_SIZE:
        if (hNewsEdit) MoveWindow(hNewsEdit, S(8), S(8), LOWORD(lp) - S(16), HIWORD(lp) - S(16), TRUE);
        return 0;
    case WM_DESTROY: hNewsWin = NULL; hNewsEdit = NULL; return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}
static void news_add_utf8(wchar_t *dst, int cap, const char *u) {   /* UTF-8 with LF or CRLF lines -> UTF-16 with CRLF, appended */
    static wchar_t tmp[9100];
    int n = MultiByteToWideChar(CP_UTF8, 0, u, -1, tmp, 9100);
    if (n <= 0) return;
    int len = (int)wcslen(dst);
    for (int i = 0; tmp[i] && len < cap - 3; i++) {
        if (tmp[i] == L'\r') continue;
        if (tmp[i] == L'\n') dst[len++] = L'\r';
        dst[len++] = tmp[i];
    }
    dst[len] = 0;
}
static const wchar_t *news_text(void) {
    static wchar_t b[12000];
    wchar_t line[300];
    b[0] = 0;
    swprintf(line, 300, T(L"你的安裝程式：第 %d 版。", L"Your installer: build %d."), INSTALLER_BUILD);
    wcscat(b, line);
    if (latest_build > INSTALLER_BUILD) {
        swprintf(line, 300, T(L"網路上有第 %d 版（下次開啟會自動更新）。", L" A newer build %d is online (it updates itself the next time you start it)."), latest_build);
        wcscat(b, line);
    }
    wcscat(b, L"\r\n");
    for (int i = 0; i < 3; i++) {
        if (!av_ver[i][0]) continue;
        wchar_t w1[80], w2[80];
        wide_of(av_ver[i], w1, 80);
        wide_of(av_hook[i][0] ? av_hook[i] : av_ver[i], w2, 80);
        swprintf(line, 300, T(L"x%d：最新資料 %ls，最新畫質程式 %ls\r\n", L"x%d: newest data %ls, newest HD program %ls\r\n"), SCALES[i], w1, w2);
        wcscat(b, line);
    }
    wcscat(b, L"\r\n");
    const char *online = zh ? wn_zh : wn_en;
    if (online[0]) { news_add_utf8(b, 12000, online); return b; }
    wcscat(b, T(L"這一版的新功能\r\n"
                L"  • 安裝程式啟動時會自動檢查更新：安裝程式本身（有新版會自動替換）、圖片資料、畫質程式，並在這裡顯示最新版本的新功能。\r\n"
                L"  • 遊戲時間下方多一行 FPS（常駐）。30 為 OEM 遊戲最高支援的速度，看到 30 就是滿速。\r\n"
                L"  • 按 End 時，介面文字和聊天欄圖示也會一起切換。\r\n"
                L"  • 修正下雨、下雪時，畫面一塊一塊短暫變回原圖的問題。\r\n"
                L"  • 新增「這是什麼？」說明視窗和圖解、內置前後對照圖、多螢幕偵測（請把視窗移到你玩遊戲的螢幕）。\r\n"
                L"  • 畫質程式獨立成小檔案，以後套用更新只需下載約 0.25 MB。\r\n",
                L"What is new in this version\r\n"
                L"  • The installer checks for updates when it starts: itself (a newer version replaces it automatically), the picture data and the HD program, and shows the news of the newest version here.\r\n"
                L"  • An FPS line under the in-game clock (always on). 30 is the highest speed the OEM game supports, so 30 means full speed.\r\n"
                L"  • The End key also switches the interface texts and the chat-bar icons.\r\n"
                L"  • Fixed: in rain and snow, parts of the screen showed the original picture for a moment.\r\n"
                L"  • New \"What is this?\" window with a diagram, built-in before / after pictures, multi-monitor detection (move the window to the monitor you play on).\r\n"
                L"  • The HD program is a small separate file; applying its update downloads only about 0.25 MB.\r\n"));
    return b;
}
static void open_news(void) {
    if (hNewsWin) { SetForegroundWindow(hNewsWin); return; }
    static int registered = 0;
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = news_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
        wc.lpszClassName = L"F4UHDNews";
        RegisterClassW(&wc);
        registered = 1;
    }
    RECT r = { 0, 0, S(620), S(420) };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    hNewsWin = CreateWindowExW(0, L"F4UHDNews", T(L"最新版本的新功能", L"What is new in the latest version"), WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, hMain, NULL, GetModuleHandleW(NULL), NULL);
    hNewsEdit = CreateWindowExW(0, L"EDIT", news_text(), WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0, 10, 10, hNewsWin, NULL, GetModuleHandleW(NULL), NULL);
    SendMessageW(hNewsEdit, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(hNewsEdit, EM_SETSEL, 0, 0);
    GetClientRect(hNewsWin, &r);
    SendMessageW(hNewsWin, WM_SIZE, 0, MAKELPARAM(r.right, r.bottom));
}

/* ---- the "FPS tuning" window (plan 2.6, user request 2026-12-02): the drawing thread number, all_cores, and the analysis of the player's own logs (hd_summary.h) ---- */
#include "hd_summary.h"
enum { ID_T_APPLY = 301, ID_T_ANALYSE, ID_T_Q0, ID_T_Q1, ID_T_Q2, ID_T_Q3, ID_T_CLOSE, ID_T_ALL };
static HWND hTune, hTuneState, hTuneThreads, hTuneCur, hTuneAll, hTuneWarn, hTuneOut, hTuneQ[4];
static int tune_done, tune_logical, tune_sc, tune_quick[4];
static HdSum tune_sums[40];

static void tune_options_path(wchar_t *out) {
    wchar_t d[MAX_PATH];
    cleaned_path(d);
    join(out, d, L"f4u_hd\\options.txt");
}

static const wchar_t *tune_opt_probe(void) {
    static wchar_t p[MAX_PATH];
    tune_options_path(p);
    return p;
}

static void tune_say(const wchar_t *text) { SetWindowTextW(hTuneOut, text); }

/* The red warning under the all_cores check box: shown while it is unticked (user request 2026-12-02). */
static void tune_update_warn(void) {
    ShowWindow(hTuneWarn, SendMessageW(hTuneAll, BM_GETCHECK, 0, 0) == BST_CHECKED ? SW_HIDE : SW_SHOW);
}

/* What options.txt holds now, and the controls set to it (the scale's starting number when threads is missing or 0). */
/* The line under the threads box: the thread number options.txt holds right now (user request 2026-12-02). */
static void tune_update_cur(void) {
    wchar_t p[MAX_PATH], t[200];
    int th = -1;
    tune_options_path(p);
    char *txt = hdo_read(p, NULL);
    if (txt) { hdo_get(txt, "threads", &th); free(txt); }
    if (!file_exists(p)) swprintf(t, 200, T(L"目前還沒有設定檔（options.txt）。", L"There is no settings file (options.txt) yet."));
    else if (th < 0) swprintf(t, 200, T(L"目前設定檔沒有 threads 這一行（外掛自動決定執行緒數）。", L"The settings file has no threads line (the HD program decides the number)."));
    else if (th == 0) swprintf(t, 200, T(L"目前設定檔的執行緒數是 0（外掛自動決定）。", L"The thread number in the settings file is 0 (the HD program decides)."));
    else swprintf(t, 200, T(L"目前設定檔的執行緒數是 %d。", L"The thread number in the settings file is %d."), th);
    SetWindowTextW(hTuneCur, t);
}

static void tune_show_state(void) {
    wchar_t p[MAX_PATH], t[300], num[16];
    int th = -1, ac = -1;
    tune_options_path(p);
    char *txt = hdo_read(p, NULL);
    if (txt) { hdo_get(txt, "threads", &th); hdo_get(txt, "all_cores", &ac); free(txt); }
    if (!file_exists(p)) swprintf(t, 300, T(L"options.txt：還沒有（請先安裝 AI HD，或這個資料夾不是遊戲資料夾）。這台電腦有 %d 個邏輯處理器。", L"options.txt: not there yet (install AI HD first, or this is not the game folder). This PC has %d logical processors."), tune_logical);
    else swprintf(t, 300, T(L"這台電腦有 %d 個邏輯處理器。", L"This PC has %d logical processors."), tune_logical);
    SetWindowTextW(hTuneState, t);
    /* the box shows the number now in the file (the scale's starting number when there is none); the player types a new one */
    swprintf(num, 16, L"%d", th > 0 ? th : hdo_default_threads(tune_sc, tune_logical));
    SetWindowTextW(hTuneThreads, num);
    tune_update_cur();
    SendMessageW(hTuneAll, BM_SETCHECK, ac == 0 ? BST_UNCHECKED : BST_CHECKED, 0);
    tune_update_warn();
}

static void tune_apply(void) {
    wchar_t p[MAX_PATH], buf[32], dir[MAX_PATH], msg[500];
    GetWindowTextW(hTuneThreads, buf, 32);
    int n = _wtoi(buf), lim = hds_limit(tune_logical), clamped = 0;
    if (n < 1) { n = hds_start(tune_logical); clamped = 1; }
    if (n > lim) { n = lim; clamped = 1; }
    cleaned_path(dir);
    join(p, dir, L"f4u_hd");
    if (!file_exists(p)) { tune_say(T(L"這個資料夾還沒有安裝 AI HD（沒有 f4u_hd 資料夾），先按主視窗的「安裝」。", L"AI HD is not installed in this folder (no f4u_hd folder). Press Install in the main window first.")); return; }
    tune_options_path(p);
    int ac = SendMessageW(hTuneAll, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (!hdo_set(p, "threads", n) || !hdo_set(p, "all_cores", ac)) { tune_say(T(L"寫不進 options.txt（檔案被鎖住或沒有寫入權限）。", L"Could not write options.txt (locked, or no permission).")); return; }
    swprintf(buf, 32, L"%d", n);
    SetWindowTextW(hTuneThreads, buf);
    swprintf(msg, 500, T(L"已寫入 options.txt：threads=%d、all_cores=%d。%ls重新啟動遊戲後才會生效；這次玩完請留著 f4u_blitlog\\summary.txt，換下一個數字再玩一次，然後按「分析我的記錄」。", L"Written to options.txt: threads=%d, all_cores=%d.%ls The game must be restarted for it to apply; keep f4u_blitlog\\summary.txt after this run, play again with the next number, then press \"Analyse my logs\"."), n, ac,
             clamped ? T(L"（數字超出範圍，已改成這台電腦的上限／起始值。）", L" (The number was out of range and was set to this PC's limit / start.)") : L"");
    tune_say(msg);
    tune_update_cur();
    logline(T(L"FPS優化：options.txt 寫入 threads=%d、all_cores=%d。", L"FPS tuning: options.txt written with threads=%d, all_cores=%d."), n, ac);
}

static void tune_analyse(void) {
    static wchar_t out[9000];
    wchar_t dir[MAX_PATH];
    cleaned_path(dir);
    int n = hds_collect(dir, tune_sums, 40);
    wchar_t head[900];
    swprintf(head, 900, T(L"這台電腦：%d 個邏輯處理器；起始執行緒數 %d（每個倍數都一樣）；最多 %d。\r\n找到 %d 份可分析的記錄（f4u_blitlog 資料夾，換倍數時舊記錄會自動改名保存）。\r\n\r\n", L"This PC: %d logical processors; starting threads %d (the same for every scale); at most %d.\r\nFound %d log(s) to analyse (folder f4u_blitlog; an old log is renamed and kept when the scale is switched).\r\n\r\n"),
             tune_logical, hds_start(tune_logical), hds_limit(tune_logical), n);
    wcscpy(out, head);
    {   /* what options.txt says now: the number the player has set (and may not have played yet) */
        wchar_t op[MAX_PATH];
        int cfg = 0;
        tune_options_path(op);
        char *ot = hdo_read(op, NULL);
        if (ot) { hdo_get(ot, "threads", &cfg); free(ot); }
        else wcscat(out, T(L"這個資料夾還沒有 options.txt（裝好 AI HD 才會有）。\r\n", L"This folder has no options.txt yet (it appears when AI HD is installed).\r\n"));
        hds_advise_cfg(tune_sums, n, tune_logical, cfg, zh, out + wcslen(out), (int)(9000 - wcslen(out)));
    }
    tune_say(out);
}

static LRESULT CALLBACK tune_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_T_APPLY: tune_apply(); return 0;
        case ID_T_ALL: tune_update_warn(); return 0;
        case ID_T_ANALYSE: tune_analyse(); return 0;
        case ID_T_Q0: case ID_T_Q1: case ID_T_Q2: case ID_T_Q3: {
            wchar_t b[16];
            swprintf(b, 16, L"%d", tune_quick[LOWORD(wp) - ID_T_Q0]);
            SetWindowTextW(hTuneThreads, b);
            return 0;
        }
        case ID_T_CLOSE: case IDCANCEL: tune_done = 1; return 0;
        }
        break;
    case WM_CLOSE: tune_done = 1; return 0;
    case WM_CTLCOLORSTATIC:   /* the warning is red */
        if ((HWND)lp == hTuneWarn) {
            SetTextColor((HDC)wp, RGB(200, 0, 0));
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static HWND tune_child(const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), hTune, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)hFont, TRUE);
    return c;
}

/* ---- the flow chart of the FPS tuning (user request 2026-12-02): choose the scale > 2 or more logs with different thread numbers? (no: play again with another number) > analyse > suggestion > Apply.
   Drawn with GDI in a child window of the tuning window, in 320 x 420 logical pixels scaled by S(); Traditional Chinese or English as the installer's language. ---- */
#define CH_W 320
#define CH_H 420

static void chart_box(HDC dc, int x, int y, int w, int h, COLORREF fill, COLORREF line, COLORREF text, const wchar_t *title, const wchar_t *l1, const wchar_t *l2) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, S(x), S(y), S(x + w), S(y + h), S(10), S(10));
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
    const wchar_t *lines[3] = { title, l1, l2 };
    int n = 1 + (l1 != NULL) + (l2 != NULL), lh = 16, top = y + (h - (n * lh)) / 2;
    SetBkMode(dc, TRANSPARENT);
    for (int i = 0; i < n; i++) {
        RECT r = { S(x + 4), S(top + i * lh), S(x + w - 4), S(top + (i + 1) * lh) };
        SelectObject(dc, i == 0 ? hBold : hFont);
        SetTextColor(dc, i == 0 ? text : line);
        DrawTextW(dc, lines[i], -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}

/* a line from (x1,y1) to (x2,y2) with an arrow head at the end; horizontal or vertical segments only */
static void chart_arrow(HDC dc, int x1, int y1, int x2, int y2) {
    HPEN p = CreatePen(PS_SOLID, 1, RGB(95, 94, 90));
    HBRUSH b = CreateSolidBrush(RGB(95, 94, 90));
    HGDIOBJ op = SelectObject(dc, p), ob = SelectObject(dc, b);
    MoveToEx(dc, S(x1), S(y1), NULL);
    LineTo(dc, S(x2), S(y2));
    int dx = x2 > x1 ? 1 : x2 < x1 ? -1 : 0, dy = y2 > y1 ? 1 : y2 < y1 ? -1 : 0;
    POINT t[3];
    t[0].x = S(x2); t[0].y = S(y2);
    t[1].x = S(x2 - 7 * dx - 3 * dy); t[1].y = S(y2 - 7 * dy - 3 * dx);
    t[2].x = S(x2 - 7 * dx + 3 * dy); t[2].y = S(y2 - 7 * dy + 3 * dx);
    Polygon(dc, t, 3);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(p);
    DeleteObject(b);
}

static void chart_line(HDC dc, int x1, int y1, int x2, int y2) {
    HPEN p = CreatePen(PS_SOLID, 1, RGB(95, 94, 90));
    HGDIOBJ op = SelectObject(dc, p);
    MoveToEx(dc, S(x1), S(y1), NULL);
    LineTo(dc, S(x2), S(y2));
    SelectObject(dc, op);
    DeleteObject(p);
}

static void chart_text(HDC dc, int x, int y, int w, const wchar_t *s, UINT align) {
    RECT r = { S(x), S(y), S(x + w), S(y + 16) };
    SelectObject(dc, hFont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(68, 68, 65));
    DrawTextW(dc, s, -1, &r, align | DT_SINGLELINE | DT_NOPREFIX);
}

static void chart_paint(HDC dc) {
    const COLORREF teal_f = RGB(225, 245, 238), teal_l = RGB(15, 110, 86), teal_t = RGB(8, 80, 65);
    const COLORREF pur_f = RGB(238, 237, 254), pur_l = RGB(83, 74, 183), pur_t = RGB(60, 52, 137);
    const COLORREF gry_f = RGB(241, 239, 232), gry_l = RGB(95, 94, 90), gry_t = RGB(68, 68, 65);
    /* the main column x 6..166, the side box x 184..316 */
    chart_box(dc, 4, 8, 166, 44, teal_f, teal_l, teal_t, T(L"選擇目前倍數", L"Pick the scale in use"), T(L"x18 / x24 / x36", L"x18 / x24 / x36"), NULL);
    chart_arrow(dc, 87, 52, 87, 90);
    chart_box(dc, 4, 92, 166, 64, pur_f, pur_l, pur_t, T(L"有 2 個以上不同", L"2 or more logs with"), T(L"執行緒數的記錄？", L"different thread numbers?"), T(L"（同一個倍數）", L"(same scale)"));
    chart_arrow(dc, 170, 124, 190, 124);
    chart_text(dc, 165, 106, 30, T(L"否", L"No"), DT_CENTER);
    chart_box(dc, 190, 98, 128, 52, gry_f, gry_l, gry_t, T(L"改用別的執行緒數", L"Play again with"), T(L"重啟遊戲再玩一次", L"a different number"), T(L"約 3 分鐘", L"restart, about 3 min"));
    chart_line(dc, 254, 98, 254, 74);
    chart_arrow(dc, 254, 74, 93, 74);
    chart_text(dc, 100, 56, 154, T(L"玩完回來再確認", L"after playing, check again"), DT_CENTER);
    chart_arrow(dc, 87, 156, 87, 196);
    chart_text(dc, 93, 166, 40, T(L"是", L"Yes"), DT_LEFT);
    chart_box(dc, 4, 198, 166, 44, teal_f, teal_l, teal_t, T(L"進行分析", L"Analyse"), T(L"按「分析我的記錄」", L"Analyse my logs"), NULL);
    chart_arrow(dc, 87, 242, 87, 274);
    chart_box(dc, 4, 276, 166, 44, teal_f, teal_l, teal_t, T(L"建議", L"Suggestion"), T(L"最小且在最快 5% 內的數字", L"smallest within 5% of best"), NULL);
    chart_arrow(dc, 87, 320, 87, 352);
    chart_box(dc, 4, 354, 166, 58, teal_f, teal_l, teal_t, T(L"按「套用」", L"Press Apply"), T(L"寫入 options.txt", L"writes options.txt"), T(L"重新啟動遊戲才生效", L"applies after a restart"));
    chart_text(dc, 190, 168, 128, T(L"灰色：在遊戲裡玩", L"grey: in the game"), DT_LEFT);
    chart_text(dc, 190, 188, 128, T(L"綠色：在這個視窗做", L"green: in this window"), DT_LEFT);
    chart_text(dc, 190, 208, 128, T(L"紫色：分析自動判斷", L"purple: auto check"), DT_LEFT);
}

static LRESULT CALLBACK chart_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        chart_paint(dc);
        EndPaint(w, &ps);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static void open_tuning(void) {
    wchar_t d[MAX_PATH];
    char cver[64];
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    tune_logical = (int)si.dwNumberOfProcessors;
    cleaned_path(d);
    tune_sc = 0;
    marker_info(d, &tune_sc, cver);
    if (!tune_sc) tune_sc = chosen();
    static int registered = 0;
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = tune_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"F4UHDTune";
        RegisterClassW(&wc);
        wc.lpfnWndProc = chart_proc;
        wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
        wc.lpszClassName = L"F4UHDTuneChart";
        RegisterClassW(&wc);
        registered = 1;
    }
    const int lw = 580, cw = lw + 16 + CH_W + 16, ch = 680;   /* lw: the left part (text, controls, output); the flow chart is on the right */
    RECT r = { 0, 0, S(cw), S(ch) };
    AdjustWindowRect(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE);
    RECT mr;
    GetWindowRect(hMain, &mr);
    int x = mr.left + ((mr.right - mr.left) - (r.right - r.left)) / 2, y = mr.top + 30;
    {   /* inside the work area (a small screen) */
        RECT wa;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        int ww = r.right - r.left, wh = r.bottom - r.top;
        if (x + ww > wa.right) x = wa.right - ww;
        if (y + wh > wa.bottom) y = wa.bottom - wh;
        if (x < wa.left) x = wa.left;
        if (y < wa.top) y = wa.top;
    }
    hTune = CreateWindowExW(WS_EX_DLGMODALFRAME, L"F4UHDTune", T(L"FPS優化", L"FPS tuning"), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, x, y, r.right - r.left, r.bottom - r.top, hMain, NULL, GetModuleHandleW(NULL), NULL);
    wchar_t info[3200];
    swprintf(info, 3200, T(L"怎麼調整繪圖執行緒數（讓 AI HD 畫面更順）：\r\n"
                           L"1. 先從 8 開始試。安裝程式替每個倍數預設的起始數都是 8；邏輯處理器少於 8 個的電腦，就用它自己的處理器數量。\r\n"
                           L"2. 玩一段：去一些多怪物的地方，不停放技能或魔法（約 3 分鐘，同一個地方）。不順的話再往上調一步：8 → 10 → 12，最多 16（超過 16 沒有幫助，只會多花時間）。\r\n"
                           L"3. 每個倍數都要用不同的執行緒數各玩一次，各留一份記錄（f4u_blitlog\\summary.txt；換倍數時舊記錄會自動改名保存），再按「分析我的記錄」，才看得出哪個數字最好。\r\n"
                           L"4. 改完數字要重新啟動遊戲才會生效。遊戲本身的上限約 30 FPS，到 30 就不會更快。\r\n"
                           L"5. 勾選「讓遊戲使用處理器上自定義的執行緒」（all_cores），才會解除啟動器把遊戲限制在單一處理器上的限制，你設的執行緒數才有作用；建議保持勾選。",
                           L"How to tune the drawing threads (for a smoother AI HD picture):\r\n"
                           L"1. Start from 8. The installer sets 8 as the starting number for every scale; a PC with fewer than 8 logical processors uses its own number of processors.\r\n"
                           L"2. Play for a while: go where there are many monsters and keep casting skills or magic (about 3 minutes, in the same place). If it is not smooth, go up one step: 8 -> 10 -> 12, at most 16 (more than 16 does not help, it only costs time).\r\n"
                           L"3. For each scale, play once with each different thread number and keep each log (f4u_blitlog\\summary.txt; the old log is renamed and kept when you switch scale), then press \"Analyse my logs\": only then can the best number be seen.\r\n"
                           L"4. Restart the game after changing the number. The game itself is limited to about 30 FPS; at 30 it cannot get faster.\r\n"
                           L"5. Tick \"Use the custom thread number\" (all_cores): it lifts the launcher's limit that keeps the game on a single processor, so the thread number you set can take effect (keep it ticked)."));
    tune_child(L"STATIC", info, 0, 16, 10, lw - 32, 256, 0);
    hTuneState = tune_child(L"STATIC", L"", 0, 16, 272, lw - 32, 20, 0);
    tune_child(L"STATIC", T(L"執行緒數：", L"Threads:"), 0, 16, 300, 80, 22, 0);
    hTuneThreads = tune_child(L"EDIT", L"", WS_BORDER | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, 96, 296, 56, 26, 0);
    hTuneCur = tune_child(L"STATIC", L"", 0, 16, 326, lw - 32, 20, 0);
    int lim = hds_limit(tune_logical);
    tune_quick[0] = hds_start(tune_logical); tune_quick[1] = 10; tune_quick[2] = 12; tune_quick[3] = 16;   /* the preset buttons: 8, 10, 12, 16 (only here, not in the installer) */
    for (int i = 0; i < 4; i++) {
        wchar_t b[16];
        swprintf(b, 16, L"%d", tune_quick[i]);
        hTuneQ[i] = tune_child(L"BUTTON", b, BS_PUSHBUTTON | WS_TABSTOP, 162 + 46 * i, 296, 42, 26, ID_T_Q0 + i);
        if (tune_quick[i] > lim || (i > 0 && tune_logical < 8)) ShowWindow(hTuneQ[i], SW_HIDE);
    }
    hTuneAll = tune_child(L"BUTTON", T(L"讓遊戲使用處理器上自定義的執行緒（all_cores）", L"Use the custom thread number (all_cores)"), BS_AUTOCHECKBOX | WS_TABSTOP, 16, 350, lw - 32, 26, ID_T_ALL);
    hTuneWarn = tune_child(L"STATIC", T(L"停用此勾選後，只使用單一執行緒，遊戲 FPS 明顯下降。建議啟用。", L"If this is unticked, only a single thread is used and the game's FPS drops noticeably. Keeping it ticked is recommended."), 0, 36, 378, lw - 56, 34, 0);
    tune_child(L"BUTTON", T(L"套用（寫入 options.txt）", L"Apply (write options.txt)"), BS_DEFPUSHBUTTON | WS_TABSTOP, 16, 416, 200, 34, ID_T_APPLY);
    tune_child(L"BUTTON", T(L"分析我的記錄", L"Analyse my logs"), BS_PUSHBUTTON | WS_TABSTOP, 224, 416, 180, 34, ID_T_ANALYSE);
    tune_child(L"BUTTON", T(L"關閉", L"Close"), BS_PUSHBUTTON | WS_TABSTOP, 468, 416, 96, 34, ID_T_CLOSE);
    hTuneOut = tune_child(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 16, 462, lw - 32, ch - 462 - 16, 0);
    CreateWindowExW(WS_EX_CLIENTEDGE, L"F4UHDTuneChart", L"", WS_CHILD | WS_VISIBLE, S(lw + 16), S(10), S(CH_W + 4), S(CH_H + 4), hTune, NULL, GetModuleHandleW(NULL), NULL);
    tune_show_state();
    if (open_tune == 2) tune_analyse();   /* /tuning:analyse (test shots) */
    else if (!file_exists(tune_opt_probe())) tune_say(T(L"這個資料夾還沒有 options.txt，表示你還沒有在 HD 狀況下玩過。請先按主視窗的「安裝」裝好 AI HD，用它進遊戲玩一段，去一些多怪物的地方，不停放技能或魔法（約 3 分鐘，同一個地方），結束遊戲後回到這裡，按「分析我的記錄」。", L"This folder has no options.txt, which means you have not played with HD yet. Install AI HD with the main window's Install button, play the game with it for a while, go where there are many monsters and keep casting skills or magic (about 3 minutes, in the same place), quit the game, then come back here and press \"Analyse my logs\"."));
    else tune_say(T(L"選好數字按「套用」；玩完一次後按「分析我的記錄」。這個視窗只改 options.txt 裡的 threads 和 all_cores 兩行，其他設定不動。", L"Pick a number and press Apply; after a play press \"Analyse my logs\". This window changes only the threads and all_cores lines of options.txt; the other settings stay."));
    tune_done = 0;
    EnableWindow(hMain, FALSE);
    MSG msg;
    while (!tune_done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hTune, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(hMain, TRUE);
    DestroyWindow(hTune);
    hTune = NULL;
    SetForegroundWindow(hMain);
}

/* ---- the "Other tweaks" window (user requests 2026-12-03): (1) the thickness of the in-game map lines (HOME key): 1 / 1.2 / 1.5 = map_line_width 100 / 120 / 150 (the hook draws solid lines, 120 by default);
   (2) the system cursor on / off (options.txt system_cursor, on by default); (3) the OEM cursor trail on / off (options.txt pointer_trail, off by default). Every click writes options.txt at once; the player
   restarts the game. ---- */
enum { ID_M_B0 = 401, ID_M_B1, ID_M_B2, ID_M_SC, ID_M_TR, ID_M_LS, ID_M_SL, ID_M_CLOSE };
static HWND hMore, hMoreCur, hMoreOut, hMoreB[3], hMoreScCur, hMoreScBtn, hMoreTrCur, hMoreTrBtn, hMoreLsCur, hMoreLsBtn, hMoreT[4], hMoreSl, hMoreSlVal, hMoreSlLbl, hMoreWarn;
static int more_done, more_content_px, more_scroll_pos, more_wa_limit;   /* more_wa_limit: test aid /morewa:N, pretends the work area is N pixels high */
static const int more_val[3] = { 100, 120, 150 };

static void more_options_path(wchar_t *out) { tune_options_path(out); }

/* the width in options.txt now: -1 = map_line_solid=0 (the old soft redraw), else the number (120 when the line is missing: the hook's default) */
static int more_current(void) {
    wchar_t p[MAX_PATH];
    int solid = 1, w = 120;
    more_options_path(p);
    char *t = hdo_read(p, NULL);
    if (t) {
        hdo_get(t, "map_line_solid", &solid);
        hdo_get(t, "map_line_width", &w);
        free(t);
    }
    return solid == 0 ? -1 : w;
}

/* an on / off line of options.txt: the value when the line is there (0 or 1), else def */
static int more_flag(const char *key, int def) {
    wchar_t p[MAX_PATH];
    int v = def;
    more_options_path(p);
    char *t = hdo_read(p, NULL);
    if (t) {
        int x;
        if (hdo_get(t, key, &x)) v = x != 0;
        free(t);
    }
    return v;
}

static void more_fmt(int w, wchar_t *out, int n) {   /* 100 -> 1.0, 120 -> 1.2, 135 -> 1.35 */
    if (w % 10 == 0) swprintf(out, n, L"%d.%d", w / 100, (w % 100) / 10);
    else swprintf(out, n, L"%d.%02d", w / 100, w % 100);
}

/* a button as wide as its text (plus a margin); x is its new left edge in pixels, the top and the height stay (the window may be scrolled); returns the right edge */
static int more_fit(HWND b, int x) {
    wchar_t t[160];
    SIZE sz;
    RECT r;
    GetWindowTextW(b, t, 160);
    HDC dc = GetDC(b);
    HGDIOBJ old = SelectObject(dc, hFont);
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
    SelectObject(dc, old);
    ReleaseDC(b, dc);
    GetWindowRect(b, &r);
    POINT pt = { r.left, r.top };
    ScreenToClient(hMore, &pt);
    int w = sz.cx + S(36);
    SetWindowPos(b, NULL, x, pt.y, w, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    return x + w;
}

/* the value text next to the slider and the red warning above 1.5 */
static void more_sl_update(int pos) {
    wchar_t f[16];
    more_fmt(pos * 10, f, 16);
    SetWindowTextW(hMoreSlVal, f);
    SetWindowTextW(hMoreWarn, pos > 15 ? T(L"粗度超過 1.5：線條愈粗，繪製時需要用更多運算資源，可能讓遊戲變慢。", L"Thickness above 1.5: the thicker the lines, the more computing power is needed to draw them, which may slow the game down.") : L"");
}

static void more_show(void) {
    wchar_t t[300], f[16];
    int cur = more_current();
    if (cur < 0) swprintf(t, 300, T(L"目前設定：地圖線關閉實線（options.txt 有 map_line_solid=0，用舊的柔和重繪）。按下面任一個鈕就改回實線。", L"Current setting: solid map lines are off (options.txt has map_line_solid=0, the old soft redraw). Press any button below to switch solid lines back on."));
    else { more_fmt(cur, f, 16); swprintf(t, 300, T(L"目前設定：實線粗度 %ls（map_line_width=%d）。", L"Current setting: solid line thickness %ls (map_line_width=%d)."), f, cur); }
    SetWindowTextW(hMoreCur, t);
    for (int i = 0; i < 3; i++) {
        wchar_t b[48];
        more_fmt(more_val[i], f, 16);
        swprintf(b, 48, L"%ls%ls%ls", cur == more_val[i] ? L"\x25cf " : L"", f, i == 0 ? T(L"（OEM 原樣）", L" (OEM)") : L"");
        SetWindowTextW(hMoreB[i], b);
    }
    {
        int x = S(16);
        for (int i = 0; i < 3; i++) x = more_fit(hMoreB[i], x) + S(10);
        int pos = cur < 0 ? 12 : (cur + 5) / 10;
        if (pos < 10) pos = 10;
        if (pos > 30) pos = 30;
        SendMessageW(hMoreSl, TBM_SETPOS, TRUE, pos);
        more_sl_update(pos);
    }
    int sc = more_flag("system_cursor", 1), tr = more_flag("pointer_trail", 0);
    SetWindowTextW(hMoreScCur, sc ? T(L"目前設定：開啟（預設）", L"Current setting: on (default)") : T(L"目前設定：關閉", L"Current setting: off"));
    SetWindowTextW(hMoreScBtn, sc ? T(L"改為關閉系統游標", L"Switch the system cursor off") : T(L"改為開啟系統游標", L"Switch the system cursor on"));
    SetWindowTextW(hMoreTrCur, tr ? T(L"目前設定：開啟", L"Current setting: on") : T(L"目前設定：關閉（預設）", L"Current setting: off (default)"));
    SetWindowTextW(hMoreTrBtn, tr ? T(L"改為關閉游標殘影", L"Switch the cursor trail off") : T(L"改為開啟游標殘影", L"Switch the cursor trail on"));
    int ls = more_flag("light_smooth", 1);
    SetWindowTextW(hMoreLsCur, ls ? T(L"目前設定：開啟（預設）", L"Current setting: on (default)") : T(L"目前設定：關閉", L"Current setting: off"));
    SetWindowTextW(hMoreLsBtn, ls ? T(L"改為關閉地面光照平滑", L"Switch ground light smoothing off") : T(L"改為開啟地面光照平滑", L"Switch ground light smoothing on"));
    more_fit(hMoreScBtn, S(16));
    more_fit(hMoreTrBtn, S(16));
    more_fit(hMoreLsBtn, S(16));
}

/* writes one line of options.txt; false (with the message shown) when AI HD is not installed here or the file is locked */
static int more_write(const char *key, int value, const char *key2, int value2) {
    wchar_t p[MAX_PATH], dir[MAX_PATH];
    cleaned_path(dir);
    join(p, dir, L"f4u_hd");
    if (!file_exists(p)) { SetWindowTextW(hMoreOut, T(L"這個資料夾還沒有安裝 AI HD（沒有 f4u_hd 資料夾），先按主視窗的「安裝」。", L"AI HD is not installed in this folder (no f4u_hd folder). Press Install in the main window first.")); return 0; }
    more_options_path(p);
    if (!hdo_set(p, key, value) || (key2 && !hdo_set(p, key2, value2))) { SetWindowTextW(hMoreOut, T(L"寫不進 options.txt（檔案被鎖住或沒有寫入權限）。", L"Could not write options.txt (locked, or no permission).")); return 0; }
    return 1;
}

static void more_pick(int i) {
    wchar_t msg[400];
    if (!more_write("map_line_solid", 1, "map_line_width", more_val[i])) return;
    swprintf(msg, 400, T(L"地圖線粗度：已寫入 options.txt：map_line_solid=1、map_line_width=%d。重新啟動遊戲後才會生效。", L"Map line thickness: written to options.txt: map_line_solid=1, map_line_width=%d. The game must be restarted for it to apply."), more_val[i]);
    SetWindowTextW(hMoreOut, msg);
    more_show();
    logline(T(L"地圖線粗度：options.txt 寫入 map_line_solid=1、map_line_width=%d。", L"Map line thickness: options.txt written with map_line_solid=1, map_line_width=%d."), more_val[i]);
}

static void more_apply_width(int w) {
    wchar_t msg[400];
    if (!more_write("map_line_solid", 1, "map_line_width", w)) { more_show(); return; }
    swprintf(msg, 400, T(L"地圖線粗度：已寫入 options.txt：map_line_solid=1、map_line_width=%d。重新啟動遊戲後才會生效。", L"Map line thickness: written to options.txt: map_line_solid=1, map_line_width=%d. The game must be restarted for it to apply."), w);
    SetWindowTextW(hMoreOut, msg);
    more_show();
    logline(T(L"地圖線粗度：options.txt 寫入 map_line_solid=1、map_line_width=%d。", L"Map line thickness: options.txt written with map_line_solid=1, map_line_width=%d."), w);
}

static void more_toggle(const char *key, int def, const wchar_t *what) {
    wchar_t msg[400];
    int nv = !more_flag(key, def);
    if (!more_write(key, nv, NULL, 0)) return;
    swprintf(msg, 400, T(L"%ls：已寫入 options.txt：%hs=%d（%ls）。重新啟動遊戲後才會生效。", L"%ls: written to options.txt: %hs=%d (%ls). The game must be restarted for it to apply."), what, key, nv, nv ? T(L"開啟", L"on") : T(L"關閉", L"off"));
    SetWindowTextW(hMoreOut, msg);
    more_show();
    logline(T(L"%ls：options.txt 寫入 %hs=%d。", L"%ls: options.txt written with %hs=%d."), what, key, nv);
}

static void more_scrollto(int np) {   /* the window scrolls when the screen is too small for the whole content */
    RECT cr;
    GetClientRect(hMore, &cr);
    int maxp = more_content_px - cr.bottom;
    if (maxp < 0) maxp = 0;
    if (np < 0) np = 0;
    if (np > maxp) np = maxp;
    if (np == more_scroll_pos) return;
    ScrollWindowEx(hMore, 0, more_scroll_pos - np, NULL, NULL, NULL, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    more_scroll_pos = np;
    SCROLLINFO si;
    memset(&si, 0, sizeof si);
    si.cbSize = sizeof si; si.fMask = SIF_POS; si.nPos = np;
    SetScrollInfo(hMore, SB_VERT, &si, TRUE);
}

static LRESULT CALLBACK more_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_VSCROLL: {
        RECT cr;
        GetClientRect(w, &cr);
        int np = more_scroll_pos, line = S(24);
        switch (LOWORD(wp)) {
        case SB_LINEUP: np -= line; break;
        case SB_LINEDOWN: np += line; break;
        case SB_PAGEUP: np -= cr.bottom - line; break;
        case SB_PAGEDOWN: np += cr.bottom - line; break;
        case SB_TOP: np = 0; break;
        case SB_BOTTOM: np = more_content_px; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: np = HIWORD(wp); { SCROLLINFO si; memset(&si, 0, sizeof si); si.cbSize = sizeof si; si.fMask = SIF_TRACKPOS; GetScrollInfo(w, SB_VERT, &si); np = si.nTrackPos; } break;
        }
        more_scrollto(np);
        return 0;
    }
    case WM_HSCROLL:
        if ((HWND)lp == hMoreSl) {
            int pos = (int)SendMessageW(hMoreSl, TBM_GETPOS, 0, 0);
            more_sl_update(pos);
            if (LOWORD(wp) == TB_ENDTRACK) more_apply_width(pos * 10);   /* released (mouse or key): written once */
        }
        return 0;
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == hMoreWarn) {
            SetTextColor((HDC)wp, RGB(200, 0, 0));
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    case WM_MOUSEWHEEL:
        more_scrollto(more_scroll_pos - (int)((short)HIWORD(wp)) * S(60) / 120);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_M_B0: case ID_M_B1: case ID_M_B2: more_pick(LOWORD(wp) - ID_M_B0); return 0;
        case ID_M_SC: more_toggle("system_cursor", 1, T(L"系統游標", L"system cursor")); return 0;
        case ID_M_TR: more_toggle("pointer_trail", 0, T(L"游標殘影", L"cursor trail")); return 0;
        case ID_M_LS: more_toggle("light_smooth", 1, T(L"地面光照平滑", L"ground light smoothing")); return 0;
        case ID_M_CLOSE: case IDCANCEL: more_done = 1; return 0;
        }
        break;
    case WM_CLOSE: more_done = 1; return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static HWND more_child(const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, S(x), S(y), S(w), S(h), hMore, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)hFont, TRUE);
    return c;
}

static void open_more_window(void) {
    static int registered = 0;
    if (!registered) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = more_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"F4UHDMore";
        RegisterClassW(&wc);
        registered = 1;
    }
    const int cw = 520, ch = 896;
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    if (more_wa_limit > 0) wa.bottom = wa.top + more_wa_limit;
    RECT r = { 0, 0, S(cw), S(ch) };
    AdjustWindowRect(&r, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE);
    int need_scroll = (r.bottom - r.top) > (wa.bottom - wa.top);
    if (need_scroll) {   /* too high for this screen: the window fills the work area and its content scrolls */
        r.right += GetSystemMetrics(SM_CXVSCROLL);
        r.bottom = r.top + (wa.bottom - wa.top);
    }
    RECT mr;
    GetWindowRect(hMain, &mr);
    int x = mr.left + ((mr.right - mr.left) - (r.right - r.left)) / 2, y = mr.top + 30;
    {   /* inside the work area (a small screen) */
        int ww = r.right - r.left, wh = r.bottom - r.top;
        if (x + ww > wa.right) x = wa.right - ww;
        if (y + wh > wa.bottom) y = wa.bottom - wh;
        if (x < wa.left) x = wa.left;
        if (y < wa.top) y = wa.top;
    }
    more_content_px = S(ch);
    more_scroll_pos = 0;
    hMore = CreateWindowExW(WS_EX_DLGMODALFRAME, L"F4UHDMore", T(L"其他調整", L"Other tweaks"), WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | (need_scroll ? WS_VSCROLL : 0), x, y, r.right - r.left, r.bottom - r.top, hMain, NULL, GetModuleHandleW(NULL), NULL);
    if (need_scroll) {
        RECT cr;
        GetClientRect(hMore, &cr);
        SCROLLINFO si;
        memset(&si, 0, sizeof si);
        si.cbSize = sizeof si; si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS; si.nMin = 0; si.nMax = more_content_px - 1; si.nPage = cr.bottom; si.nPos = 0;
        SetScrollInfo(hMore, SB_VERT, &si, TRUE);
    }
    hMoreT[0] = more_child(L"STATIC", T(L"地圖線的粗度", L"Thickness of the map lines"), 0, 16, 12, cw - 32, 20, 0);
    more_child(L"STATIC", T(L"遊戲內按 HOME 鍵開啟的地圖線條。數字 1 代表 OEM 原本的粗度（一個原始像素寬）；1.2、1.5 是比 OEM 粗 20%、50% 的實線，在放大的畫面裡比較看得清楚。也可以用下面的滑桿自己選 1.0 到 3.0（每格 0.1）。選好後，按下按鈕或放開滑桿就寫入 options.txt，重新啟動遊戲後生效。",
                            L"The lines of the in-game map opened with the HOME key. 1 means the OEM thickness (one original pixel wide); 1.2 and 1.5 are solid lines 20 and 50 percent thicker than the OEM, easier to see in the enlarged picture. You can also pick any value from 1.0 to 3.0 (steps of 0.1) with the slider below. The value is written to options.txt as soon as you press a button or release the slider, and applies after the game is restarted."), 0, 16, 32, cw - 32, 100, 0);
    hMoreCur = more_child(L"STATIC", L"", 0, 16, 134, cw - 32, 36, 0);
    for (int i = 0; i < 3; i++) hMoreB[i] = more_child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 16 + i * 120, 172, 110, 34, ID_M_B0 + i);
    hMoreSlLbl = more_child(L"STATIC", T(L"自選粗度 1.0-3.0", L"Custom 1.0 - 3.0"), 0, 16, 224, 130, 20, 0);
    hMoreSl = more_child(L"msctls_trackbar32", L"", TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, 150, 216, cw - 32 - 134 - 52, 34, ID_M_SL);
    SendMessageW(hMoreSl, TBM_SETRANGE, TRUE, MAKELONG(10, 30));
    SendMessageW(hMoreSl, TBM_SETTICFREQ, 1, 0);
    SendMessageW(hMoreSl, TBM_SETPAGESIZE, 0, 1);
    hMoreSlVal = more_child(L"STATIC", L"", SS_RIGHT, cw - 16 - 44, 224, 44, 20, 0);
    hMoreWarn = more_child(L"STATIC", L"", 0, 16, 256, cw - 32, 36, 0);
    more_child(L"STATIC", L"", SS_ETCHEDHORZ, 16, 300, cw - 32, 2, 0);
    hMoreT[1] = more_child(L"STATIC", T(L"系統游標", L"System cursor"), 0, 16, 310, cw - 32, 20, 0);
    more_child(L"STATIC", T(L"用 Windows 的游標顯示遊戲的滑鼠游標，游標會即時跟著滑鼠移動。開啟是為了提升速度（預設開啟）。如果遇到游標顯示問題，可以嘗試關閉。",
                            L"The game's mouse cursor is shown as a Windows cursor, which follows the mouse at once. It is on to make the cursor faster (on by default). If you run into a cursor display problem, try switching it off."), 0, 16, 330, cw - 32, 62, 0);
    hMoreScCur = more_child(L"STATIC", L"", 0, 16, 394, cw - 32, 20, 0);
    hMoreScBtn = more_child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 16, 418, 250, 34, ID_M_SC);
    more_child(L"STATIC", L"", SS_ETCHEDHORZ, 16, 462, cw - 32, 2, 0);
    hMoreT[2] = more_child(L"STATIC", T(L"游標殘影", L"Cursor trail"), 0, 16, 472, cw - 32, 20, 0);
    more_child(L"STATIC", T(L"遊戲原本會在游標後面留下一串淡出的影子，看起來像游標跟不上滑鼠。預設關閉；想要原本的殘影效果可以開啟。",
                            L"The game used to leave a trail of fading shadows behind the cursor, which looks as if the cursor lags behind the mouse. It is off by default; switch it on if you want the original trail."), 0, 16, 492, cw - 32, 62, 0);
    hMoreTrCur = more_child(L"STATIC", L"", 0, 16, 556, cw - 32, 20, 0);
    hMoreTrBtn = more_child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 16, 580, 250, 34, ID_M_TR);
    more_child(L"STATIC", L"", SS_ETCHEDHORZ, 16, 624, cw - 32, 2, 0);
    hMoreT[3] = more_child(L"STATIC", T(L"地面光照平滑", L"Ground light smoothing"), 0, 16, 634, cw - 32, 20, 0);
    more_child(L"STATIC", T(L"夜晚走動時，角色周圍亮區邊緣的亮度，會在約 0.25 秒內漸變，不再一下子跳一格。預設開啟；效果很細微，如果你覺得地面光照看起來不自然，可以關閉。",
                            L"At night, while you walk, the brightness at the edge of the lit area around the character changes within about 0.25 seconds instead of jumping one step. It is on by default and the effect is subtle; switch it off if the ground light looks unnatural to you."), 0, 16, 654, cw - 32, 62, 0);
    hMoreLsCur = more_child(L"STATIC", L"", 0, 16, 718, cw - 32, 20, 0);
    hMoreLsBtn = more_child(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 16, 742, 250, 34, ID_M_LS);
    hMoreOut = more_child(L"STATIC", L"", 0, 16, 790, cw - 32, 50, 0);
    for (int i = 0; i < 4; i++) SendMessageW(hMoreT[i], WM_SETFONT, (WPARAM)hBold, TRUE);
    more_child(L"BUTTON", T(L"關閉", L"Close"), BS_DEFPUSHBUTTON | WS_TABSTOP, cw - 16 - 96, ch - 16 - 32, 96, 32, ID_M_CLOSE);
    more_show();
    more_done = 0;
    EnableWindow(hMain, FALSE);
    MSG msg;
    while (!more_done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hMore, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    EnableWindow(hMain, TRUE);
    DestroyWindow(hMore);
    hMore = NULL;
    SetForegroundWindow(hMain);
}

static wchar_t rtext[3][420];
static void end_line_layout(void) {   /* "In the game, press End" in bold, the rest of the sentence right behind it */
    if (!hEndB || !hBold) return;
    wchar_t t[120];
    SIZE sz;
    GetWindowTextW(hEndB, t, 120);
    HDC dc = GetDC(hEndB);
    HGDIOBJ old = SelectObject(dc, hBold);
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
    SelectObject(dc, old);
    ReleaseDC(hEndB, dc);
    MoveWindow(hEndB, S(14), S(76), sz.cx + S(2), S(20), TRUE);
    MoveWindow(hEndR, S(14) + sz.cx + S(2), S(76), S(572) - sz.cx - S(2), S(20), TRUE);
}

static void apply_language(void) {
    SetWindowTextW(hEndB, T(L"進遊戲後按 End 鍵", L"In the game, press End"));
    SetWindowTextW(hEndR, T(L"，可以隨時開關 AI 放大（用來和原圖比較）。", L" to switch the AI upscale on / off and compare."));
    end_line_layout();
    if (hAboutWin) DestroyWindow(hAboutWin);   /* it is opened again in the new language */
    SetWindowTextW(hAbout, T(L"這是什麼？說明與圖解", L"What is this? Diagram"));
    SetWindowTextW(hNews, T(L"最新版本新功能", L"What's new"));
    SetWindowTextW(hTuneBtn, T(L"FPS優化", L"FPS tuning"));
    SetWindowTextW(hMoreBtn, T(L"其他調整", L"Other tweaks"));
    if (hNewsWin) DestroyWindow(hNewsWin);
    wchar_t title[200];
    swprintf(title, 200, T(L"F4U AI HD 畫質安裝程式%ls", L"F4U AI HD setup%ls"), is_elevated() ? T(L" － 系統管理員", L" - administrator") : L"");
    SetWindowTextW(hMain, title);
    SetWindowTextW(hSupport, T(L"適用於 OEM 原裝客戶端。使用 HD 畫質不會改變你原來啟動 C 服／P 服 Launcher 的方法，目前已經測試可以在 C 服、P 服運行。新增 FPS 顯示，30 為 OEM 遊戲最高支援的速度。",
                               L"For the OEM original client. Using the HD picture does not change how you start the C or P server launcher; it has been tested on the C and P servers. New: an FPS display; 30 is the highest speed the OEM game supports."));
    SetWindowTextW(hPreview, T(L"預覽效果…", L"Preview..."));
    update_screen_ui();
    SetWindowTextW(hStep2, T(L"步驟 2：選擇畫質倍數。HD 畫面是 800×600 的遊戲畫面乘上倍數，螢幕（或遊戲視窗）的高度愈接近，畫面愈清楚；倍數太大只會變慢。建議的已先選好，你可以改選：",
                             L"Step 2: choose the scale. The HD picture is the 800x600 game picture times the scale; it is sharpest when its height is close to the height of your screen (or game window). A larger scale only makes it slower. The recommended one is preselected; you may change it:"));
    swprintf(rtext[0], 420, T(L"A　x18（1.8 倍，畫面 1440×1080）　適合螢幕高度 1080 以下：筆電、1366×768、1600×900、1920×1080（全螢幕）。電腦要求最低。解壓縮後 %.1f GB，需下載約 %.1f GB。",
                              L"A  x18 (1.8x, picture 1440x1080)  for screens up to 1080 lines: laptops, 1366x768, 1600x900, 1920x1080 (full screen). Lowest PC demand. Unpacked %.1f GB, download about %.1f GB."), SIZE_GB[0], DL_GB[0]);
    swprintf(rtext[1], 420, T(L"B　x24（2.4 倍，畫面 1920×1440）　適合 2560×1440（QHD）或 2560×1600，也適合想在 1920×1080 看更細緻的人。需要中階以上顯示卡。解壓縮後 %.1f GB，需下載約 %.1f GB。",
                              L"B  x24 (2.4x, picture 1920x1440)  for 2560x1440 (QHD) or 2560x1600, or for 1920x1080 if you want finer detail. Needs a mid-range graphics card or better. Unpacked %.1f GB, download about %.1f GB."), SIZE_GB[1], DL_GB[1]);
    swprintf(rtext[2], 420, T(L"C　x36（3.6 倍，畫面 2880×2160）　適合 3840×2160（4K）。需要高階電腦與顯示卡。解壓縮後 %.1f GB（硬碟要有 %.0f GB 以上），需下載約 %.1f GB。",
                              L"C  x36 (3.6x, picture 2880x2160)  for 3840x2160 (4K). Needs a high-end PC and graphics card. Unpacked %.1f GB (keep %.0f GB or more of disk free), download about %.1f GB."), SIZE_GB[2], SIZE_GB[2] + 0.5, DL_GB[2]);
    for (int i = 0; i < 3; i++) SetWindowTextW(hRadio[i], rtext[i]);
    SetWindowTextW(hStep3, T(L"步驟 3：遊戲資料夾（有 F4U.bin 的那個），可以輸入、瀏覽或直接拖進來：", L"Step 3: the game folder (the one with F4U.bin): type, browse or drop it here:"));
    SetWindowTextW(hBrowse, T(L"瀏覽…", L"Browse..."));
    SetWindowTextW(hRemove, T(L"移除", L"Remove"));
    SetWindowTextW(hVerify, T(L"檢查檔案", L"Verify files"));
    SetWindowTextW(hCheck, T(L"查詢新版本（上網）", L"Find new version (online)"));
    update_buttons_text();
    update_status();
}


static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_BROWSE: if (!busy) browse(); break;
        case ID_INSTALL: if (!busy) start(do_install); break;
        case ID_HOOKUP:
            if (!busy) {
                wchar_t d[MAX_PATH];
                char iv[64], nh[64];
                int dn = 0;
                cleaned_path(d);
                int isc = hook_update_scale(d, iv, &dn, nh);
                if (isc) {
                    for (int i = 0; i < 3; i++) SendMessageW(hRadio[i], BM_SETCHECK, SCALES[i] == isc ? BST_CHECKED : BST_UNCHECKED, 0);
                    user_picked = 1;
                    update_buttons_text();
                    start(do_install);
                }
            }
            break;
        case ID_REMOVE: if (!busy) start(do_remove); break;
        case ID_VERIFY: if (!busy) start(do_verify); break;
        case ID_PATH: if (HIWORD(wp) == EN_CHANGE) update_status(); break;
        case ID_RA: case ID_RB: case ID_RC: if (HIWORD(wp) == BN_CLICKED) { user_picked = 1; update_buttons_text(); update_status(); } break;
        case ID_CHECK: if (!busy) start_check(); break;
        case ID_PREVIEW: open_preview(); break;
        case ID_ABOUT: open_about(); break;
        case ID_NEWS: open_news(); break;
        case ID_TUNE: if (!busy) open_tuning(); break;
        case ID_MORE: if (!busy) open_more_window(); break;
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
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == hNotice) {
            SetTextColor((HDC)wp, RGB(192, 0, 0));
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    case WM_STARTCHECK: if (!busy) start_startup(); return 0;
    case WM_PROGRESS: SendMessageW(hBar, PBM_SETPOS, wp, 0); return 0;
    case WM_AUTO:
        start(auto_action == 1 ? do_install : auto_action == 2 ? do_remove : auto_action == 4 ? do_trim : do_verify);
        return 0;
    case WM_DONE:
        busy = 0;
        exit_code = wp ? 0 : 1;
        if (auto_quit) { PostMessageW(w, WM_CLOSE, 0, 0); }
        EnableWindow(hInstall, TRUE); EnableWindow(hRemove, TRUE); EnableWindow(hVerify, TRUE); EnableWindow(hBrowse, TRUE);
        for (int i = 0; i < 3; i++) EnableWindow(hRadio[i], TRUE);
        SendMessageW(hBar, PBM_SETPOS, (wp && !lp) ? 1000 : 0, 0);   /* lp = 1: the quiet end of the start-up check */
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
        else if (!_wcsnicmp(argv[i], L"/trim:", 6)) {   /* /trim:18+36 removes those scales (not the one in use) without the dialog */
            auto_action = 4;
            for (const wchar_t *c = argv[i] + 6; *c; c++) if (iswdigit(*c)) { int v = _wtoi(c); if (sidx(v) >= 0) trim_sel[sidx(v)] = 1; while (iswdigit(*c)) c++; if (!*c) break; }
        }
        else if (!_wcsicmp(argv[i], L"/quit")) auto_quit = 1;
        else if (!_wcsicmp(argv[i], L"/preview")) open_prev = 1;
        else if (!_wcsicmp(argv[i], L"/about")) open_abt = 1;
        else if (!_wcsicmp(argv[i], L"/more")) open_more = 1;
        else if (!_wcsnicmp(argv[i], L"/morewa:", 8)) more_wa_limit = _wtoi(argv[i] + 8);
        else if (!_wcsicmp(argv[i], L"/tuning")) open_tune = 1;
        else if (!_wcsicmp(argv[i], L"/tuning:analyse")) open_tune = 2;
        else if (!_wcsicmp(argv[i], L"/noupdate")) no_update = 1;
        else if (!_wcsicmp(argv[i], L"/updated")) was_updated = 1;
        else if (!_wcsnicmp(argv[i], L"/scale:", 7)) force_scale = _wtoi(argv[i] + 7);
        else if (!_wcsnicmp(argv[i], L"/source:", 8)) wcsncpy(baseurl, argv[i] + 8, 500);
        else if (argv[i][0] != L'/') { wcsncpy(argpath, argv[i], MAX_PATH - 1); argpath[MAX_PATH - 1] = 0; }
    }
    {   /* the arguments for the new copy after a self-update: this command line without the program name and without /updated */
        wcsncpy(g_cmdargs, cmd ? cmd : L"", 999);
        g_cmdargs[999] = 0;
        wchar_t *u = wcsstr(g_cmdargs, L"/updated");
        if (u) memmove(u, u + 8, (wcslen(u + 8) + 1) * sizeof(wchar_t));
    }
    CloseHandle(CreateThread(NULL, 0, cleanup_old, NULL, 0, NULL));   /* a previous self-update left the old program as .old (still running for a moment: retried) */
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
    INITCOMMONCONTROLSEX ic = { sizeof ic, ICC_PROGRESS_CLASS | ICC_BAR_CLASSES };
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
    const int dy = 28 + 34 + 22;   /* extra room: the two-line screen text (28) and the "what is this" button (34) */
    const int dz = 40;
    const int s1 = 6, s2 = 16, s3 = 26, s4 = 54;   /* the separator lines between the steps add room: the later rows move down by these amounts */   /* the notice row (red text + the hook button) between the status and the buttons */
    RECT r = { 0, 0, S(600), S(612 + dy + dz + s4) };
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    hMain = CreateWindowExW(WS_EX_ACCEPTFILES, L"F4UHDSetup", L"F4U AI HD", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, hi, NULL);
    hSupport = mk(L"STATIC", L"", 0, 14, 8, 444, 66, ID_SUPPORT);
    hEndB = mk(L"STATIC", L"", SS_NOPREFIX, 14, 76, 150, 20, 0);
    hEndR = mk(L"STATIC", L"", SS_NOPREFIX, 164, 76, 422, 20, 0);
    hLang = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 466, 10, 120, 120, ID_LANG);
    SendMessageW(hLang, CB_ADDSTRING, 0, (LPARAM)L"繁體中文");
    SendMessageW(hLang, CB_ADDSTRING, 0, (LPARAM)L"English");
    SendMessageW(hLang, CB_SETCURSEL, zh ? 0 : 1, 0);
    hPreview = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 466, 42, 120, 28, ID_PREVIEW);
    hAbout = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 14, 98, 214, 28, ID_ABOUT);
    hTuneBtn = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 234, 98, 100, 28, ID_TUNE);
    hMoreBtn = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 340, 98, 100, 28, ID_MORE);
    hNews = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 446, 98, 140, 28, ID_NEWS);
    hScreen = mk(L"STATIC", L"", SS_NOPREFIX, 14, 100 + 34 + s1, 572, 20 + 28, ID_SCREEN);
    hStep2 = mk(L"STATIC", L"", 0, 14, 102 + dy + s2, 572, 52, ID_HOW);
    for (int i = 0; i < 3; i++) hRadio[i] = mk(L"BUTTON", L"", BS_AUTORADIOBUTTON | BS_MULTILINE | WS_TABSTOP | (i == 0 ? WS_GROUP : 0), 24, 158 + dy + s2 + i * 48, 562, 44, ID_RA + i);
    hRec = mk(L"STATIC", L"", SS_NOPREFIX, 14, 306 + dy + s2, 572, 20, 0);
    hStep3 = mk(L"STATIC", L"", 0, 14, 334 + dy + s3, 572, 20, 0);
    hPath = mk(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 14, 358 + dy + s3, 470, 26, ID_PATH);
    hBrowse = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 494, 357 + dy + s3, 92, 28, ID_BROWSE);
    hStatus = mk(L"STATIC", L"", 0, 14, 392 + dy + s3, 572, 66, ID_STATUS);
    hNotice = mk(L"STATIC", L"", 0, 14, 462 + dy + s3, 400, 54, 0);
    hHookBtn = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 422, 464 + dy + s3, 164, 32, ID_HOOKUP);
    {   /* the notice is red and bold */
        LOGFONTW lf;
        GetObjectW(hFont, sizeof lf, &lf);
        lf.lfWeight = FW_BOLD;
        hBold = CreateFontIndirectW(&lf);
        SendMessageW(hEndB, WM_SETFONT, (WPARAM)hBold, TRUE);
        SendMessageW(hNotice, WM_SETFONT, (WPARAM)hBold, TRUE);
    }
    ShowWindow(hNotice, SW_HIDE);
    ShowWindow(hHookBtn, SW_HIDE);
    hInstall = mk(L"BUTTON", L"", BS_DEFPUSHBUTTON | WS_TABSTOP, 14, 464 + dy + dz + s4, 170, 36, ID_INSTALL);
    hRemove = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 192, 464 + dy + dz + s4, 90, 36, ID_REMOVE);
    hVerify = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 290, 464 + dy + dz + s4, 120, 36, ID_VERIFY);
    hCheck = mk(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 418, 464 + dy + dz + s4, 168, 36, ID_CHECK);
    mk(L"STATIC", L"", SS_ETCHEDHORZ, 14, 131, 572, 2, 0);                  /* between the header and step 1 */
    mk(L"STATIC", L"", SS_ETCHEDHORZ, 14, 194, 572, 2, 0);                  /* step 1 | step 2 */
    mk(L"STATIC", L"", SS_ETCHEDHORZ, 14, 335 + dy + s2, 572, 2, 0);        /* step 2 | step 3 */
    mk(L"STATIC", L"", SS_ETCHEDHORZ, 14, 496 + dy + s4, 572, 2, 0);        /* step 3 | the action buttons */
    hBar = mk(PROGRESS_CLASSW, L"", 0, 14, 508 + dy + dz + s4, 572, 18, ID_BAR);
    SendMessageW(hBar, PBM_SETRANGE32, 0, 1000);
    hLog = mk(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 14, 534 + dy + dz + s4, 572, 70, ID_LOG);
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
    if (open_abt) PostMessageW(hMain, WM_COMMAND, MAKEWPARAM(ID_ABOUT, BN_CLICKED), 0);
    if (open_tune) PostMessageW(hMain, WM_COMMAND, MAKEWPARAM(ID_TUNE, BN_CLICKED), 0);
    if (open_more) PostMessageW(hMain, WM_COMMAND, MAKEWPARAM(ID_MORE, BN_CLICKED), 0);
    if (!auto_action && !no_update && baseurl[0]) PostMessageW(hMain, WM_STARTCHECK, 0, 0);
    if (auto_action) PostMessageW(hMain, WM_AUTO, 0, 0);
    update_buttons_text();   /* the text of the install button (download or copy) */
    SetTimer(hMain, 1, 5000, NULL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        if (!IsDialogMessageW(hMain, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return exit_code;
}
