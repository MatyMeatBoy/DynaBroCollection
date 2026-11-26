/* RetroAchievements client for Dyna Brothers, ported from ReKHCoM
 * (port/achievements/ra_client.c) to SDL2 and the Mega Drive.
 *
 * Sign-in without a keyboard: retroachievements.ini in the profile folder
 *   enabled=1
 *   username=NAME
 *   password=SECRET   (used once: exchanged for a token, then removed)
 *   submit=1          (0 = evaluate and show unlocks without sending them)
 * The token is kept in retroachievements.auth: DPAPI-encrypted for this
 * Windows user, a 0600 file elsewhere. HTTPS: WinHTTP on Windows, OpenSSL
 * opened at run time on Linux (dyna_ra_https_linux.inc). Softcore only.
 *
 * Offline first: the set definitions and badges are cached in ra-cache/ the
 * first time they are fetched (or by tools/ra_card_link.py from a PC). With
 * no network the session signs in from the saved token, loads the cached set
 * and evaluates locally; unlocks pop at once, are recorded in
 * retroachievements_unlocked.txt (so they stay unlocked) and wait in
 * retroachievements_pending.txt until the server confirms them. */
#include "dyna_rc_prefix.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <direct.h>
#else
#include <stddef.h>
#include <sys/stat.h>
static void SecureZeroMemory(void *p, size_t n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    while (n--) *b++ = 0;
}
#endif
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dyna_ra.h"
#include "rc_client.h"
#include "rc_consoles.h"
#include "rc_hash.h"
#include "rc_api_runtime.h"

enum { JOB_PLAIN, JOB_LOGIN, JOB_SETS, JOB_SESSION, JOB_BADGE };
typedef struct DynaRaJob {
    struct DynaRaJob *next;
    int kind;
    char key[96];
    char *url, *post, *content_type, *body;
    size_t body_size;
    int status;
    SDL_atomic_t done;
    SDL_Thread *thread;
    rc_client_server_callback_t callback;
    void *callback_data;
} DynaRaJob;

struct DynaRa {
    rc_client_t *client;
    DynaRaRead read;
    void *userdata;
    DynaRaJob *jobs;
    char directory[1024], hash[33], status[512];
    char notices[4][512], notice_badges[4][1100];
    unsigned notice_head, notice_count;
    char username[128], token[128];
    int enabled, submit, busy, closing, invalidated, loaded, offline;
    unsigned game_id;
    rc_client_achievement_list_t *list;
    const rc_client_achievement_t **items;
    unsigned item_count;
};

static void set_status(DynaRa *ra, const char *text) {
    snprintf(ra->status, sizeof ra->status, "%s", text ? text : "Unknown error");
    fprintf(stderr, "[retroachievements] %s\n", ra->status);
}

static void push_notice(DynaRa *ra, const char *title, const char *description, const char *badge) {
    unsigned slot;
    if (ra->notice_count == 4) { ra->notice_head = (ra->notice_head + 1) % 4; --ra->notice_count; }
    slot = (ra->notice_head + ra->notice_count++) % 4;
    snprintf(ra->notices[slot], sizeof ra->notices[slot], "%s\n%s", title ? title : "",
             description ? description : "");
    snprintf(ra->notice_badges[slot], sizeof ra->notice_badges[slot], "%s", badge ? badge : "");
}

static FILE *data_file(DynaRa *ra, const char *name, const char *mode) {
    char path[1200];
    FILE *f;
    snprintf(path, sizeof path, "%s/%s", ra->directory, name);
#ifdef _WIN32
    {
        wchar_t wpath[1200], wmode[8];
        if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1200) ||
            !MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 8)) return NULL;
        f = _wfopen(wpath, wmode);
    }
#else
    f = fopen(path, mode);
    if (f && mode[0] == 'w') chmod(path, 0600);
#endif
    return f;
}

/* ---- retroachievements.ini --------------------------------------------- */
typedef struct { int enabled, submit; char username[128], password[256]; } RaIni;

static void ini_read(DynaRa *ra, RaIni *ini) {
    char line[512];
    FILE *f = data_file(ra, "retroachievements.ini", "r");
    memset(ini, 0, sizeof *ini);
    ini->submit = 1;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        char *value = strchr(line, '=');
        if (!value) continue;
        *value++ = 0;
        value[strcspn(value, "\r\n")] = 0;
        if (!strcmp(line, "enabled")) ini->enabled = atoi(value) == 1;
        else if (!strcmp(line, "submit")) ini->submit = atoi(value) != 0;
        else if (!strcmp(line, "username")) snprintf(ini->username, sizeof ini->username, "%s", value);
        else if (!strcmp(line, "password")) snprintf(ini->password, sizeof ini->password, "%s", value);
    }
    fclose(f);
    SecureZeroMemory(line, sizeof line);
}

/* Rewrites the file without the password once it has been used. */
static void ini_write(DynaRa *ra, const RaIni *ini) {
    FILE *f = data_file(ra, "retroachievements.ini", "w");
    if (!f) return;
    fprintf(f, "enabled=%d\nusername=%s\nsubmit=%d\n", ini->enabled, ini->username, ini->submit);
    fclose(f);
}

/* ---- token --------------------------------------------------------------- */
static int save_token(DynaRa *ra) {
    struct { char user[128], token[128]; } c;
    FILE *f;
    int ok = 0;
    memset(&c, 0, sizeof c);
    snprintf(c.user, sizeof c.user, "%s", ra->username);
    snprintf(c.token, sizeof c.token, "%s", ra->token);
#ifdef _WIN32
    {
        DATA_BLOB in, out = {0};
        in.pbData = (BYTE *)&c; in.cbData = sizeof c;
        if (CryptProtectData(&in, L"DynaBroCollection RetroAchievements", NULL, NULL, NULL,
                             CRYPTPROTECT_UI_FORBIDDEN, &out)) {
            if ((f = data_file(ra, "retroachievements.auth", "wb")) != NULL) {
                ok = fwrite(out.pbData, 1, out.cbData, f) == out.cbData; fclose(f);
            }
            SecureZeroMemory(out.pbData, out.cbData);
            LocalFree(out.pbData);
        }
    }
#else
    if ((f = data_file(ra, "retroachievements.auth", "wb")) != NULL) {
        ok = fwrite(&c, 1, sizeof c, f) == sizeof c; fclose(f);
    }
#endif
    SecureZeroMemory(&c, sizeof c);
    return ok;
}

static void read_token(DynaRa *ra) {
    unsigned char bytes[4096];
    size_t size;
    FILE *f = data_file(ra, "retroachievements.auth", "rb");
    if (!f) return;
    size = fread(bytes, 1, sizeof bytes, f);
    fclose(f);
#ifdef _WIN32
    {
        DATA_BLOB in, out = {0};
        in.pbData = bytes; in.cbData = (DWORD)size;
        if (size && size < sizeof bytes &&
            CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
            if (out.cbData == 256 && out.pbData[127] == 0 && out.pbData[255] == 0) {
                memcpy(ra->username, out.pbData, 128);
                memcpy(ra->token, out.pbData + 128, 128);
            }
            SecureZeroMemory(out.pbData, out.cbData);
            LocalFree(out.pbData);
        }
    }
#else
    if (size == 256 && bytes[127] == 0 && bytes[255] == 0) {
        memcpy(ra->username, bytes, 128);
        memcpy(ra->token, bytes + 128, 128);
    }
#endif
    SecureZeroMemory(bytes, sizeof bytes);
}

static void forget_token(DynaRa *ra) {
    FILE *f = data_file(ra, "retroachievements.auth", "wb");
    if (f) fclose(f);
    SecureZeroMemory(ra->token, sizeof ra->token);
}

/* ---- HTTPS ---------------------------------------------------------------- */
#if defined(__linux__) && !defined(__ANDROID__)
#include "dyna_ra_https_linux.inc"
#endif
static int http_worker(void *userdata) {
    DynaRaJob *job = (DynaRaJob *)userdata;
    {   /* DYNA_RA_OFFLINE=1: behave as if there were no network (tests). */
        const char *offline = getenv("DYNA_RA_OFFLINE");
        if (offline && *offline == '1') {
            job->status = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
            SDL_AtomicSet(&job->done, 1);
            return 0;
        }
    }
#ifndef _WIN32
#if defined(__linux__) && !defined(__ANDROID__)
    https_linux(job);
#else
    job->status = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
#endif
    SDL_AtomicSet(&job->done, 1);
    return 0;
#else
    wchar_t url[2048], host[256], path[2048], header[300];
    HINTERNET session = NULL, connect = NULL, request = NULL;
    URL_COMPONENTS parts;
    DWORD status_size = sizeof(DWORD), status = 0, redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    int has_header = 0;
    job->status = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
    if (!MultiByteToWideChar(CP_UTF8, 0, job->url, -1, url, 2048)) goto done;
    memset(&parts, 0, sizeof parts);
    parts.dwStructSize = sizeof parts;
    parts.lpszHostName = host; parts.dwHostNameLength = 255;
    parts.lpszUrlPath = path; parts.dwUrlPathLength = 2047;
    if (!WinHttpCrackUrl(url, 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) goto done;
    host[parts.dwHostNameLength] = 0;
    path[parts.dwUrlPathLength] = 0;
    /* Only the RetroAchievements service; credentials never go elsewhere. */
    if (_wcsicmp(host, L"retroachievements.org") != 0 &&
        _wcsicmp(host, L"media.retroachievements.org") != 0 &&
        _wcsicmp(host, L"static.retroachievements.org") != 0) goto done;
    session = WinHttpOpen(L"DynaBroCollection rcheevos/12.5", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) goto done;
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    connect = WinHttpConnect(session, host, parts.nPort, 0);
    if (!connect) goto done;
    request = WinHttpOpenRequest(connect, job->post ? L"POST" : L"GET", path, NULL,
                                 WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) goto done;
    WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
    if (job->content_type) {
        char text[300];
        snprintf(text, sizeof text, "Content-Type: %s\r\n", job->content_type);
        has_header = MultiByteToWideChar(CP_UTF8, 0, text, -1, header, 300) != 0;
    }
    if (!WinHttpSendRequest(request, has_header ? header : WINHTTP_NO_ADDITIONAL_HEADERS,
            has_header ? (DWORD)-1 : 0, job->post, job->post ? (DWORD)strlen(job->post) : 0,
            job->post ? (DWORD)strlen(job->post) : 0, 0) || !WinHttpReceiveResponse(request, NULL)) goto done;
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX)) goto done;
    for (;;) {
        DWORD available = 0, got = 0;
        char *grown;
        if (!WinHttpQueryDataAvailable(request, &available)) goto done;
        if (!available) break;
        if (job->body_size + available > (8u << 20)) goto done;
        grown = (char *)realloc(job->body, job->body_size + available + 1);
        if (!grown) goto done;
        job->body = grown;
        if (!WinHttpReadData(request, job->body + job->body_size, available, &got)) goto done;
        if (!got) break;
        job->body_size += got;
        job->body[job->body_size] = 0;
    }
    job->status = (int)status;
done:
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    SDL_AtomicSet(&job->done, 1);
    return 0;
#endif
}

static char *dup_text(const char *s) {
    size_t n;
    char *d;
    if (!s) return NULL;
    n = strlen(s) + 1;
    d = (char *)malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

/* ---- offline cache (ra-cache/) and local unlocks ------------------------- */
static void make_dir(DynaRa *ra, const char *relative) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", ra->directory, relative);
#ifdef _WIN32
    {
        wchar_t wide[1200];
        if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 1200)) _wmkdir(wide);
    }
#else
    mkdir(path, 0700);
#endif
}

static int cache_write(DynaRa *ra, const char *key, const char *data, size_t size) {
    char name[160];
    FILE *f;
    int ok;
    make_dir(ra, "ra-cache");
    make_dir(ra, "ra-cache/badges");
    snprintf(name, sizeof name, "ra-cache/%s", key);
    if (!(f = data_file(ra, name, "wb"))) return 0;
    ok = fwrite(data, 1, size, f) == size;
    fclose(f);
    return ok;
}

static char *cache_read(DynaRa *ra, const char *key, size_t *size) {
    char name[160], *data = NULL;
    long length;
    FILE *f;
    snprintf(name, sizeof name, "ra-cache/%s", key);
    *size = 0;
    if (!(f = data_file(ra, name, "rb"))) return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (length = ftell(f)) > 0 && length < (8L << 20) &&
        fseek(f, 0, SEEK_SET) == 0 && (data = (char *)malloc((size_t)length + 1)) != NULL) {
        *size = fread(data, 1, (size_t)length, f);
        data[*size] = 0;
    }
    fclose(f);
    return data;
}

static int cache_exists(DynaRa *ra, const char *key) {
    char name[160];
    FILE *f;
    snprintf(name, sizeof name, "ra-cache/%s", key);
    if (!(f = data_file(ra, name, "rb"))) return 0;
    fclose(f);
    return 1;
}

static void cache_path(DynaRa *ra, const char *key, char *out, size_t size) {
    snprintf(out, size, "%s/ra-cache/%s", ra->directory, key);
}

/* A form parameter of a request body ("r=login2&u=...&m=hash"); only
 * [A-Za-z0-9] values (request names, ids, hashes) are accepted. */
static int post_param(const char *post, const char *name, char *out, size_t size) {
    size_t len = strlen(name);
    for (const char *p = post; p && *p;) {
        if (!strncmp(p, name, len) && p[len] == '=') {
            const char *v = p + len + 1, *end = strchr(v, '&');
            size_t n = end ? (size_t)(end - v) : strlen(v);
            if (n >= size) return 0;
            memcpy(out, v, n);
            out[n] = 0;
            for (size_t i = 0; i < n; ++i)
                if (!((out[i] >= '0' && out[i] <= '9') || (out[i] >= 'a' && out[i] <= 'z') ||
                      (out[i] >= 'A' && out[i] <= 'Z'))) return 0;
            return 1;
        }
        p = strchr(p, '&');
        if (p) ++p;
    }
    return 0;
}

/* retroachievements_unlocked.txt: "user game id when" for each unlock made
 * on this device, so an offline session (or one before the server confirms)
 * keeps it unlocked instead of awarding it again. */
#define RA_UNLOCKED "retroachievements_unlocked.txt"
static void unlocked_add(DynaRa *ra, unsigned game, uint32_t id) {
    FILE *f = data_file(ra, RA_UNLOCKED, "a");
    if (!f) return;
    fprintf(f, "%s %u %u %lld\n", ra->username, game, (unsigned)id, (long long)time(NULL));
    fclose(f);
}

typedef struct { uint32_t id; long long when; } RaUnlock;
static size_t unlock_list_add(RaUnlock *list, size_t n, size_t cap, uint32_t id, long long when) {
    for (size_t i = 0; i < n; ++i) if (list[i].id == id) return n;
    if (id && n < cap) { list[n].id = id; list[n].when = when; ++n; }
    return n;
}

/* The startsession reply rc_client sees: the server's unlocks (live or
 * cached) plus this device's own, so nothing earned pops a second time. */
static char *session_body(DynaRa *ra, const char *server, size_t *size) {
    static RaUnlock list[2048];
    size_t n = 0, cap = sizeof list / sizeof list[0], used;
    char line[256], *out;
    FILE *f;
    for (const char *p = server ? strstr(server, "\"ID\":") : NULL; p; p = strstr(p + 5, "\"ID\":")) {
        const char *next = strstr(p + 5, "\"ID\":"), *when = strstr(p, "\"When\":");
        long long t = when && (!next || when < next) ? atoll(when + 7) : 0;
        n = unlock_list_add(list, n, cap, (uint32_t)strtoul(p + 5, NULL, 10), t);
    }
    if ((f = data_file(ra, RA_UNLOCKED, "r")) != NULL) {
        while (fgets(line, sizeof line, f)) {
            char user[128];
            unsigned game, id;
            long long when;
            if (sscanf(line, "%127s %u %u %lld", user, &game, &id, &when) == 4 &&
                game == ra->game_id && !strcmp(user, ra->username))
                n = unlock_list_add(list, n, cap, id, when);
        }
        fclose(f);
    }
    out = (char *)malloc(128 + n * 48);
    if (!out) return NULL;
    used = (size_t)sprintf(out, "{\"Success\":true,\"Unlocks\":[");
    for (size_t i = 0; i < n; ++i)
        used += (size_t)sprintf(out + used, "%s{\"ID\":%u,\"When\":%lld}", i ? "," : "",
                                (unsigned)list[i].id, list[i].when);
    used += (size_t)sprintf(out + used, "],\"HardcoreUnlocks\":[],\"ServerNow\":%lld}", (long long)time(NULL));
    *size = used;
    return out;
}

static void replace_body(DynaRaJob *job, char *body, size_t size) {
    if (job->body) { SecureZeroMemory(job->body, job->body_size); free(job->body); }
    job->body = body;
    job->body_size = size;
    job->status = 200;
}

/* Runs on the owning thread before rcheevos sees a reply. */
static void offline_fixup(DynaRa *ra, DynaRaJob *job) {
    int ok = job->status == 200 && job->body && strstr(job->body, "\"Success\":true");
    int network_failed = job->status <= 0 || job->status >= 500;
    char *body;
    size_t size;
    switch (job->kind) {
    case JOB_LOGIN:
        if (network_failed && ra->username[0] && ra->token[0]) {
            /* Signed in before: the saved token is enough to play offline. */
            body = (char *)malloc(600);
            if (!body) break;
            size = (size_t)snprintf(body, 600, "{\"Success\":true,\"User\":\"%s\",\"Token\":\"%s\","
                                    "\"Score\":0,\"SoftcoreScore\":0,\"Messages\":0}", ra->username, ra->token);
            replace_body(job, body, size);
            ra->offline = 1;
        }
        break;
    case JOB_SETS:
        if (ok) cache_write(ra, job->key, job->body, job->body_size);
        else if (network_failed && (body = cache_read(ra, job->key, &size)) != NULL) {
            replace_body(job, body, size);
            ra->offline = 1;
        }
        break;
    case JOB_SESSION: {
        char *cached = NULL;
        size_t cached_size;
        if (ok) cache_write(ra, job->key, job->body, job->body_size);
        else if (network_failed) { cached = cache_read(ra, job->key, &cached_size); ra->offline = 1; }
        else break;
        body = session_body(ra, ok ? job->body : cached, &size);
        free(cached);
        if (body) replace_body(job, body, size);
        break;
    }
    case JOB_BADGE:
        if (job->status == 200 && job->body && job->body_size > 8 && !memcmp(job->body, "\x89PNG", 4))
            cache_write(ra, job->key, job->body, job->body_size);
        break;
    default:
        break;
    }
}

static void no_reply(const rc_api_server_response_t *response, void *userdata) { (void)response; (void)userdata; }

static void job_append(DynaRa *ra, DynaRaJob *job) {
    DynaRaJob **tail;
    for (tail = &ra->jobs; *tail; tail = &(*tail)->next) {}
    *tail = job;
}

/* Badge images for the list and toasts: fetched once, then from the cache. */
static void fetch_badge(DynaRa *ra, const char *name, int locked) {
    char key[96], url[200];
    DynaRaJob *job;
    if (!name || !*name || strlen(name) > 40 || strpbrk(name, "/\\.")) return;
    snprintf(key, sizeof key, "badges/%s%s.png", name, locked ? "_lock" : "");
    if (cache_exists(ra, key) || ra->offline || ra->closing) return;
    if (!(job = (DynaRaJob *)calloc(1, sizeof *job))) return;
    snprintf(url, sizeof url, "https://media.retroachievements.org/Badge/%s%s.png", name, locked ? "_lock" : "");
    job->url = dup_text(url);
    job->kind = JOB_BADGE;
    snprintf(job->key, sizeof job->key, "%s", key);
    job->callback = no_reply;
    if (!job->url) { free(job); return; }
    job_append(ra, job);
}

static void server_call(const rc_api_request_t *request, rc_client_server_callback_t callback,
                        void *callback_data, rc_client_t *client) {
    DynaRa *ra = (DynaRa *)rc_client_get_userdata(client);
    DynaRaJob *job = ra->closing ? NULL : (DynaRaJob *)calloc(1, sizeof *job), **tail;
    if (!job) {
        rc_api_server_response_t response = {"", 0, RC_API_SERVER_RESPONSE_CLIENT_ERROR};
        callback(&response, callback_data);
        return;
    }
    job->url = dup_text(request->url);
    job->post = dup_text(request->post_data);
    job->content_type = dup_text(request->content_type);
    job->callback = callback; job->callback_data = callback_data;
    if (request->post_data) {
        char r[32], m[40], g[16];
        if (post_param(request->post_data, "r", r, sizeof r)) {
            if (!strcmp(r, "login2")) job->kind = JOB_LOGIN;
            else if (!strcmp(r, "achievementsets") && (post_param(request->post_data, "m", m, sizeof m) ||
                                                       post_param(request->post_data, "g", m, sizeof m))) {
                job->kind = JOB_SETS;
                snprintf(job->key, sizeof job->key, "achievementsets-%s.json", m);
            } else if (!strcmp(r, "startsession") && post_param(request->post_data, "g", g, sizeof g)) {
                job->kind = JOB_SESSION;
                ra->game_id = (unsigned)strtoul(g, NULL, 10);
                snprintf(job->key, sizeof job->key, "startsession-%s.json", g);
            }
        }
    }
    if (!job->url || (request->post_data && !job->post)) {
        job->status = RC_API_SERVER_RESPONSE_CLIENT_ERROR;
        SDL_AtomicSet(&job->done, 1);
    }
    for (tail = &ra->jobs; *tail; tail = &(*tail)->next) {}
    *tail = job;
}

static uint32_t read_memory(uint32_t address, uint8_t *out, uint32_t size, rc_client_t *client) {
    DynaRa *ra = (DynaRa *)rc_client_get_userdata(client);
    return ra->read && !ra->invalidated ? ra->read(address, out, size, ra->userdata) : 0;
}

/* ---- unlocks the server has not confirmed (offline, or a failed send) ---- */
#define RA_PENDING "retroachievements_pending.txt"
#define RA_PENDING_MAX 128
typedef struct { uint32_t id; long long when; } RaPending;

static int pending_read(DynaRa *ra, RaPending *out, char *user, size_t user_size) {
    FILE *f = data_file(ra, RA_PENDING, "r");
    char line[160];
    int n = 0;
    user[0] = 0;
    if (!f) return 0;
    if (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; snprintf(user, user_size, "%s", line); }
    while (n < RA_PENDING_MAX && fgets(line, sizeof line, f)) {
        unsigned id; long long when;
        if (sscanf(line, "%u %lld", &id, &when) == 2 && id) { out[n].id = id; out[n].when = when; ++n; }
    }
    fclose(f);
    return n;
}

static void pending_write(DynaRa *ra, const RaPending *e, int n, const char *user) {
    FILE *f = data_file(ra, RA_PENDING, "w");
    if (!f) return;
    if (n > 0) {
        fprintf(f, "%s\n", user);
        for (int i = 0; i < n; ++i) fprintf(f, "%u %lld\n", e[i].id, e[i].when);
    }
    fclose(f);
}

static void pending_add(DynaRa *ra, uint32_t id) {
    RaPending e[RA_PENDING_MAX];
    char user[128];
    const rc_client_user_t *me = rc_client_get_user_info(ra->client);
    int n = pending_read(ra, e, user, sizeof user);
    if (!me || !me->username) return;
    if (n && strcmp(user, me->username) != 0) n = 0;
    for (int i = 0; i < n; ++i) if (e[i].id == id) return;
    if (n == RA_PENDING_MAX) return;
    e[n].id = id; e[n].when = (long long)time(NULL); ++n;
    pending_write(ra, e, n, me->username);
}

static void pending_drop(DynaRa *ra, uint32_t id) {
    RaPending e[RA_PENDING_MAX];
    char user[128];
    int n = pending_read(ra, e, user, sizeof user), k = 0;
    for (int i = 0; i < n; ++i) if (e[i].id != id) e[k++] = e[i];
    if (k != n) pending_write(ra, e, k, user);
}

typedef struct { DynaRa *ra; uint32_t id; } PendingRequest;
static void pending_awarded(const rc_api_server_response_t *response, void *userdata) {
    PendingRequest *request = (PendingRequest *)userdata;
    rc_api_award_achievement_response_t award;
    memset(&award, 0, sizeof award);
    if (rc_api_process_award_achievement_server_response(&award, response) == RC_OK &&
        (award.response.succeeded || award.awarded_achievement_id == request->id))
        pending_drop(request->ra, request->id);
    rc_api_destroy_award_achievement_response(&award);
    free(request);
}

/* Sends queued unlocks from an earlier session with their age. rc_client
 * already resubmits the ones from this session while the game runs. */
static void pending_flush(DynaRa *ra) {
    RaPending e[RA_PENDING_MAX];
    char user[128];
    const rc_client_user_t *me = rc_client_get_user_info(ra->client);
    int n = pending_read(ra, e, user, sizeof user);
    long long now = (long long)time(NULL);
    if (!n || !me || !me->username || strcmp(user, me->username) != 0 || !ra->hash[0] || !ra->submit) return;
    for (int i = 0; i < n; ++i) {
        rc_api_award_achievement_request_t params;
        rc_api_request_t api;
        PendingRequest *request = (PendingRequest *)calloc(1, sizeof *request);
        long long ago = now - e[i].when;
        if (!request) break;
        memset(&params, 0, sizeof params);
        params.username = me->username; params.api_token = me->token;
        params.achievement_id = e[i].id; params.hardcore = 0; params.game_hash = ra->hash;
        params.seconds_since_unlock = ago < 0 ? 0 : ago > 0x7FFFFFFF ? 0x7FFFFFFF : (uint32_t)ago;
        request->ra = ra; request->id = e[i].id;
        if (rc_api_init_award_achievement_request(&api, &params) == RC_OK) {
            server_call(&api, pending_awarded, request, ra->client);
            rc_api_destroy_request(&api);
        } else free(request);
    }
}

/* ---- achievement list for the UI ---------------------------------------- */
static void list_free(DynaRa *ra) {
    if (ra->list) rc_client_destroy_achievement_list(ra->list);
    free((void *)ra->items);
    ra->list = NULL; ra->items = NULL; ra->item_count = 0;
}

static void list_build(DynaRa *ra) {
    unsigned total = 0, k = 0;
    list_free(ra);
    if (!ra->loaded) return;
    ra->list = rc_client_create_achievement_list(ra->client, RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
                                                 RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
    if (!ra->list) return;
    for (uint32_t b = 0; b < ra->list->num_buckets; ++b) total += ra->list->buckets[b].num_achievements;
    ra->items = (const rc_client_achievement_t **)calloc(total ? total : 1, sizeof *ra->items);
    if (!ra->items) { list_free(ra); return; }
    for (uint32_t b = 0; b < ra->list->num_buckets; ++b)
        for (uint32_t i = 0; i < ra->list->buckets[b].num_achievements; ++i)
            ra->items[k++] = ra->list->buckets[b].achievements[i];
    ra->item_count = k;
}

static void badge_file(DynaRa *ra, const rc_client_achievement_t *a, int unlocked, char *out, size_t size) {
    char key[96];
    out[0] = 0;
    if (!a || !a->badge_name[0] || strpbrk(a->badge_name, "/\\.")) return;
    snprintf(key, sizeof key, "badges/%s%s.png", a->badge_name, unlocked ? "" : "_lock");
    if (cache_exists(ra, key)) cache_path(ra, key, out, size);
}

/* ---- rc_client events ---------------------------------------------------- */
static void on_event(const rc_client_event_t *event, rc_client_t *client) {
    DynaRa *ra = (DynaRa *)rc_client_get_userdata(client);
    switch (event->type) {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED: {
        char badge[1100];
        if (!event->achievement) break;
        if (!rc_client_get_spectator_mode_enabled(client)) {
            /* Unlocked here and now, network or not; the server hears later. */
            unlocked_add(ra, ra->game_id, event->achievement->id);
            pending_add(ra, event->achievement->id);
        }
        badge_file(ra, event->achievement, 1, badge, sizeof badge);
        push_notice(ra, event->achievement->title, event->achievement->description, badge);
        fprintf(stderr, "[retroachievements] unlocked %u: %s%s\n", (unsigned)event->achievement->id,
                event->achievement->title, ra->submit ? "" : " (not sent: submit=0)");
        list_build(ra);
        break;
    }
    case RC_CLIENT_EVENT_GAME_COMPLETED:
        push_notice(ra, "Set mastered", "Every achievement in this set is unlocked.", NULL);
        break;
    case RC_CLIENT_EVENT_SERVER_ERROR:
        if (event->server_error) set_status(ra, event->server_error->error_message);
        break;
    case RC_CLIENT_EVENT_DISCONNECTED:
        set_status(ra, "Offline: unlocks are kept and sent when the connection returns.");
        break;
    case RC_CLIENT_EVENT_RECONNECTED:
        set_status(ra, "Connection restored.");
        break;
    default:
        break;
    }
}

static void game_loaded(int result, const char *error, rc_client_t *client, void *userdata) {
    DynaRa *ra = (DynaRa *)userdata;
    const rc_client_game_t *game = rc_client_get_game_info(client);
    char text[300];
    ra->busy = 0;
    if (result != RC_OK) { set_status(ra, error); return; }
    ra->loaded = 1;
    if (game) ra->game_id = game->id;
    snprintf(text, sizeof text, "%s: set loaded%s%s", game && game->title ? game->title : "Game",
             ra->offline ? " offline (unlocks sync later)" : "",
             ra->submit ? "" : " (submit=0: unlocks are not sent)");
    set_status(ra, text);
    push_notice(ra, "RetroAchievements", text, NULL);
    list_build(ra);
    for (unsigned i = 0; i < ra->item_count; ++i) {
        fetch_badge(ra, ra->items[i]->badge_name, 0);
        fetch_badge(ra, ra->items[i]->badge_name, 1);
    }
    if (!ra->offline) pending_flush(ra);
}

static void load_game(DynaRa *ra) {
    if (!ra->enabled || !rc_client_get_user_info(ra->client) || !ra->hash[0] || ra->invalidated || ra->busy)
        return;
    ra->busy = 1;
    set_status(ra, "Loading the achievement set...");
    rc_client_begin_load_game(ra->client, ra->hash, game_loaded, ra);
}

static void logged_in(int result, const char *error, rc_client_t *client, void *userdata) {
    DynaRa *ra = (DynaRa *)userdata;
    const rc_client_user_t *user = rc_client_get_user_info(client);
    ra->busy = 0;
    if (result != RC_OK || !user) {
        if (result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN) forget_token(ra);
        set_status(ra, error ? error : "Sign-in failed");
        return;
    }
    if (ra->offline) {   /* signed in from the saved token: nothing to save */
        set_status(ra, "Offline: playing with the saved account and cached set.");
        load_game(ra);
        return;
    }
    snprintf(ra->username, sizeof ra->username, "%s", user->username);
    snprintf(ra->token, sizeof ra->token, "%s", user->token);
    set_status(ra, save_token(ra) ? "Signed in to RetroAchievements." :
                                    "Signed in; the token could not be saved.");
    load_game(ra);
}

/* ---- public API ---------------------------------------------------------- */
DynaRa *dyna_ra_create(const char *directory, DynaRaRead read, void *userdata) {
    DynaRa *ra = (DynaRa *)calloc(1, sizeof *ra);
    RaIni ini;
    if (!ra) return NULL;
    snprintf(ra->directory, sizeof ra->directory, "%s", directory && *directory ? directory : ".");
    ra->read = read; ra->userdata = userdata;
    ra->client = rc_client_create(read_memory, server_call);
    if (!ra->client) { free(ra); return NULL; }
    rc_client_set_userdata(ra->client, ra);
    rc_client_set_hardcore_enabled(ra->client, 0);
    rc_client_set_event_handler(ra->client, on_event);
    ini_read(ra, &ini);
    ra->enabled = ini.enabled;
    ra->submit = ini.submit;
    rc_client_set_spectator_mode_enabled(ra->client, !ra->submit);
    if (!ra->enabled) {
        set_status(ra, "Disabled (retroachievements.ini: enabled=1 to sign in).");
        SecureZeroMemory(&ini, sizeof ini);
        return ra;
    }
    read_token(ra);
    if (ini.username[0] && ini.password[0]) {
        /* First sign-in: exchange the password for a token, then remove it. */
        snprintf(ra->username, sizeof ra->username, "%s", ini.username);
        ra->busy = 1;
        set_status(ra, "Signing in...");
        rc_client_begin_login_with_password(ra->client, ini.username, ini.password, logged_in, ra);
        ini.password[0] = 0;
        ini_write(ra, &ini);
    } else if (ra->token[0]) {
        ra->busy = 1;
        set_status(ra, "Signing in...");
        rc_client_begin_login_with_token(ra->client, ra->username, ra->token, logged_in, ra);
    } else {
        set_status(ra, "Not signed in (retroachievements.ini: username= and password=).");
    }
    SecureZeroMemory(&ini, sizeof ini);
    return ra;
}

void dyna_ra_pump(DynaRa *ra, int evaluate) {
    DynaRaJob **link, *ready = NULL;
    int active = 0;
    if (!ra) return;
    for (link = &ra->jobs; *link;) {
        DynaRaJob *job = *link;
        if (SDL_AtomicGet(&job->done)) { *link = job->next; job->next = ready; ready = job; }
        else { if (job->thread) ++active; link = &job->next; }
    }
    while (ready) {
        DynaRaJob *job = ready;
        rc_api_server_response_t response;
        ready = ready->next;
        if (job->thread) SDL_WaitThread(job->thread, NULL);
        offline_fixup(ra, job);
        response.body = job->body ? job->body : "";
        response.body_length = job->body_size;
        response.http_status_code = job->status;
        job->callback(&response, job->callback_data);
        if (job->post) { SecureZeroMemory(job->post, strlen(job->post)); free(job->post); }
        if (job->body) { SecureZeroMemory(job->body, job->body_size); free(job->body); }
        free(job->content_type); free(job->url); free(job);
    }
    for (link = &ra->jobs; *link && active < 4; link = &(*link)->next) {
        DynaRaJob *job = *link;
        if (!job->thread && !SDL_AtomicGet(&job->done)) {
            job->thread = SDL_CreateThread(http_worker, "RA HTTPS", job);
            if (job->thread) ++active;
            else { job->status = RC_API_SERVER_RESPONSE_CLIENT_ERROR; SDL_AtomicSet(&job->done, 1); }
        }
    }
    if (evaluate && ra->enabled && ra->loaded && !ra->invalidated) rc_client_do_frame(ra->client);
    else rc_client_idle(ra->client);
}

void dyna_ra_destroy(DynaRa *ra) {
    if (!ra) return;
    ra->closing = 1;
    while (ra->jobs) {
        for (DynaRaJob *job = ra->jobs; job; job = job->next) {
            if (job->thread) { SDL_WaitThread(job->thread, NULL); job->thread = NULL; }
            else { job->status = RC_API_SERVER_RESPONSE_CLIENT_ERROR; SDL_AtomicSet(&job->done, 1); }
        }
        dyna_ra_pump(ra, 0);
    }
    list_free(ra);
    rc_client_destroy(ra->client);
    SecureZeroMemory(ra, sizeof *ra);
    free(ra);
}

void dyna_ra_set_rom(DynaRa *ra, const uint8_t *rom, size_t size) {
    rc_hash_iterator_t iterator;
    if (!ra) return;
    ra->hash[0] = 0;
    ra->loaded = 0;
    if (!rom || !size) return;
    rc_hash_initialize_iterator(&iterator, NULL, rom, size);
    if (!rc_hash_generate(ra->hash, RC_CONSOLE_MEGA_DRIVE, &iterator)) {
        ra->hash[0] = 0;
        set_status(ra, "Could not identify the ROM.");
    }
    rc_hash_destroy_iterator(&iterator);
    if (ra->hash[0]) fprintf(stderr, "[retroachievements] ROM hash %s\n", ra->hash);
    load_game(ra);
}

void dyna_ra_reset(DynaRa *ra) {
    if (ra && ra->loaded) rc_client_reset(ra->client);
}

void dyna_ra_invalidate(DynaRa *ra, const char *reason) {
    if (!ra || ra->invalidated) return;
    ra->invalidated = 1;
    list_free(ra);
    if (ra->loaded) rc_client_unload_game(ra->client);
    ra->loaded = 0;
    set_status(ra, reason);
}

int dyna_ra_active(const DynaRa *ra) { return ra && ra->loaded && !ra->invalidated; }
const char *dyna_ra_status(const DynaRa *ra) { return ra ? ra->status : "Unavailable"; }
const char *dyna_ra_hash(const DynaRa *ra) { return ra ? ra->hash : ""; }

unsigned dyna_ra_count(const DynaRa *ra) { return ra && ra->loaded && !ra->invalidated ? ra->item_count : 0; }

int dyna_ra_item(DynaRa *ra, unsigned index, DynaRaItem *out) {
    const rc_client_achievement_t *a;
    if (!ra || !out || index >= dyna_ra_count(ra)) return 0;
    a = ra->items[index];
    memset(out, 0, sizeof *out);
    out->title = a->title;
    out->description = a->description;
    out->points = a->points;
    out->unlocked = (a->unlocked & RC_CLIENT_ACHIEVEMENT_UNLOCKED_SOFTCORE) != 0;
    out->unlock_time = (long long)a->unlock_time;
    badge_file(ra, a, out->unlocked, out->badge_path, sizeof out->badge_path);
    return 1;
}

int dyna_ra_offline(const DynaRa *ra) { return ra && ra->offline; }

const char *dyna_ra_take_notice(DynaRa *ra, char *badge, size_t badge_size) {
    static char notice[512];
    if (badge && badge_size) badge[0] = 0;
    if (!ra || !ra->notice_count) return NULL;
    if (badge && badge_size) snprintf(badge, badge_size, "%s", ra->notice_badges[ra->notice_head]);
    memcpy(notice, ra->notices[ra->notice_head], sizeof notice);
    ra->notice_head = (ra->notice_head + 1) % 4;
    --ra->notice_count;
    return notice;
}
