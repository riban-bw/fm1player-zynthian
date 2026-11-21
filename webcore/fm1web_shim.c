/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Ronald Summers and contributors */
/* An fm1-base app's browser emulator (fm1-base web/emu/emu_web.c: the whole app against the host simulator,
 * host/plat_host.c, with the web_* exports) as an FM1VST core (core-api/fm1core.h, ABI 6). Linked into the same module
 * as emu_web.c, native (build_webcore.py): the app and fm1-base are unmodified, the module's fm1core_get returns this
 * descriptor, and its entry points drive the exports the way the page's AudioWorklet does:
 *   audio(): applies the panel (buttons, keys, knobs, MASTER) and asks web_render for the block; the simulated
 *            device advances one millisecond at a time inside it (the timer, the UI every 16 ms, the render each
 *            APP_BLOCK), so tick / frame / idle have nothing to do;
 *   flash:   the app's saved objects (web_store) as one image: "FW1" magic, then per object a length (-1: none) and the bytes;
 *   lcd:     web_fb (RGB565 as the panel takes it: byte-swapped, the fm1core order) when web_blits moved.
 * The LEDs are not mapped (the exports give lit / dim masks, not the panel's wiring): a host that draws the screen
 * does not need them. FM1WEB_ID / _NAME / _VERSION / _URL / _LICENSE are given by the build. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "fm1core.h"

extern float *web_out_l(void), *web_out_r(void);
extern void web_render(uint32_t n);
extern void web_boot(void);
extern void web_buttons(uint32_t m), web_keys(uint32_t m), web_key(uint32_t k, uint32_t vel, uint32_t press);
extern void web_enc(int role, int32_t n);
extern void web_master(uint32_t v);
extern void web_midi_in(uint32_t port, uint32_t pkt);
extern uint32_t web_out_n(void), *web_out_pkts(void);
extern void web_out_clear(void);
extern uint16_t *web_fb(void);
extern uint32_t web_blits(void), web_cpu(void), web_store_writes(void), web_nobj(void), web_store_max(void);
extern uint8_t *web_store(uint32_t obj);
extern int web_store_len(uint32_t obj);
extern void web_store_set_len(uint32_t obj, int n);

#define FLASH_SIZE (1u << 20)
static fm1panel_t panel;
static uint8_t image[FLASH_SIZE];
static uint8_t staged[FLASH_SIZE];
static uint32_t staged_n;
static int did_init;
static uint32_t last_blits, tap_b;
static uint32_t held_keys_prev;
static uint32_t master_sent;

static int fw_flash_stage(const uint8_t *b, uint32_t n)
{
    staged_n = b && n <= FLASH_SIZE ? n : 0;
    if (staged_n)
        memcpy(staged, b, staged_n);
    return 1;
}
static void load_staged(void)                       /* before web_boot: the saved objects back */
{
    uint32_t o, p = 8, n = web_nobj(), max = web_store_max();
    if (staged_n < 8 || memcmp(staged, "FW1\0", 4))
        return;
    memcpy(&o, staged + 4, 4);
    for (uint32_t i = 0; i < o && i < n; i++) {
        int32_t len;
        if (p + 4 > staged_n)
            return;
        memcpy(&len, staged + p, 4);
        p += 4;
        if (len < 0)
            continue;                               /* (none saved: left as it is) */
        if ((uint32_t)len > max || p + (uint32_t)len > staged_n)
            return;
        memcpy(web_store(i), staged + p, (size_t)len);
        web_store_set_len(i, len);
        p += (uint32_t)len;
    }
}
static void pack_image(void)
{
    uint32_t n = web_nobj(), p = 8;
    memset(image, 0xFF, 8);
    memcpy(image, "FW1\0", 4);
    memcpy(image + 4, &n, 4);
    for (uint32_t i = 0; i < n; i++) {
        int32_t len = web_store_len(i);
        memcpy(image + p, &len, 4);
        p += 4;
        if (len > 0 && p + (uint32_t)len <= FLASH_SIZE) {
            memcpy(image + p, web_store(i), (size_t)len);
            p += (uint32_t)len;
        }
    }
    memset(image + p, 0xFF, FLASH_SIZE - p);
}

static void fw_options(const char *path, int no_flash, int save_on_exit, int headless) { (void)path, (void)no_flash, (void)save_on_exit, (void)headless; }
static void fw_init(int demo)
{
    int i;
    (void)demo;
    for (i = 0; i < FM1P_NB; i++)
        panel.btn_id[i] = (uint8_t)i;               /* fm1-base's B_* are the printed order */
    for (i = 0; i < FM1P_NE - 1; i++) {
        panel.enc_id[i] = (uint8_t)i;               /* EN_SELECT, EN_ALGO, EN_PRESET, EN_K1..K4 */
        panel.enc_dir[i] = 1;
    }
    load_staged();
    web_boot();
    did_init = 1;
    panel.ready = 1;
    last_blits = ~0u;
}
static void fw_tick(uint32_t ms) { (void)ms; }
static void fw_frame(void) {}
static void fw_idle(void) {}

static void apply_panel(void)
{
    uint32_t k, now_keys = panel.keys;
    int e;
    if (panel.master && panel.master != master_sent) {   /* 0..1023 -> the pot's 0..4096 */
        master_sent = (uint32_t)panel.master;
        web_master(master_sent * 4u);
    }
    for (k = 0; k < FM1P_NKEY; k++) {
        uint32_t bit = 1u << k, was = held_keys_prev & bit, is = now_keys & bit;
        if (is && !was)
            web_key(k, panel.key_vel[k] ? panel.key_vel[k] : 100u, (uint32_t)panel.key_lean[k] * 10u);
        else if (!is && was)
            web_key(k, 0, 0);
    }
    held_keys_prev = now_keys;
    tap_b |= panel.buttons_tap;
    panel.buttons_tap = 0;
    web_buttons(panel.buttons | tap_b);
    tap_b = 0;
    for (e = 0; e < FM1P_NE - 1; e++) {
        int32_t n = panel.enc[e];
        if (n) {
            panel.enc[e] -= n;
            web_enc(panel.enc_id[e], n * panel.enc_dir[e]);
        }
    }
    panel.keys_tap = 0;
}
static void fw_audio(int16_t *st, uint32_t frames)
{
    uint32_t done = 0;
    if (!did_init)
        return;
    apply_panel();
    while (done < frames) {
        uint32_t n = frames - done > 1024u ? 1024u : frames - done, k;
        const float *l, *r;
        web_render(n);
        l = web_out_l();
        r = web_out_r();
        for (k = 0; k < n; k++) {
            float a = l[k] * 32767.0f, b = r[k] * 32767.0f;
            st[2 * (done + k)] = (int16_t)(a > 32767.0f ? 32767 : a < -32768.0f ? -32768 : a);
            st[2 * (done + k) + 1] = (int16_t)(b > 32767.0f ? 32767 : b < -32768.0f ? -32768 : b);
        }
        done += n;
    }
    {   uint32_t b = web_blits();
        if (b != last_blits) {
            memcpy(panel.lcd, web_fb(), sizeof panel.lcd);
            last_blits = b;
            panel.lcd_writes++;
        } }
}
static int fw_midi_in(uint32_t pkt) { web_midi_in(0, pkt); return 1; }   /* PORT_USB */
static int fw_midi_out_take(uint32_t *pkt)
{
    static uint32_t i;
    uint32_t n = web_out_n();
    if (i < n) {
        *pkt = web_out_pkts()[i++];
        return 1;
    }
    if (n)
        web_out_clear();
    i = 0;
    return 0;
}
static void fw_dump(void) {}
static void fw_stats(uint32_t *shed, uint32_t *cpu) { if (shed) *shed = 0; if (cpu) *cpu = web_cpu(); }
static void fw_ui_info(char *buf, uint32_t n) { snprintf(buf, n, "%s", FM1WEB_NAME); }
static void fw_shutdown(void) {}
static int fw_halted(void) { return 0; }
static uint8_t *fw_flash(void) { pack_image(); return image; }
static uint32_t fw_flash_dirty(void) { return web_store_writes(); }
static int fw_flash_sync(void) { return 1; }

static const fm1core_t core = {
    .abi_version = FM1CORE_ABI,
    .id = FM1WEB_ID, .name = FM1WEB_NAME, .version = FM1WEB_VERSION, .source_url = FM1WEB_URL,
    .family = "fm1base-web", .license = FM1WEB_LICENSE, .gated = 0,
    .flash_size = FLASH_SIZE,
    .button_names = {"FX", "SEL", "ENV", "LFO", "EDIT", "GLO", "HOME", "SAVE", "ARP", "SEQ", "PLAY", "REC", "OCT-", "OCT+"},
    .params = 0, .nparams = 0,
    .panel = &panel, .keymap = 0,
    .options = fw_options, .boot_options = 0, .init = fw_init,
    .tick = fw_tick, .frame = fw_frame, .idle = fw_idle, .audio = fw_audio,
    .midi_in = fw_midi_in, .midi_out_take = fw_midi_out_take,
    .dump = fw_dump, .stats = fw_stats, .ui_info = fw_ui_info,
    .shutdown = fw_shutdown, .halted = fw_halted,
    .flash_stage = fw_flash_stage, .flash = fw_flash, .flash_dirty = fw_flash_dirty, .flash_sync = fw_flash_sync,
    .param_epoch = 0, .knob_target = 0,
    .credits = FM1WEB_CREDITS,
};
__attribute__((visibility("default"))) const fm1core_t *fm1core_get(uint32_t abi)
{
    return abi >= FM1CORE_ABI_MIN && abi <= FM1CORE_ABI ? &core : 0;
}
