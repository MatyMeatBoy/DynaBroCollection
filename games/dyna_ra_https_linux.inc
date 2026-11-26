/* RetroAchievements over HTTPS on Linux (included by dyna_ra.c), from
 * ReKHCoM's port/achievements/ra_https_linux.inc, ported to SDL2.
 *
 * OpenSSL (libssl.so.3, else 1.1) is opened at run time: no headers at build
 * time, and a system without it stays offline with the local cache. The
 * server certificate is always verified against a CA bundle (the package's
 * assets/ra/cacert.pem, else the system's) and its host name is checked;
 * verification cannot be turned off. HTTP/1.0 avoids chunked replies. */
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

typedef struct DynaSsl {
    int ready;
    void *(*TLS_client_method)(void);
    void *(*SSL_CTX_new)(const void *);
    void (*SSL_CTX_free)(void *);
    int (*SSL_CTX_load_verify_locations)(void *, const char *, const char *);
    int (*SSL_CTX_set_default_verify_paths)(void *);
    void (*SSL_CTX_set_verify)(void *, int, void *);
    void *(*SSL_new)(void *);
    void (*SSL_free)(void *);
    int (*SSL_set_fd)(void *, int);
    long (*SSL_ctrl)(void *, int, long, void *);
    int (*SSL_set1_host)(void *, const char *);
    int (*SSL_connect)(void *);
    int (*SSL_read)(void *, void *, int);
    int (*SSL_write)(void *, const void *, int);
    int (*SSL_shutdown)(void *);
    long (*SSL_get_verify_result)(const void *);
} DynaSsl;

static DynaSsl s_ssl;
static SDL_atomic_t s_ssl_state; /* 0 untried, 1 loading, 2 done */

static void ssl_load(void) {
    static const char *const names[] = {"libssl.so.3", "libssl.so.1.1", "libssl.so"};
    void *lib = NULL;
    if (SDL_AtomicGet(&s_ssl_state) == 2) return;
    if (!SDL_AtomicCAS(&s_ssl_state, 0, 1)) {
        while (SDL_AtomicGet(&s_ssl_state) != 2) SDL_Delay(1);
        return;
    }
    for (size_t i = 0; i < sizeof names / sizeof names[0] && !lib; ++i)
        lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
#define SSL_SYM(name) (*(void **)&s_ssl.name = lib ? dlsym(lib, #name) : NULL, s_ssl.name != NULL)
    s_ssl.ready = lib && SSL_SYM(TLS_client_method) && SSL_SYM(SSL_CTX_new) && SSL_SYM(SSL_CTX_free) &&
        SSL_SYM(SSL_CTX_load_verify_locations) && SSL_SYM(SSL_CTX_set_default_verify_paths) &&
        SSL_SYM(SSL_CTX_set_verify) && SSL_SYM(SSL_new) && SSL_SYM(SSL_free) && SSL_SYM(SSL_set_fd) &&
        SSL_SYM(SSL_ctrl) && SSL_SYM(SSL_set1_host) && SSL_SYM(SSL_connect) && SSL_SYM(SSL_read) &&
        SSL_SYM(SSL_write) && SSL_SYM(SSL_shutdown) && SSL_SYM(SSL_get_verify_result);
#undef SSL_SYM
    SDL_AtomicSet(&s_ssl_state, 2);
}

static int https_available(void) { ssl_load(); return s_ssl.ready; }

static int net_connect(const char *host, const char *port) {
    struct addrinfo hints, *list = NULL, *a;
    int fd = -1;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &list) != 0) return -1;
    for (a = list; a && fd < 0; a = a->ai_next) {
        struct pollfd p;
        struct timeval tv = {10, 0};
        int flags, error = 0;
        socklen_t length = sizeof error;
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        flags = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        if (connect(fd, a->ai_addr, a->ai_addrlen) != 0 && errno != EINPROGRESS) { close(fd); fd = -1; continue; }
        p.fd = fd; p.events = POLLOUT; p.revents = 0;
        if (poll(&p, 1, 8000) != 1 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error) {
            close(fd); fd = -1; continue;
        }
        fcntl(fd, F_SETFL, flags);
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
    freeaddrinfo(list);
    return fd;
}

static int load_certificates(void *ctx) {
    static const char *const bundles[] = {
        "assets/ra/cacert.pem", "/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/cert.pem", "/etc/ssl/ca-bundle.pem"};
    for (size_t i = 0; i < sizeof bundles / sizeof bundles[0]; ++i)
        if (access(bundles[i], R_OK) == 0 && s_ssl.SSL_CTX_load_verify_locations(ctx, bundles[i], NULL) == 1)
            return 1;
    return s_ssl.SSL_CTX_set_default_verify_paths(ctx) == 1;
}

static void https_linux(DynaRaJob *job) {
    char host[256], port[8] = "443", *request = NULL, *body = NULL;
    const char *rest, *path, *colon;
    void *ctx = NULL, *ssl = NULL;
    size_t host_len, post_len = job->post ? strlen(job->post) : 0, request_len, size = 0, capacity = 0;
    int fd = -1, n;
    job->status = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
    if (!https_available() || !job->url || strncmp(job->url, "https://", 8) != 0) return;
    rest = job->url + 8;
    path = strchr(rest, '/');
    if (!path) path = "/";
    colon = memchr(rest, ':', (size_t)(path - rest));
    host_len = (size_t)((colon ? colon : path) - rest);
    if (!host_len || host_len >= sizeof host) return;
    memcpy(host, rest, host_len);
    host[host_len] = 0;
    /* Only the RetroAchievements service; credentials never go elsewhere. */
    if (strcmp(host, "retroachievements.org") && strcmp(host, "media.retroachievements.org") &&
        strcmp(host, "static.retroachievements.org")) return;
    if (colon) snprintf(port, sizeof port, "%.*s", (int)(path - colon - 1), colon + 1);
    request_len = strlen(path) + strlen(host) + post_len + 512;
    request = (char *)malloc(request_len);
    if (!request) return;
    n = snprintf(request, request_len,
                 "%s %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: DynaBroCollection rcheevos/12.5\r\nAccept: */*\r\n"
                 "%s%s%sContent-Length: %u\r\nConnection: close\r\n\r\n",
                 job->post ? "POST" : "GET", path, host,
                 job->content_type ? "Content-Type: " : "", job->content_type ? job->content_type : "",
                 job->content_type ? "\r\n" : "", (unsigned)post_len);
    if (n < 0 || (size_t)n + post_len >= request_len) goto done;
    if (post_len) memcpy(request + n, job->post, post_len);
    request_len = (size_t)n + post_len;
    if ((fd = net_connect(host, port)) < 0) goto done;
    if (!(ctx = s_ssl.SSL_CTX_new(s_ssl.TLS_client_method())) || !load_certificates(ctx)) goto done;
    s_ssl.SSL_CTX_set_verify(ctx, 1 /* SSL_VERIFY_PEER */, NULL);
    if (!(ssl = s_ssl.SSL_new(ctx)) || s_ssl.SSL_set_fd(ssl, fd) != 1 ||
        s_ssl.SSL_ctrl(ssl, 55 /* SSL_CTRL_SET_TLSEXT_HOSTNAME */, 0, host) != 1 ||
        s_ssl.SSL_set1_host(ssl, host) != 1 || s_ssl.SSL_connect(ssl) != 1 ||
        s_ssl.SSL_get_verify_result(ssl) != 0 /* X509_V_OK */)
        goto done;
    for (size_t sent = 0; sent < request_len;) {
        size_t chunk = request_len - sent > 16384 ? 16384 : request_len - sent;
        int w = s_ssl.SSL_write(ssl, request + sent, (int)chunk);
        if (w <= 0) goto done;
        sent += (size_t)w;
    }
    for (;;) {
        if (size + 4096 + 1 > capacity) {
            char *grown;
            if (capacity >= (8u << 20)) goto done;
            capacity = capacity ? capacity * 2 : 16384;
            if (!(grown = (char *)realloc(body, capacity))) goto done;
            body = grown;
        }
        n = s_ssl.SSL_read(ssl, body + size, 4096);
        if (n <= 0) break;
        size += (size_t)n;
    }
    if (body && size > 12 && !strncmp(body, "HTTP/1.", 7)) {
        char *end;
        body[size] = 0;
        end = strstr(body, "\r\n\r\n");
        if (end) {
            int status = atoi(body + 9);
            size_t header = (size_t)(end + 4 - body);
            job->body_size = size - header;
            job->body = (char *)malloc(job->body_size + 1);
            if (job->body) {
                memcpy(job->body, end + 4, job->body_size);
                job->body[job->body_size] = 0;
                job->status = status;
            }
        }
    }
done:
    if (ssl) { s_ssl.SSL_shutdown(ssl); s_ssl.SSL_free(ssl); }
    if (ctx) s_ssl.SSL_CTX_free(ctx);
    if (fd >= 0) close(fd);
    if (body) { SecureZeroMemory(body, capacity); free(body); }
    if (request) { SecureZeroMemory(request, request_len); free(request); }
}
