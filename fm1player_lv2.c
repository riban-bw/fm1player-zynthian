/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Ronald Summers and contributors */
/* FM1Player: an LV2 instrument that plays FM-1 firmware cores (*.fm1core, the loadable modules of FM1VST,
 * https://github.com/Quixotic7/FM1VST, core-api/fm1core.h: ABI 5 / 6) on Zynthian (Debian trixie, aarch64) or any
 * LV2 host. One plugin, many firmwares: the "Firmware" port picks which core is loaded.
 *
 * It does what FM1VST's engine does (engine/device.cpp), without JUCE: the device clock one millisecond at a time
 * (tick; a UI frame every 15 ms, else idle; the 128-frame audio blocks that have fallen due at 44.1 kHz), all on ONE
 * worker thread, as the core contract requires. Everything the host sends (MIDI, knobs, buttons) goes through a
 * lock-free queue; the audio comes back through a ring (the clock is paced by it, so a slow UI frame is absorbed by
 * the ring and does not become an xrun); each new screen is published to /dev/shm/fm1player_<pid> for the widget; the
 * firmware's flash image (its saved sounds and settings) is kept per core in ~/.fm1player/<id>/flash.bin.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <lv2/core/lv2.h>
#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/urid/urid.h>
#include <lv2/midi/midi.h>
#include "fm1core.h"

#define FP_URI "urn:fm1player:lv2"
#define FP_MAXCORES 64

/* ------------------------------------------------------------------ ports --- */
enum {
    P_MIDI = 0, P_OUT_L, P_OUT_R,
    C_LEVEL,                                            /* the MASTER pot, 0..1 */
    C_FIRMWARE,                                         /* which core: index into the sorted list of *.fm1core files */
    C_NOTES,                                            /* 0: MIDI goes to the firmware's own MIDI input; 1: notes 53..79 are the panel's keys */
    C_ENC0,                                             /* 7 endless knobs, as relative ports: SELECT K1..K4 ALGORITHM PRESETS (fp_enc_role maps them) */
    C_BTN0 = C_ENC0 + 7,                                /* 14 buttons, a rising edge presses */
    FP_NPORT = C_BTN0 + FM1P_NB
};
#define FP_NCTL (FP_NPORT - C_LEVEL)
static const uint8_t fp_enc_role[7] = {FM1P_E_SELECT, FM1P_E_K1, FM1P_E_K2, FM1P_E_K3, FM1P_E_K4, FM1P_E_ALGO, FM1P_E_PRESETS};

/* ---------------------------------------------------- host -> worker queue --- */
typedef struct { uint8_t kind; uint8_t a; int32_t v; } fp_cmd_t;
enum { K_MIDI, K_ENC, K_BTN, K_MASTER, K_KEY, K_ALLOFF };
#define CQ 1024u
static fp_cmd_t fp_q[CQ];
static uint32_t fp_qw, fp_qr;                            /* single producer (audio), single consumer (worker) */
static void fp_push(uint8_t kind, uint8_t a, int32_t v)
{
    uint32_t w = __atomic_load_n(&fp_qw, __ATOMIC_RELAXED), r = __atomic_load_n(&fp_qr, __ATOMIC_ACQUIRE);
    if (w - r >= CQ)
        return;                                          /* full: drop (never block the audio thread) */
    fp_q[w % CQ].kind = kind;
    fp_q[w % CQ].a = a;
    fp_q[w % CQ].v = v;
    __atomic_store_n(&fp_qw, w + 1u, __ATOMIC_RELEASE);
}

/* ------------------------------------------------------------- audio ring --- */
#define AR 8192u
#define AR_TARGET 1536u                                  /* frames kept ahead (35 ms) */
static float fp_ar_l[AR], fp_ar_r[AR];
static uint32_t fp_aw, fp_ar;                            /* worker writes, audio reads */
static volatile uint32_t fp_underruns;
static volatile int fp_stop;
static pthread_t fp_thr;
static int fp_run_flag, fp_instances;
static volatile int fp_want = -1;                        /* the Firmware port's value (audio -> worker), -1: not yet */

/* ------------------------------------------------------------ core list --- */
static char fp_cores_dir[600];
static char fp_core_file[FP_MAXCORES][700];
static char fp_core_id[FP_MAXCORES][64];
static int fp_ncores;
static volatile int fp_loaded = -1;                      /* index of the core running (worker), for the debug hook */
static volatile int fp_booted;
static volatile uint32_t fp_dev_ms;

static int fp_cmp(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }
static void fp_scan(const char *bundle)
{
    const char *env = getenv("FM1_CORES"), *home = getenv("HOME");
    char cand[3][600];
    char names[FP_MAXCORES][64];
    int i, n = 0;
    snprintf(cand[0], sizeof cand[0], "%s", env && *env ? env : "");
    snprintf(cand[1], sizeof cand[1], "%s/cores", bundle ? bundle : ".");
    snprintf(cand[2], sizeof cand[2], "%s/.fm1player/cores", home && *home ? home : "/tmp");
    fp_ncores = 0;
    fp_cores_dir[0] = 0;
    for (i = 0; i < 3 && !fp_ncores; i++) {              /* the first directory that holds any core */
        DIR *d;
        struct dirent *e;
        if (!cand[i][0] || !(d = opendir(cand[i])))
            continue;
        n = 0;
        while ((e = readdir(d)) && n < FP_MAXCORES) {
            size_t l = strlen(e->d_name), s = strlen(FM1CORE_SUFFIX);
            if (l > s && l - s < 64 && !strcmp(e->d_name + l - s, FM1CORE_SUFFIX)) {
                memcpy(names[n], e->d_name, l - s);
                names[n][l - s] = 0;
                n++;
            }
        }
        closedir(d);
        if (n) {
            qsort(names, (size_t)n, sizeof names[0], fp_cmp);
            snprintf(fp_cores_dir, sizeof fp_cores_dir, "%s", cand[i]);
            for (int k = 0; k < n; k++) {
                snprintf(fp_core_id[k], sizeof fp_core_id[k], "%s", names[k]);
                snprintf(fp_core_file[k], sizeof fp_core_file[k], "%s/%s%s", fp_cores_dir, names[k], FM1CORE_SUFFIX);
            }
            fp_ncores = n;
        }
    }
}

/* -------------------------------------------------------- shared-memory screen --- */
#define SHM_MAGIC 0x31504D46u                            /* "FMP1" little endian */
#define SHM_HDR 32u
#define SHM_SIZE (SHM_HDR + 240u * 240u * 3u)
static uint8_t *fp_shm;
static char fp_shm_path[64];

static void fp_shm_open(void)
{
    int fd;
    snprintf(fp_shm_path, sizeof fp_shm_path, "/dev/shm/fm1player_%d", (int)getpid());
    fd = open(fp_shm_path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return;
    if (ftruncate(fd, SHM_SIZE) == 0) {
        void *m = mmap(0, SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (m != MAP_FAILED) {
            uint32_t *h = (uint32_t *)m;
            memset(m, 0, SHM_SIZE);
            h[0] = SHM_MAGIC;
            h[1] = 1;
            ((uint16_t *)m)[6] = 240;
            ((uint16_t *)m)[7] = 240;
            h[4] = 1;                                    /* format 1 = RGB888 */
            fp_shm = (uint8_t *)m;
        }
    }
    close(fd);
}

static void fp_publish(const fm1core_t *c, uint32_t now_ms, int force)
{
    static uint16_t prev[240 * 240];
    static uint32_t last_ms;
    uint32_t seq, i;
    uint8_t *o;
    volatile uint32_t *sq;
    if (!fp_shm)
        return;
    if (!force && !memcmp(prev, c->panel->lcd, sizeof prev) && now_ms - last_ms < 1000u)
        return;                                          /* unchanged (a heartbeat each second of device time) */
    memcpy(prev, c->panel->lcd, sizeof prev);
    last_ms = now_ms;
    sq = (volatile uint32_t *)(fp_shm + 8);
    seq = *sq;
    __atomic_store_n(sq, seq | 1u, __ATOMIC_RELEASE);    /* odd: writing */
    o = fp_shm + SHM_HDR;
    for (i = 0; i < 240u * 240u; i++) {
        uint16_t p = (uint16_t)((prev[i] >> 8) | (prev[i] << 8));   /* RGB565 as sent: big-endian */
        uint32_t r = (p >> 11) & 31u, g = (p >> 5) & 63u, b = p & 31u;
        *o++ = (uint8_t)((r << 3) | (r >> 2));
        *o++ = (uint8_t)((g << 2) | (g >> 4));
        *o++ = (uint8_t)((b << 3) | (b >> 2));
    }
    __atomic_store_n(sq, (seq | 1u) + 1u, __ATOMIC_RELEASE);
}

/* ---------------------------------------------------------------- the flash --- */
static void fp_flash_path(const char *id, char *out, size_t n)
{
    const char *d = getenv("FM1_DATA"), *h = getenv("HOME");
    char dir[480];
    if (d && *d)
        snprintf(dir, sizeof dir, "%s", d);
    else
        snprintf(dir, sizeof dir, "%s/.fm1player", h && *h ? h : "/tmp");
    mkdir(dir, 0755);
    snprintf(out, n, "%s/%s", dir, id);
    mkdir(out, 0755);
    snprintf(out + strlen(out), n - strlen(out), "/flash.bin");
}
static void fp_flash_save(const fm1core_t *c, const char *path)
{
    char tmp[800];
    FILE *f;
    uint8_t *fl = c->flash ? c->flash() : 0;
    if (!fl)
        return;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "wb");
    if (!f)
        return;
    if (fwrite(fl, 1, c->flash_size, f) == c->flash_size && fclose(f) == 0)
        rename(tmp, path);
    else
        unlink(tmp);
}

/* ------------------------------------------------------------------ worker --- */
typedef struct {
    void *dl;
    const fm1core_t *c;
    char flash_path[800];
    uint32_t ms, last_frame;                             /* the device clock (Device::run_ms) */
    uint64_t frames_done;
    uint32_t keys_held;                                  /* panel keys held through the Notes port's mode 1 */
    uint32_t btn_held, btn_release[FM1P_NB];
    uint32_t saved_dirty;
} fp_dev_t;

static int fp_master = 716;                              /* the last Level, re-applied to each core as it boots */

static void fp_dev_close(fp_dev_t *d)
{
    if (d->c) {
        if (d->c->flash_sync)
            d->c->flash_sync();
        if (d->c->shutdown)
            d->c->shutdown();                            /* (the flash as the emulator's exit would leave it) */
        if (d->c->flash_dirty && d->c->flash_dirty() != d->saved_dirty)
            fp_flash_save(d->c, d->flash_path);
    }
    if (d->dl)
        dlclose(d->dl);
    memset(d, 0, sizeof *d);
    fp_loaded = -1;
}

static int fp_dev_open(fp_dev_t *d, int idx)
{
    fm1core_get_fn get;
    FILE *f;
    memset(d, 0, sizeof *d);
    if (idx < 0 || idx >= fp_ncores)
        return 0;
    d->dl = dlopen(fp_core_file[idx], RTLD_NOW | RTLD_LOCAL);
    if (!d->dl) {
        fprintf(stderr, "fm1player: %s\n", dlerror());
        return 0;
    }
    get = (fm1core_get_fn)dlsym(d->dl, FM1CORE_SYMBOL);
    d->c = get ? get(FM1CORE_ABI) : 0;
    if (!d->c && get)
        d->c = get(FM1CORE_ABI_MIN);                     /* (a core of the older ABI: the descriptor's prefix) */
    if (!d->c || d->c->abi_version < FM1CORE_ABI_MIN || d->c->abi_version > FM1CORE_ABI) {
        fprintf(stderr, "fm1player: %s: not an FM-1 core of ABI %u..%u\n", fp_core_file[idx], FM1CORE_ABI_MIN, FM1CORE_ABI);
        dlclose(d->dl);
        memset(d, 0, sizeof *d);
        return 0;
    }
    fp_flash_path(fp_core_id[idx], d->flash_path, sizeof d->flash_path);
    f = fopen(d->flash_path, "rb");                      /* stage the saved flash (none: a fresh, erased one) */
    {
        uint8_t *buf = f ? (uint8_t *)malloc(d->c->flash_size) : 0;
        size_t n = f && buf ? fread(buf, 1, d->c->flash_size, f) : 0;
        if (f)
            fclose(f);
        d->c->flash_stage(buf, (uint32_t)n);
        free(buf);
    }
    d->c->options(FM1CORE_FLASH_STAGED, 0, 0, 1);
    if (d->c->boot_options)
        d->c->boot_options(-1, 0, -1);
    d->c->panel->ready = 2;                              /* simulated time, before init */
    d->c->panel->master = fp_master;
    d->c->init(0);
    d->saved_dirty = d->c->flash_dirty ? d->c->flash_dirty() : 0;
    fp_loaded = idx;
    return 1;
}

static void fp_do(fp_dev_t *d, const fp_cmd_t *c)
{
    fm1panel_t *p = d->c->panel;
    switch (c->kind) {
    case K_MIDI:
        d->c->midi_in((uint32_t)c->v);
        break;
    case K_ENC:
        if (c->a < FM1P_NE - 1)
            p->enc[p->enc_id[c->a]] += c->v * p->enc_dir[c->a];
        break;
    case K_BTN:
        if (c->a < FM1P_NB) {
            uint32_t m = 1u << p->btn_id[c->a];
            p->buttons_tap |= m & ~p->buttons;
            d->btn_held |= 1u << c->a;
            d->btn_release[c->a] = d->ms + 60u;
            p->buttons |= m;
        }
        break;
    case K_MASTER:
        fp_master = c->v;
        p->master = c->v;
        break;
    case K_KEY:                                          /* a = key 0..26, v: 0 off, 1..127 velocity */
        if (c->a < FM1P_NKEY) {
            uint32_t bit = 1u << c->a;
            if (c->v) {
                p->key_vel[c->a] = (uint8_t)c->v;
                p->keys_tap |= bit & ~p->keys;
                d->keys_held |= bit;
            } else {
                d->keys_held &= ~bit;
            }
            p->keys = d->keys_held;
        }
        break;
    case K_ALLOFF:
        d->keys_held = 0;
        p->keys = 0;
        break;
    }
}

static void fp_run_ms(fp_dev_t *d)                       /* engine/device.cpp Device::run_ms */
{
    const fm1core_t *c = d->c;
    const uint32_t ms = d->ms++;
    int frame;
    c->tick(ms);
    frame = ms == 0 || ms - d->last_frame >= 15u;
    if (frame) {
        d->last_frame = ms;
        c->frame();
    } else {
        c->idle();
    }
    while (d->frames_done + FM1P_BLOCK <= (uint64_t)ms * FM1P_FS / 1000u) {
        int16_t blk[FM1P_BLOCK * 2];
        uint32_t k;
        c->audio(blk, FM1P_BLOCK);
        for (k = 0; k < FM1P_BLOCK; k++) {
            uint32_t i = fp_aw % AR;
            fp_ar_l[i] = (float)blk[2 * k] * (1.0f / 32768.0f);
            fp_ar_r[i] = (float)blk[2 * k + 1] * (1.0f / 32768.0f);
            __atomic_store_n(&fp_aw, fp_aw + 1u, __ATOMIC_RELEASE);
        }
        d->frames_done += FM1P_BLOCK;
    }
}

static void *fp_worker(void *arg)
{
    fp_dev_t d;
    uint32_t last_pub = 0, last_chk = 0;
    int cur = -1;
    struct timespec nx;
    (void)arg;
    memset(&d, 0, sizeof d);
    while (!fp_stop) {
        uint32_t fill = __atomic_load_n(&fp_aw, __ATOMIC_RELAXED) - __atomic_load_n(&fp_ar, __ATOMIC_ACQUIRE);
        int want = fp_want;
        if (want >= fp_ncores)
            want = fp_ncores - 1;
        if (want >= 0 && (want != cur || (d.c && d.c->halted && d.c->halted()))) {
            fp_dev_close(&d);                            /* (a halted firmware rebooted itself: power it on again) */
            fp_booted = 0;
            cur = want;                                  /* a core that fails to load is not retried until the port changes */
            if (fp_dev_open(&d, want)) {
                fp_booted = 1;
                last_pub = last_chk = 0;
            }
        }
        if (d.c && fill < AR_TARGET) {
            uint32_t i;
            while (__atomic_load_n(&fp_qr, __ATOMIC_RELAXED) != __atomic_load_n(&fp_qw, __ATOMIC_ACQUIRE)) {
                uint32_t r = __atomic_load_n(&fp_qr, __ATOMIC_RELAXED);
                fp_do(&d, &fp_q[r % CQ]);
                __atomic_store_n(&fp_qr, r + 1u, __ATOMIC_RELEASE);
            }
            if (d.btn_held) {
                for (i = 0; i < FM1P_NB; i++)
                    if ((d.btn_held >> i & 1u) && (int32_t)(d.ms - d.btn_release[i]) >= 0) {
                        d.btn_held &= ~(1u << i);
                        d.c->panel->buttons &= ~(1u << d.c->panel->btn_id[i]);
                    }
            }
            fp_run_ms(&d);
            fp_dev_ms = d.ms;
            if (d.ms - last_pub >= 16u) {
                last_pub = d.ms;
                fp_publish(d.c, d.ms, 0);
            }
            if (d.ms - last_chk >= 2000u) {              /* sounds / settings the firmware saved: keep them */
                last_chk = d.ms;
                if (d.c->flash_dirty && d.c->flash_dirty() != d.saved_dirty) {
                    d.saved_dirty = d.c->flash_dirty();
                    fp_flash_save(d.c, d.flash_path);
                }
            }
            continue;
        }
        clock_gettime(CLOCK_MONOTONIC, &nx);
        nx.tv_nsec += 1000000L;
        if (nx.tv_nsec >= 1000000000L) {
            nx.tv_nsec -= 1000000000L;
            nx.tv_sec++;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &nx, 0);
    }
    fp_dev_close(&d);
    return 0;
}

/* ------------------------------------------------------------------- audio --- */
#define FP_TRIM 2.0f                                     /* +6 dB: the device's line level sits low next to Zynthian's other synths */
typedef struct {
    LV2_URID_Map *map;
    LV2_URID midi_ev;
    const LV2_Atom_Sequence *in;
    float *out[2];
    const float *cp[FP_NCTL];
    float last[FP_NCTL];
    int have_last;
    double ratio;                                        /* source frames per output frame (44100 / host rate) */
    double t;
    float pl, pr, nl, nr;
    int primed;
    char bundle[600];
} fp_t;

static void fp_pull(float *l, float *r)
{
    uint32_t rd = __atomic_load_n(&fp_ar, __ATOMIC_RELAXED), wr = __atomic_load_n(&fp_aw, __ATOMIC_ACQUIRE);
    if (wr == rd) {
        *l = *r = 0.0f;
        fp_underruns++;
        return;
    }
    *l = fp_ar_l[rd % AR] * FP_TRIM;
    *r = fp_ar_r[rd % AR] * FP_TRIM;
    __atomic_store_n(&fp_ar, rd + 1u, __ATOMIC_RELEASE);
}

static void fp_midi(fp_t *z, const uint8_t *m, uint32_t sz)
{
    uint32_t st, d1, d2, cin;
    int notes_as_keys = z->cp[C_NOTES - C_LEVEL] && *z->cp[C_NOTES - C_LEVEL] >= 0.5f;
    if (sz < 1 || m[0] < 0x80u || m[0] >= 0xF0u)
        return;                                          /* channel messages only (SysEx / clock are not passed) */
    st = m[0];
    d1 = sz > 1 ? m[1] & 0x7Fu : 0;
    d2 = sz > 2 ? m[2] & 0x7Fu : 0;
    cin = st >> 4;
    if ((st & 0xF0u) == 0xB0u && (d1 == 123u || d1 == 120u))
        fp_push(K_ALLOFF, 0, 0);
    if (notes_as_keys && ((st & 0xF0u) == 0x90u || (st & 0xF0u) == 0x80u)) {
        if (d1 >= FM1P_NOTE0 && d1 < FM1P_NOTE0 + FM1P_NKEY)
            fp_push(K_KEY, (uint8_t)(d1 - FM1P_NOTE0), (st & 0xF0u) == 0x90u && d2 ? (int32_t)d2 : 0);
        return;
    }
    if (cin == 0xC || cin == 0xD)
        d2 = 0;
    fp_push(K_MIDI, 0, (int32_t)(cin | st << 8 | d1 << 16 | d2 << 24));
}

static LV2_Handle fp_instantiate(const LV2_Descriptor *d, double rate, const char *bundle, const LV2_Feature *const *f)
{
    fp_t *z;
    int i;
    (void)d;
    if (fp_instances) {
        fprintf(stderr, "fm1player: one instance per process (a core's state is static)\n");
        return 0;
    }
    z = (fp_t *)calloc(1, sizeof *z);
    if (!z)
        return 0;
    for (i = 0; f && f[i]; i++)
        if (!strcmp(f[i]->URI, LV2_URID__map))
            z->map = (LV2_URID_Map *)f[i]->data;
    if (!z->map) {
        fprintf(stderr, "fm1player: the host gives no urid:map\n");
        free(z);
        return 0;
    }
    snprintf(z->bundle, sizeof z->bundle, "%s", bundle ? bundle : ".");
    fp_scan(z->bundle);
    if (!fp_ncores)
        fprintf(stderr, "fm1player: no *.fm1core in $FM1_CORES, %s/cores or ~/.fm1player/cores: silent\n", z->bundle);
    z->midi_ev = z->map->map(z->map->handle, LV2_MIDI__MidiEvent);
    z->ratio = 44100.0 / (rate > 1000.0 ? rate : 44100.0);
    fp_instances = 1;
    fp_want = -1;
    fp_shm_open();
    return z;
}
static void fp_connect(LV2_Handle h, uint32_t port, void *data)
{
    fp_t *z = (fp_t *)h;
    if (port == P_MIDI)
        z->in = (const LV2_Atom_Sequence *)data;
    else if (port == P_OUT_L)
        z->out[0] = (float *)data;
    else if (port == P_OUT_R)
        z->out[1] = (float *)data;
    else if (port >= C_LEVEL && port < FP_NPORT)
        z->cp[port - C_LEVEL] = (const float *)data;
}
static void fp_activate(LV2_Handle h)
{
    (void)h;
    if (!fp_run_flag) {
        fp_stop = 0;
        if (pthread_create(&fp_thr, 0, fp_worker, 0) == 0)
            fp_run_flag = 1;
    }
}

static void fp_controls(fp_t *z)
{
    int i;
    for (i = 0; i < FP_NCTL; i++) {
        float v;
        if (!z->cp[i])
            continue;
        v = *z->cp[i];
        if (i == 0) {                                    /* Level -> the MASTER pot */
            if (!z->have_last || v != z->last[0])
                fp_push(K_MASTER, 0, (int32_t)(fminf(1.0f, fmaxf(0.0f, v)) * 1023.0f + 0.5f));
        } else if (i == C_FIRMWARE - C_LEVEL) {
            int w = (int)lrintf(v);
            if (w < 0)
                w = 0;
            fp_want = w;
        } else if (i == C_NOTES - C_LEVEL) {
            if (z->have_last && v < 0.5f && z->last[i] >= 0.5f)
                fp_push(K_ALLOFF, 0, 0);
        } else if (i >= C_ENC0 - C_LEVEL && i < C_BTN0 - C_LEVEL) {   /* a knob: the change, in detents */
            if (z->have_last && v != z->last[i]) {
                int32_t dt = (int32_t)lrintf(v - z->last[i]);
                if (dt)
                    fp_push(K_ENC, fp_enc_role[i - (C_ENC0 - C_LEVEL)], dt);
            }
        } else if (z->have_last && v >= 0.5f && z->last[i] < 0.5f) {
            fp_push(K_BTN, (uint8_t)(i - (C_BTN0 - C_LEVEL)), 0);     /* a button: rising edge */
        }
        z->last[i] = v;
    }
    if (!z->cp[C_FIRMWARE - C_LEVEL] && fp_want < 0)
        fp_want = 0;
    z->have_last = 1;
}

static void fp_run_cb(LV2_Handle h, uint32_t n)
{
    fp_t *z = (fp_t *)h;
    uint32_t o;
    fp_controls(z);
    if (z->in) {
        LV2_ATOM_SEQUENCE_FOREACH(z->in, ev)
        {
            if (ev->body.type == z->midi_ev)
                fp_midi(z, (const uint8_t *)(ev + 1), ev->body.size);
        }
    }
    if (!z->out[0] || !z->out[1])
        return;
    if (z->ratio > 0.9999 && z->ratio < 1.0001) {
        for (o = 0; o < n; o++)
            fp_pull(&z->out[0][o], &z->out[1][o]);
        return;
    }
    if (!z->primed) {                                    /* linear resampling: 44.1 kHz source to the host's rate */
        fp_pull(&z->nl, &z->nr);
        z->t = 1.0;
        z->primed = 1;
    }
    for (o = 0; o < n; o++) {
        while (z->t >= 1.0) {
            z->t -= 1.0;
            z->pl = z->nl;
            z->pr = z->nr;
            fp_pull(&z->nl, &z->nr);
        }
        z->out[0][o] = z->pl + (z->nl - z->pl) * (float)z->t;
        z->out[1][o] = z->pr + (z->nr - z->pr) * (float)z->t;
        z->t += z->ratio;
    }
}
static void fp_deactivate(LV2_Handle h)
{
    (void)h;
    if (fp_run_flag) {
        fp_push(K_ALLOFF, 0, 0);
        fp_stop = 1;
        pthread_join(fp_thr, 0);
        fp_run_flag = 0;
    }
}
static void fp_cleanup(LV2_Handle h)
{
    fp_deactivate(h);
    if (fp_shm) {
        munmap(fp_shm, SHM_SIZE);
        fp_shm = 0;
        unlink(fp_shm_path);
    }
    fp_instances = 0;
    free(h);
}
static const void *fp_ext(const char *uri)
{
    (void)uri;
    return 0;
}

static const LV2_Descriptor fp_desc = {FP_URI, fp_instantiate, fp_connect, fp_activate, fp_run_cb, fp_deactivate, fp_cleanup, fp_ext};
LV2_SYMBOL_EXPORT const LV2_Descriptor *lv2_descriptor(uint32_t i) { return i == 0 ? &fp_desc : 0; }

/* for the test harness (not part of the LV2 interface) */
LV2_SYMBOL_EXPORT int fm1player_debug(int what)
{
    if (what == 0) return fp_booted;
    if (what == 1) return (int)fp_dev_ms;
    if (what == 2) return (int)fp_underruns;
    if (what == 3) return fp_loaded;
    if (what == 4) return fp_ncores;
    return -999;
}
