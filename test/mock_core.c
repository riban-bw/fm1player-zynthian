/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Ronald Summers and contributors */
/* A mock firmware core for test_knobs.c: reports which panel role each turned knob / pressed button reached. */
#include <stdio.h>
#include <string.h>
#include "fm1core.h"
static fm1panel_t cp;
static void m_options(const char *p, int a, int b, int c) { (void)p, (void)a, (void)b, (void)c; }
static void m_init(int demo)
{
    int i;
    (void)demo;
    for (i = 0; i < FM1P_NB; i++) cp.btn_id[i] = (uint8_t)i;
    for (i = 0; i < FM1P_NE - 1; i++) cp.enc_id[i] = (uint8_t)i, cp.enc_dir[i] = 1;
    cp.ready = 1;
}
static void m_tick(uint32_t ms)
{
    static uint32_t pb;
    int e;
    uint32_t b;
    (void)ms;
    for (e = 0; e < FM1P_NE - 1; e++)                     /* the matrix encoder e is the role e of the core's table */
        if (cp.enc[e]) { { FILE *f = fopen("/tmp/kb/log", "a"); if (f) { fprintf(f, "%d\n", e); fclose(f); } } cp.enc[e] = 0; }
    for (b = 0; b < FM1P_NB; b++)
        if ((cp.buttons >> b & 1u) && !(pb >> b & 1u)) {}
    pb = cp.buttons;
}
static void m_nop(void) {}
static void m_audio(int16_t *s, uint32_t n) { memset(s, 0, n * 4u); }
static int m_midi_in(uint32_t p) { (void)p; return 1; }
static int m_out(uint32_t *p) { (void)p; return 0; }
static void m_stats(uint32_t *a, uint32_t *b) { if (a) *a = 0; if (b) *b = 0; }
static void m_info(char *b, uint32_t n) { snprintf(b, n, "mock"); }
static int m_halted(void) { return 0; }
static int m_stage(const uint8_t *b, uint32_t n) { (void)b, (void)n; return 1; }
static uint8_t *m_flash(void) { return 0; }
static uint32_t m_dirty(void) { return 0; }
static int m_sync(void) { return 1; }
static const fm1core_t core = {
    .abi_version = FM1CORE_ABI, .id = "mock", .name = "Mock", .version = "0", .source_url = "", .family = "mock",
    .license = "GPL-3.0-only", .flash_size = 0,
    .button_names = {"FX", "SEL", "ENV", "LFO", "EDIT", "GLO", "HOME", "SAVE", "ARP", "SEQ", "PLAY", "REC", "OCT-", "OCT+"},
    .panel = &cp, .options = m_options, .init = m_init, .tick = m_tick, .frame = m_nop, .idle = m_nop, .audio = m_audio,
    .midi_in = m_midi_in, .midi_out_take = m_out, .dump = m_nop, .stats = m_stats, .ui_info = m_info, .shutdown = m_nop,
    .halted = m_halted, .flash_stage = m_stage, .flash = m_flash, .flash_dirty = m_dirty, .flash_sync = m_sync,
    .credits = "mock",
};
__attribute__((visibility("default"))) const fm1core_t *fm1core_get(uint32_t abi)
{
    return abi >= FM1CORE_ABI_MIN && abi <= FM1CORE_ABI ? &core : 0;
}
