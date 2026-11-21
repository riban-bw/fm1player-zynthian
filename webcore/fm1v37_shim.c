/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Ronald Summers and contributors */
/* Vector37 (https://github.com/genkigenki/Vector37, GPL-3.0-only) on its simulated FM-1 (tests/panel.h with
 * BOARD_SMK37 0: the firmware's engine, UI and screen against the FM-1's panel: 27 keys, 14 buttons, 7 encoders, the MASTER
 * pot) as an FM1VST core (core-api/fm1core.h, ABI 6). One translation unit with the firmware's sources, as tests/fm1_panel.c
 * and the web simulator are; build_v37core.sh.  The firmware keeps no store of its own on the FM-1: no flash image.
 * V37_VERSION / V37_URL are given by the build. */
#define BOARD_SMK37 0
#include <stdio.h>
#include "panel.h"
#include "fm1core.h"

static fm1panel_t cpanel;
static uint32_t last_draws = ~0u, tap_b, prev_keys, prev_btn;
static int did_init;
static int32_t master_sent = -1;
static const uint8_t role_enc[FM1P_NE - 1] = {0, 1, 6, 2, 3, 4, 5};      /* panel_fm1.c: SELECT 0, ALGO 1, K1..K4 2..5, PRESET 6 */
static const uint8_t label_btn[FM1P_NB] = {2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 0, 1};   /* FX SEL ENV LFO EDIT GLO HOME SAVE ARP SEQ PLAY REC OCT- OCT+ */

static void v_options(const char *p, int a, int b, int c) { (void)p, (void)a, (void)b, (void)c; }
static void v_init(int demo)
{
    int i;
    (void)demo;
    for (i = 0; i < FM1P_NB; i++)
        cpanel.btn_id[i] = label_btn[i];
    for (i = 0; i < FM1P_NE - 1; i++) {
        cpanel.enc_id[i] = role_enc[i];
        cpanel.enc_dir[i] = 1;
    }
    panel_init();
    did_init = 1;
    cpanel.ready = 1;
}
static void v_nop(void) {}
static void v_tick(uint32_t ms) { (void)ms; }
static void apply(void)
{
    uint32_t k, b, keys = cpanel.keys, btn = cpanel.buttons | tap_b | cpanel.buttons_tap;
    int e;
    if (cpanel.master && cpanel.master != master_sent) {
        master_sent = cpanel.master;
        panel_pot = cpanel.master;
    }
    for (k = 0; k < FM1P_NKEY; k++) {
        uint32_t was = prev_keys >> k & 1u, is = keys >> k & 1u;
        if (was != is)
            panel_note(k, is);
    }
    prev_keys = keys;
    for (b = 0; b < FM1_NBTN; b++) {
        uint32_t was = prev_btn >> b & 1u, is = btn >> b & 1u;
        if (was != is)
            panel_button(b, is);
    }
    prev_btn = btn;
    tap_b = 0;
    if (cpanel.buttons_tap) {                  /* a tap is held until the next block: the release goes then */
        tap_b = cpanel.buttons_tap;
        cpanel.buttons_tap = 0;
    }
    for (e = 0; e < FM1P_NE - 1; e++) {
        int32_t n = cpanel.enc[e];
        if (n) {
            cpanel.enc[e] -= n;
            panel_enc(cpanel.enc_id[e], n * cpanel.enc_dir[e]);
        }
    }
    cpanel.keys_tap = 0;
}
static void v_audio(int16_t *st, uint32_t frames)
{
    static float l[1024], r[1024];
    uint32_t done = 0;
    if (!did_init)
        return;
    apply();
    while (done < frames) {
        uint32_t n = frames - done > 1024u ? 1024u : frames - done, k;
        panel_render(l, r, n);
        for (k = 0; k < n; k++) {
            float a = l[k] * 32767.0f, c = r[k] * 32767.0f;
            st[2 * (done + k)] = (int16_t)(a > 32767.0f ? 32767 : a < -32768.0f ? -32768 : a);
            st[2 * (done + k) + 1] = (int16_t)(c > 32767.0f ? 32767 : c < -32768.0f ? -32768 : c);
        }
        done += n;
    }
    if (fb_draws != last_draws) {
        uint32_t i;
        for (i = 0; i < 240u * 240u; i++)       /* tests/panel.h keeps RGB565 as numbers: the core order is as sent */
            cpanel.lcd[i] = (uint16_t)((fb[i] >> 8) | (fb[i] << 8));
        last_draws = fb_draws;
        cpanel.lcd_writes++;
    }
}
static int v_midi_in(uint32_t pkt) { panel_midi(pkt >> 8 & 0xFFu, pkt >> 16 & 0xFFu, pkt >> 24 & 0xFFu); return 1; }
static int v_midi_out_take(uint32_t *p) { (void)p; return 0; }
static void v_stats(uint32_t *a, uint32_t *b) { if (a) *a = 0; if (b) *b = 0; }
static void v_ui_info(char *buf, uint32_t n) { snprintf(buf, n, "Vector37"); }
static void v_shutdown(void) {}
static int v_halted(void) { return 0; }
static int v_flash_stage(const uint8_t *b, uint32_t n) { (void)b, (void)n; return 1; }
static uint8_t *v_flash(void) { return 0; }
static uint32_t v_dirty(void) { return 0; }
static int v_sync(void) { return 1; }

static const fm1core_t core = {
    .abi_version = FM1CORE_ABI, .id = "vector37", .name = "Vector37", .version = V37_VERSION, .source_url = V37_URL,
    .family = "fm1base-web", .license = "GPL-3.0-only", .gated = 0, .flash_size = 0,
    .button_names = {"FX", "SEL", "ENV", "LFO", "EDIT", "GLO", "HOME", "SAVE", "ARP", "SEQ", "PLAY", "REC", "OCT-", "OCT+"},
    .panel = &cpanel, .keymap = 0,
    .options = v_options, .boot_options = 0, .init = v_init, .tick = v_tick, .frame = v_nop, .idle = v_nop, .audio = v_audio,
    .midi_in = v_midi_in, .midi_out_take = v_midi_out_take, .dump = v_nop, .stats = v_stats, .ui_info = v_ui_info,
    .shutdown = v_shutdown, .halted = v_halted,
    .flash_stage = v_flash_stage, .flash = v_flash, .flash_dirty = v_dirty, .flash_sync = v_sync,
    .credits = "Vector37 by M. Geisler (genkigenki / makkuro), GPL-3.0-only.",
};
__attribute__((visibility("default"))) const fm1core_t *fm1core_get(uint32_t abi)
{
    return abi >= FM1CORE_ABI_MIN && abi <= FM1CORE_ABI ? &core : 0;
}
