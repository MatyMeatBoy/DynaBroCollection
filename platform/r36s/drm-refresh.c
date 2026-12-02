/* drm-refresh: set the active KMS mode's refresh by stretching the vertical
 * front porch (pixel clock and horizontal timing unchanged), or restore a
 * saved mode. For panels such as the R36H DSI (640x480p77) where a 59.92 Hz
 * game judders against the native refresh. No libdrm: raw ioctls only.
 *
 *   drm-refresh set <hz> <state-file>   save current mode, apply <hz>
 *   drm-refresh restore <state-file>    reapply the saved mode
 *   drm-refresh show
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>

static int fd = -1;

static int find_output(uint32_t *conn_out, uint32_t *crtc_out)
{
    struct drm_mode_card_res res = {0};
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) return -1;
    uint32_t conns[16], crtcs[16], encs[16];
    if (res.count_connectors > 16 || res.count_crtcs > 16 || res.count_encoders > 16) return -1;
    struct drm_mode_card_res r2 = {0};
    r2.connector_id_ptr = (uintptr_t)conns; r2.count_connectors = res.count_connectors;
    r2.crtc_id_ptr = (uintptr_t)crtcs; r2.count_crtcs = res.count_crtcs;
    r2.encoder_id_ptr = (uintptr_t)encs; r2.count_encoders = res.count_encoders;
    if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r2)) return -1;
    for (uint32_t i = 0; i < r2.count_connectors; i++) {
        struct drm_mode_get_connector c = {0};
        c.connector_id = conns[i];
        if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;
        if (c.connection != 1 || !c.encoder_id) continue;
        struct drm_mode_get_encoder e = {0};
        e.encoder_id = c.encoder_id;
        if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &e) || !e.crtc_id) continue;
        *conn_out = conns[i]; *crtc_out = e.crtc_id;
        return 0;
    }
    return -1;
}

static void print_mode(const char *tag, const struct drm_mode_modeinfo *m)
{
    double hz = (double)m->clock * 1000.0 / ((double)m->htotal * m->vtotal);
    printf("%s %s clock=%u h=%u/%u/%u/%u v=%u/%u/%u/%u %.3f Hz\n", tag, m->name, m->clock,
           m->hdisplay, m->hsync_start, m->hsync_end, m->htotal,
           m->vdisplay, m->vsync_start, m->vsync_end, m->vtotal, hz);
}

static int apply(uint32_t conn, uint32_t crtc_id, uint32_t fb, struct drm_mode_modeinfo *m)
{
    struct drm_mode_crtc s = {0};
    s.crtc_id = crtc_id; s.fb_id = fb; s.mode_valid = 1; s.mode = *m;
    s.set_connectors_ptr = (uintptr_t)&conn; s.count_connectors = 1;
    if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &s)) { perror("SETCRTC"); return -1; }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror("card0"); return 3; }
    (void)ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
    uint32_t conn, crtc_id;
    if (find_output(&conn, &crtc_id)) { fprintf(stderr, "no active output\n"); return 4; }
    struct drm_mode_crtc cur = {0};
    cur.crtc_id = crtc_id;
    if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &cur) || !cur.mode_valid) { fprintf(stderr, "no crtc mode\n"); return 4; }
    print_mode("current", &cur.mode);
    if (!strcmp(argv[1], "show")) return 0;

    if (!strcmp(argv[1], "set") && argc == 4) {
        double hz = atof(argv[2]);
        if (hz < 30 || hz > 120) return 2;
        struct drm_mode_modeinfo m = cur.mode;
        FILE *f = fopen(argv[3], "wbx");          /* never overwrite an unrestored save */
        if (f) { fwrite(&cur.mode, sizeof cur.mode, 1, f); fclose(f); }
        else if (errno != EEXIST) { perror("state"); return 5; }
        else {                                     /* stale save: base the change on it */
            f = fopen(argv[3], "rb");
            if (!f || fread(&m, sizeof m, 1, f) != 1) { fprintf(stderr, "bad state\n"); return 5; }
            fclose(f);
        }
        /* Prefer a mode the panel itself lists (same size, nearest refresh). */
        {
            struct drm_mode_modeinfo modes[32];
            struct drm_mode_get_connector c = {0};
            c.connector_id = conn;
            if (!ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) && c.count_modes && c.count_modes <= 32) {
                uint32_t n = c.count_modes;
                memset(&c, 0, sizeof c);
                c.connector_id = conn; c.count_modes = n; c.modes_ptr = (uintptr_t)modes;
                if (!ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) && c.count_modes == n) {
                    int best = -1; double bd = 1.0;   /* within 1 Hz */
                    for (uint32_t i = 0; i < n; i++) {
                        if (modes[i].hdisplay != m.hdisplay || modes[i].vdisplay != m.vdisplay) continue;
                        double r = (double)modes[i].clock * 1000.0 / ((double)modes[i].htotal * modes[i].vtotal);
                        double dd = r > hz ? r - hz : hz - r;
                        if (dd < bd) { bd = dd; best = (int)i; }
                    }
                    if (best >= 0) {
                        print_mode("listed", &modes[best]);
                        return apply(conn, crtc_id, cur.fb_id, &modes[best]) ? 7 : 0;
                    }
                }
            }
        }
        uint32_t vt = (uint32_t)((double)m.clock * 1000.0 / ((double)m.htotal * hz) + 0.5);
        if (vt < m.vtotal) { fprintf(stderr, "refresh above native; unchanged\n"); return 6; }
        if (vt > m.vtotal * 2) { fprintf(stderr, "stretch too large\n"); return 6; }
        uint32_t d = vt - m.vtotal;
        m.vsync_start += d; m.vsync_end += d; m.vtotal = vt;
        m.vrefresh = (uint32_t)(hz + 0.5);
        snprintf(m.name, sizeof m.name, "%ux%u@%u", m.hdisplay, m.vdisplay, m.vrefresh);
        print_mode("new", &m);
        return apply(conn, crtc_id, cur.fb_id, &m) ? 7 : 0;
    }
    if (!strcmp(argv[1], "restore") && argc == 3) {
        struct drm_mode_modeinfo m;
        FILE *f = fopen(argv[2], "rb");
        if (!f) return 0;                          /* nothing saved */
        if (fread(&m, sizeof m, 1, f) != 1) { fclose(f); return 5; }
        fclose(f);
        print_mode("restore", &m);
        if (apply(conn, crtc_id, cur.fb_id, &m)) return 7;
        unlink(argv[2]);
        return 0;
    }
    return 2;
}
