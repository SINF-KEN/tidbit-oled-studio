/* Copyright 2021 Jay Greco
 * Custom 1x1 Conway's Game of Life + WebHID OLED Streamer + Software DFU
 * for nullbits TIDBIT (128x32 SSD1306 OLED)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 */

#include QMK_KEYBOARD_H
#include "raw_hid.h"

enum layers {
    _BASE = 0,
    _FN1,
    _FN2,
    _FN3
};

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [_BASE] = LAYOUT(
        KC_PSLS, KC_PAST, KC_PMNS,
        KC_P7,   KC_P8,   KC_P9,   KC_PPLS,
        KC_P4,   KC_P5,   KC_P6,   KC_PPLS,
        KC_P1,   KC_P2,   KC_P3,   KC_PENT,
        KC_P0,   KC_P0,   KC_PDOT, KC_PENT
    ),
    [_FN1] = LAYOUT(
        _______, _______, QK_BOOT,
        _______, _______, _______, _______,
        _______, _______, _______, _______,
        _______, _______, _______, _______,
        _______, _______, _______, _______
    ),
    [_FN2] = LAYOUT(
        _______, _______, _______,
        _______, _______, _______, _______,
        _______, _______, _______, _______,
        _______, _______, _______, _______,
        _______, _______, _______, _______
    ),
    [_FN3] = LAYOUT(
        _______, _______, _______,
        _______, _______, _______, _______,
        _______, _______, _______, _______,
        _______, _______, _______, _______,
        _______, _______, _______, _______
    )
};

#ifdef ENCODER_MAP_ENABLE
const uint16_t PROGMEM encoder_map[][NUM_ENCODERS][NUM_DIRECTIONS] = {
    [_BASE] = { ENCODER_CCW_CW(KC_VOLD, KC_VOLU), ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______) },
    [_FN1]  = { ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______) },
    [_FN2]  = { ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______) },
    [_FN3]  = { ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______), ENCODER_CCW_CW(_______, _______) },
};
#endif

/* Custom Raw HID commands (outside VIA 0x01..0x18 range) */
#define CMD_OLED_CHUNK  0xF0
#define CMD_OLED_MODE   0xF1
#define CMD_SOFT_DFU    0xF2
#define CMD_OLED_BRIGHT 0xF3

#ifdef OLED_ENABLE

/*
 * 1x1 pixel Conway's Game of Life on 128x32 SSD1306 OLED (128x32 grid)
 * - In-place bit-parallel SWAR full-adder (32 cells/column, only 512B RAM!)
 * - Hard screen-edge boundaries (no wrap-around)
 * - Slow dissolve/fade-out and fade-in to a new random seed
 * - Live WebHID frame streaming mode (0xF0 / 0xF1)
 */

#define GOL_COLS 128
#define GOL_FRAME_MS 90
#define GOL_MAX_GENS 180
#define GOL_FADE_OUT_STEPS 16
#define GOL_FADE_IN_STEPS 12

typedef enum {
    GOL_RUN = 0,
    GOL_FADE_OUT,
    GOL_FADE_IN
} gol_state_t;

static uint32_t gol_grid[GOL_COLS];
static uint32_t gol_rng = 0xACE1BEEFu;
static uint16_t gol_timer = 0;
static uint16_t gol_gen = 0;
static uint16_t gol_prev_hash = 0;
static uint16_t gol_prev2_hash = 0;
static uint8_t  gol_stale_count = 0;
static uint8_t  gol_fade_step = 0;
static gol_state_t gol_state = GOL_FADE_IN;
static bool     gol_initialized = false;
static bool     oled_custom_mode = false;

static uint32_t gol_rand32(void) {
    uint32_t x = gol_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    gol_rng = x ? x : 0xACE1BEEFu;
    return gol_rng;
}

static void gol_start_fade_in(void) {
    gol_rng ^= ((uint32_t)timer_read() << 16) ^ timer_read() ^ 0x5A3C96A5u;
    if (gol_rng == 0) gol_rng = 0xACE1BEEFu;
    for (uint8_t x = 0; x < GOL_COLS; x++) {
        gol_grid[x] = 0;
    }
    gol_gen = 0;
    gol_stale_count = 0;
    gol_prev_hash = 0;
    gol_prev2_hash = 0;
    gol_fade_step = 0;
    gol_state = GOL_FADE_IN;
}

static void gol_render(void) {
    for (uint8_t x = 0; x < GOL_COLS; x++) {
        uint32_t col = gol_grid[x];
        oled_write_raw_byte((uint8_t)(col),       x);
        oled_write_raw_byte((uint8_t)(col >> 8),  128u + x);
        oled_write_raw_byte((uint8_t)(col >> 16), 256u + x);
        oled_write_raw_byte((uint8_t)(col >> 24), 384u + x);
    }
}

/*
 * In-place bit-parallel Conway's Game of Life step (32 cells per column).
 * Shifts naturally insert 0 at top/bottom edges; left/right edges pass 0.
 */
static void gol_step(void) {
    uint16_t hash = 0;
    uint32_t alive = 0;
    uint32_t left = 0;

    for (uint8_t x = 0; x < GOL_COLS; x++) {
        uint32_t c = gol_grid[x];
        uint32_t r = (x < (GOL_COLS - 1)) ? gol_grid[x + 1] : 0;

        uint32_t n0 = left << 1;
        uint32_t n1 = left;
        uint32_t n2 = left >> 1;
        uint32_t n3 = c << 1;
        uint32_t n4 = c >> 1;
        uint32_t n5 = r << 1;
        uint32_t n6 = r;
        uint32_t n7 = r >> 1;

        uint32_t s0 = n0 ^ n1;
        uint32_t c0 = n0 & n1;

        uint32_t t1 = n2 ^ n3;
        uint32_t s1 = t1 ^ n4;
        uint32_t c1 = (n2 & n3) | (t1 & n4);

        uint32_t t2 = n5 ^ n6;
        uint32_t s2 = t2 ^ n7;
        uint32_t c2 = (n5 & n6) | (t2 & n7);

        uint32_t ta = s0 ^ s1;
        uint32_t b0 = ta ^ s2;
        uint32_t ca = (s0 & s1) | (ta & s2);

        uint32_t tb = c0 ^ c1;
        uint32_t sb = tb ^ c2;
        uint32_t cb = (c0 & c1) | (tb & c2);

        uint32_t b1 = sb ^ ca;
        uint32_t b2 = cb | (sb & ca);

        uint32_t nxt = (~b2) & b1 & (b0 | c);
        left = c;
        gol_grid[x] = nxt;
        alive |= nxt;
        hash = (hash * 33u) ^ (uint16_t)(nxt ^ (nxt >> 16));
    }

    gol_gen++;
    if (alive == 0 || hash == gol_prev_hash || hash == gol_prev2_hash) {
        gol_stale_count++;
    } else {
        gol_stale_count = 0;
    }
    gol_prev2_hash = gol_prev_hash;
    gol_prev_hash = hash;

    if (gol_gen >= GOL_MAX_GENS || gol_stale_count >= 14) {
        gol_state = GOL_FADE_OUT;
        gol_fade_step = 0;
    }
}

bool oled_task_user(void) {
    if (oled_custom_mode) {
        return false;
    }

    if (!gol_initialized) {
        gol_initialized = true;
        gol_start_fade_in();
        gol_timer = timer_read();
    }

    if (timer_elapsed(gol_timer) < GOL_FRAME_MS) {
        return false;
    }
    gol_timer = timer_read();

    switch (gol_state) {
        case GOL_RUN:
            gol_step();
            break;

        case GOL_FADE_OUT:
            gol_fade_step++;
            if (gol_fade_step >= GOL_FADE_OUT_STEPS) {
                gol_start_fade_in();
            } else {
                for (uint8_t x = 0; x < GOL_COLS; x++) {
                    gol_grid[x] &= (gol_rand32() | gol_rand32());
                }
            }
            break;

        case GOL_FADE_IN:
            gol_fade_step++;
            for (uint8_t x = 0; x < GOL_COLS; x++) {
                /* Gently sprinkle ~3-4% new cells per frame (~35% after 12 frames) */
                uint32_t sprinkle = gol_rand32() & gol_rand32() & gol_rand32() & gol_rand32() & gol_rand32();
                gol_grid[x] |= sprinkle;
            }
            if (gol_fade_step >= GOL_FADE_IN_STEPS) {
                gol_state = GOL_RUN;
            }
            break;
    }

    gol_render();
    return false;
}

#endif

#ifdef VIA_ENABLE
bool via_command_kb(uint8_t *data, uint8_t length) {
    switch (data[0]) {
#ifdef OLED_ENABLE
        case CMD_OLED_CHUNK: {
            uint8_t page   = data[1];
            uint8_t offset = data[2];
            uint8_t len    = data[3];
            if (page < 4 && len <= 28 && (uint16_t)offset + len <= 128) {
                oled_custom_mode = true;
                uint16_t base = ((uint16_t)page << 7) | offset;
                for (uint8_t i = 0; i < len; i++) {
                    oled_write_raw_byte(data[4 + i], base + i);
                }
            }
            return true;
        }
        case CMD_OLED_MODE: {
            if (data[1] == 0) {
                oled_custom_mode = false;
            } else if (data[1] == 1) {
                oled_custom_mode = true;
                oled_clear();
            } else if (data[1] == 2) {
                oled_custom_mode = false;
                gol_start_fade_in();
            }
            return true;
        }
        case CMD_OLED_BRIGHT: {
            oled_set_brightness(data[1]);
            return true;
        }
#endif
        case CMD_SOFT_DFU: {
            if (data[1] == 0xDF && data[2] == 0x00) {
                raw_hid_send(data, length);
                wait_ms(50);
                bootloader_jump();
            }
            return true;
        }
        default:
            return false;
    }
}
#endif
