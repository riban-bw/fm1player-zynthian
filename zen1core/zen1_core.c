/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Ronald Summers and contributors */
/* ZEN-1 (https://github.com/aceyprime/zen-1, GPL-3.0-only) as an FM1VST core (core-api/fm1core.h, ABI 6).
 * The app is the firmware's own code, a unity build of ui.c + project.c (as host/zen_host.c and zynthian/zen1_lv2.c
 * build it) plus dsp/fumi.c, behind a platform layer (plat.h) that reads the core's panel instead of an LV2 host's
 * ports. Single thread: tick() sets the clock, frame() runs ui_frame(), audio() runs fm_render().
 * The project (OBJ_PROJ, OBJ_PANEL) lives in the core's flash image (2 x 3844 bytes), so the host persists it.
 * Build: build_zen1core.sh (ZEN1_SRC = the zen-1 tree). */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#define OM_HOST 1
#define FM_HOST 1
#define __attribute__(x)

static uint16_t fb[240 * 240];
static void lcd_sync(void) {}
static uint16_t lcd_view_host(uint32_t i) { return fb[i]; }
static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c)
{
    uint32_t i, j;
    uint16_t sc = (uint16_t)(((c >> 8) & 0xFFu) | ((c & 0xFFu) << 8));
    for (j = y; j < y + h && j < 240u; j++)
        for (i = x; i < x + w && i < 240u; i++)
            fb[j * 240u + i] = sc;
}
static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    uint32_t i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            if (x + i < 240u && y + j < 240u)
                fb[(y + j) * 240u + x + i] = px[j * w + i];
}
#include "firmware/src/gfx.c"
#include "firmware/src/app/zen_kanji.h"
#include "firmware/src/app/plat.h"

/* ---- the core's side of the platform ---- */
static uint32_t zc_ms, zc_btn, zc_keys, zc_tap_b;
static int32_t zc_enc[NE];
static uint32_t zc_master = 2048;
static int zc_master_seen;
uint32_t plat_ms(void) { return zc_ms; }
uint32_t plat_us(void) { return zc_ms * 1000u; }
uint32_t plat_buttons(void) { return zc_btn; }
uint32_t plat_keys(void) { return zc_keys; }
int32_t plat_enc(int role) { int32_t v = zc_enc[role]; zc_enc[role] = 0; return v; }
uint32_t plat_master(void) { return zc_master; }
int32_t plat_battery_raw(void) { return 700; }
void plat_leds(uint32_t b, uint32_t k) { (void)b; (void)k; }
void plat_glow(int on) { (void)on; }
void plat_leds_dim(uint32_t b, uint32_t k) { (void)b; (void)k; }
void plat_play_red(int red) { (void)red; }

#define ZC_MQ 512
static uint32_t zc_mq[ZC_MQ], zc_mq_w, zc_mq_r;
int plat_midi_in(uint32_t *pkt)
{
    if (zc_mq_r == zc_mq_w)
        return 0;
    *pkt = zc_mq[zc_mq_r++ % ZC_MQ];
    return 1;
}
void plat_midi_out(uint32_t pkt) { (void)pkt; }
void fm_midi_out(uint32_t st, uint32_t d1, uint32_t d2) { (void)st; (void)d1; (void)d2; }

/* the flash image: OBJ_NOBJ slots of [u32 length][PLAT_STORE_MAX bytes] (length 0 or 0xFFFFFFFF: empty) */
#define ZC_SLOT (4u + PLAT_STORE_MAX)
static uint8_t zc_flash[OBJ_NOBJ * ZC_SLOT];
static uint32_t zc_flash_dirty;
int plat_store_load(uint32_t obj, void *dst, uint32_t max)
{
    uint32_t n;
    if (obj >= OBJ_NOBJ)
        return -1;
    memcpy(&n, zc_flash + obj * ZC_SLOT, 4);
    if (!n || n > PLAT_STORE_MAX)
        return -1;
    if (n > max)
        n = max;
    memcpy(dst, zc_flash + obj * ZC_SLOT + 4, n);
    return (int)n;
}
int plat_store_save(uint32_t obj, const void *src, uint32_t len)
{
    if (obj >= OBJ_NOBJ || len > PLAT_STORE_MAX)
        return -1;
    memcpy(zc_flash + obj * ZC_SLOT, &len, 4);
    memcpy(zc_flash + obj * ZC_SLOT + 4, src, len);
    zc_flash_dirty++;
    return 0;
}
int plat_jr_read(uint32_t off, void *dst, uint32_t n) { (void)off; (void)dst; (void)n; return -9; }
int plat_jr_prog(uint32_t off, const void *src, uint32_t n) { (void)off; (void)src; (void)n; return -9; }
int plat_jr_erase(uint32_t sector) { (void)sector; return -9; }
uint32_t plat_jr_prog_us_max(void) { return 0; }
uint32_t plat_cpu_pct(void) { return 0; }
uint32_t plat_cpu_max(void) { return 0; }
void plat_cpu_max_reset(void) {}
uint32_t plat_xruns(void) { return 0; }

#include "firmware/src/app/app.h"
#include "firmware/src/app/project.c"
#include "firmware/src/app/ui.c"
#undef __attribute__

#include "fm1core.h"

static fm1panel_t cp;
static int zc_up;
static uint32_t zc_last_writes_fb_seen, zc_prev_keys;

static void take_input(void)
{
    int e;
    uint32_t m = cp.master;
    zc_btn = cp.buttons | cp.buttons_tap | zc_tap_b;
    zc_tap_b = cp.buttons_tap;                 /* a tap stays down one more ms-step: seen by this frame */
    cp.buttons_tap = 0;
    zc_keys = cp.keys | cp.keys_tap;
    cp.keys_tap = 0;
    for (e = 0; e < NE; e++) {
        int32_t n = cp.enc[cp.enc_id[e]];
        if (n) {
            cp.enc[cp.enc_id[e]] -= n;
            zc_enc[e] += n * cp.enc_dir[e];
        }
    }
    if (m || zc_master_seen) {
        zc_master_seen = 1;
        zc_master = m * 4u;
    }
}
static void put_lcd(void)
{
    if (memcmp(cp.lcd, fb, sizeof fb)) {
        memcpy(cp.lcd, fb, sizeof fb);
        cp.lcd_writes++;
    }
}

static void z_options(const char *p, int a, int b, int c) { (void)p, (void)a, (void)b, (void)c; }
static void z_init(int demo)
{
    int i;
    (void)demo;
    for (i = 0; i < FM1P_NB; i++)
        cp.btn_id[i] = (uint8_t)i;
    for (i = 0; i < FM1P_NE - 1; i++) {
        cp.enc_id[i] = (uint8_t)i;
        cp.enc_dir[i] = 1;
    }
    fm_init();
    project_load();
    project_apply();
    lcd_fill(0, 0, 240, 240, 0);
    ui_init();
    zc_flash_dirty = 0;
    put_lcd();
    zc_up = 1;
    cp.ready = 1;
}
static void z_tick(uint32_t ms) { zc_ms = ms; if (zc_up) take_input(); }
static void z_frame(void) { if (zc_up) { ui_frame(); put_lcd(); } }
static void z_idle(void) { if (zc_up) put_lcd(); }
static void z_audio(int16_t *st, uint32_t frames)
{
    static int32_t blk[2 * 256];
    uint32_t done = 0;
    if (!zc_up) {
        memset(st, 0, frames * 4u);
        return;
    }
    while (done < frames) {
        uint32_t n = frames - done > 256u ? 256u : frames - done, k;
        fm_render(blk, n, zc_master);
        for (k = 0; k < 2 * n; k++) {
            int32_t v = blk[k] / 64;           /* 24-bit -> 16-bit, +12 dB (the FM-1's line level is low) */
            st[2 * done + k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        done += n;
    }
}
static int z_midi_in(uint32_t pkt)
{
    uint32_t st = pkt >> 8 & 0xF0u, d1 = pkt >> 16 & 0x7Fu, d2 = pkt >> 24 & 0x7Fu;
    if (st == 0x90u && d2 == 0)
        st = 0x80u;
    if (zc_mq_w - zc_mq_r >= ZC_MQ)
        return 0;
    if (st == 0x90u || st == 0x80u || st == 0xB0u)
        zc_mq[zc_mq_w++ % ZC_MQ] = (st >> 4) | st << 8 | d1 << 16 | d2 << 24;
    return 1;
}
static int z_midi_out_take(uint32_t *p) { (void)p; return 0; }
static void z_nop(void) {}
static void z_stats(uint32_t *a, uint32_t *b) { if (a) *a = 0; if (b) *b = 0; }
static void z_ui_info(char *buf, uint32_t n) { snprintf(buf, n, "ZEN-1"); }
static int z_halted(void) { return 0; }
static int z_flash_stage(const uint8_t *b, uint32_t n)
{
    memset(zc_flash, 0xFF, sizeof zc_flash);
    if (b && n)
        memcpy(zc_flash, b, n < sizeof zc_flash ? n : sizeof zc_flash);
    return 1;
}
static uint8_t *z_flash(void) { return zc_flash; }
static uint32_t z_dirty(void) { return zc_flash_dirty; }
static int z_sync(void) { return 1; }

static const fm1core_t core = {
    .abi_version = FM1CORE_ABI, .id = "zen1", .name = "ZEN-1", .version = ZEN1_VERSION, .source_url = ZEN1_URL,
    .family = "zen1", .license = "GPL-3.0-only", .gated = 0, .flash_size = sizeof zc_flash,
    .button_names = {"FX", "SEL", "ENV", "LFO", "EDIT", "GLO", "HOME", "SAVE", "ARP", "SEQ", "PLAY", "REC", "OCT-", "OCT+"},
    .panel = &cp, .keymap = 0,
    .options = z_options, .boot_options = 0, .init = z_init, .tick = z_tick, .frame = z_frame, .idle = z_idle,
    .audio = z_audio, .midi_in = z_midi_in, .midi_out_take = z_midi_out_take, .dump = z_nop, .stats = z_stats,
    .ui_info = z_ui_info, .shutdown = z_nop, .halted = z_halted,
    .flash_stage = z_flash_stage, .flash = z_flash, .flash_dirty = z_dirty, .flash_sync = z_sync,
    .credits = "ZEN-1 by aceyprime, GPL-3.0-only.",
};
__attribute__((visibility("default"))) const fm1core_t *fm1core_get(uint32_t abi)
{
    return abi >= FM1CORE_ABI_MIN && abi <= FM1CORE_ABI ? &core : 0;
}
