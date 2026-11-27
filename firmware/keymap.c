/* Copyright 2021 Jay Greco
 * On-board 1x1 Conway's Game of Life + On-board Chess AI vs AI (4 vertical layouts)
 * + WebHID OLED Streamer + Brightness + Telemetry + Software DFU
 * for nullbits TIDBIT (128x32 SSD1306 OLED, ATmega32U4)
 */

#include QMK_KEYBOARD_H
#include "raw_hid.h"
#include "progmem.h"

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
#define CMD_TELEMETRY   0xF4
#define CMD_TIME_SYNC   0xF5

#ifdef OLED_ENABLE

typedef enum {
    MODE_GOL      = 0,
    MODE_CUSTOM   = 1,
    MODE_CHESS    = 3,
    MODE_BREAKOUT = 4,
    MODE_ANT      = 5,
    MODE_STARS    = 6
} oled_mode_t;

typedef enum {
    GOL_RUN = 0,
    GOL_FADE_OUT,
    GOL_FADE_IN
} gol_state_t;

typedef struct {
    int8_t   board[64];     /* +1..+6 = White P,N,B,R,Q,K; -1..-6 = Black */
    int16_t  last_eval;
    uint16_t elapsed_sec;
    uint16_t w_clock;
    uint16_t b_clock;
    uint16_t sec_timer;
    uint8_t  turn;          /* 0 = White, 1 = Black */
    uint8_t  last_from;
    uint8_t  last_to;
    uint8_t  last_piece;
    uint8_t  last_white;
    uint8_t  last_w_piece;
    uint8_t  last_b_piece;
    uint8_t  ply;
    uint8_t  pause;
    char     move_str[8];
} chess_state_t;

/* Persistent Chess session totals & drift-compensated clock (outside union!) */
static uint32_t chess_total_sec = 0;
static uint8_t  chess_w_wins = 0;
static uint8_t  chess_b_wins = 0;
static uint8_t  chess_draws = 0;
/* Compensated 1-second length in 0.1ms units (default 10000 = 1000.0ms) */
static uint16_t cal_sec_d10 = 10000;
static uint16_t cal_frac_acc = 0;

typedef struct {
    uint8_t  bricks[6];     /* 6 rows x 8 cols of bricks (1 bit each) */
    int8_t   bx, by;        /* ball pos (0..31, 0..127) */
    int8_t   vx, vy;        /* ball vel */
    int8_t   pad;           /* paddle x (0..24) */
    uint8_t  score;
} breakout_state_t;

typedef struct {
    uint8_t  grid[512];     /* 32x128 1-bit grid for Langton's Ant */
    uint8_t  ax, ay, dir;
    uint16_t steps;
} ant_state_t;

typedef struct {
    int8_t   x[24];
    int8_t   y[24];
    uint8_t  z[24];
} stars_state_t;

/* Share RAM between all on-board modes -> ZERO extra SRAM! */
static union {
    uint32_t         gol_grid[128];
    chess_state_t    ch;
    breakout_state_t brk;
    ant_state_t      ant;
    stars_state_t    st;
} mem;

static uint32_t    rng_state = 0xACE1BEEFu;
static uint16_t    anim_timer = 0;
static oled_mode_t oled_mode = MODE_CHESS;
static uint8_t     chess_layout = 1;
static bool        mode_inited = false;

/* GoL small state */
static uint16_t    gol_gen = 0;
static uint16_t    gol_pop = 0;
static uint16_t    gol_prev_hash = 0;
static uint16_t    gol_prev2_hash = 0;
static uint8_t     gol_stale_count = 0;
static uint8_t     gol_fade_step = 0;
static gol_state_t gol_state = GOL_FADE_IN;

static uint32_t fast_rand32(void) {
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x ? x : 0xACE1BEEFu;
    return rng_state;
}

/* ---------- Vertical 32x128 OLED drawing primitives ---------- */

/* Direct pixel write to QMK's OLED buffer (vertical: vx=0..31, vy=0..127 -> col=vy, row=31-vx) */
static void v_px(uint8_t vx, uint8_t vy, bool on) {
    if (vx >= 32 || vy >= 128) return;
    oled_write_pixel(vy, 31 - vx, on);
}

static void v_rect(uint8_t vx, uint8_t vy, uint8_t vw, uint8_t vh, bool on) {
    for (uint8_t dy = 0; dy < vh; dy++) {
        for (uint8_t dx = 0; dx < vw; dx++) {
            v_px(vx + dx, vy + dy, on);
        }
    }
}

/* Compact 3x5 font in PROGMEM: digits 0-9, A-Z, -, +, : */
static const uint8_t PROGMEM font_digits[10][5] = {
    {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},{5,5,7,1,1},
    {7,4,7,1,7},{7,4,7,5,7},{7,1,1,1,1},{7,5,7,5,7},{7,5,7,1,7}
};
static const uint8_t PROGMEM font_letters[26][5] = {
    {2,5,7,5,5},{6,5,6,5,6},{7,4,4,4,7},{6,5,5,5,6},{7,4,6,4,7}, /* A-E */
    {7,4,6,4,4},{7,4,5,5,7},{5,5,7,5,5},{7,2,2,2,7},{1,1,1,5,7}, /* F-J */
    {5,5,6,5,5},{4,4,4,4,7},{5,7,5,5,5},{5,7,7,5,5},{7,5,5,5,7}, /* K-O */
    {7,5,7,4,4},{7,5,5,7,3},{6,5,6,5,5},{7,4,7,1,7},{7,2,2,2,2}, /* P-T */
    {5,5,5,5,7},{5,5,5,5,2},{5,5,5,7,5},{5,5,2,5,5},{5,5,2,2,2}, /* U-Y */
    {7,1,2,4,7}                                                  /* Z */
};

static void v_char(char ch, uint8_t vx, uint8_t vy, bool on) {
    uint8_t g[5] = {0,0,0,0,0};
    if (ch >= '0' && ch <= '9') {
        for (uint8_t r = 0; r < 5; r++) g[r] = pgm_read_byte(&font_digits[ch - '0'][r]);
    } else if (ch >= 'A' && ch <= 'Z') {
        for (uint8_t r = 0; r < 5; r++) g[r] = pgm_read_byte(&font_letters[ch - 'A'][r]);
    } else if (ch == '-') {
        g[2] = 7;
    } else if (ch == '+') {
        g[1] = 2; g[2] = 7; g[3] = 2;
    } else if (ch == ':') {
        g[1] = 2; g[3] = 2;
    }
    for (uint8_t r = 0; r < 5; r++) {
        for (uint8_t c = 0; c < 3; c++) {
            if ((g[r] >> (2 - c)) & 1) v_px(vx + c, vy + r, on);
        }
    }
}

static void v_text(const char *s, uint8_t vx, uint8_t vy, bool on) {
    while (*s) {
        v_char(*s++, vx, vy, on);
        vx += 4;
    }
}

static void v_num2(uint8_t n, uint8_t vx, uint8_t vy, bool on) {
    v_char('0' + (n / 10) % 10, vx, vy, on);
    v_char('0' + (n % 10), vx + 4, vy, on);
}

static void v_clock(uint16_t sec, uint8_t vx, uint8_t vy, bool on) {
    uint8_t m = (sec / 60) % 100;
    uint8_t s = sec % 60;
    v_num2(m, vx, vy, on);
    v_char(':', vx + 8, vy, on);
    v_num2(s, vx + 12, vy, on);
}

static void v_adv(int8_t adv, uint8_t vx, uint8_t vy, bool on) {
    if (adv > 0) {
        v_char('+', vx, vy, on);
        v_char('0' + (adv > 9 ? 9 : adv), vx + 4, vy, on);
    } else if (adv < 0) {
        v_char('-', vx, vy, on);
        int8_t a = -adv;
        v_char('0' + (a > 9 ? 9 : a), vx + 4, vy, on);
    } else {
        v_char('0', vx + 4, vy, on);
    }
}

/* 8x8 1-bit piece bitmaps in PROGMEM (1=P, 2=N, 3=B, 4=R, 5=Q, 6=K) */
static const uint8_t PROGMEM piece_bmp[6][8] = {
    {0x18,0x3C,0x18,0x3C,0x3C,0x7E,0x7E,0x00}, /* P */
    {0x38,0x7C,0xEE,0xFE,0x3C,0x7C,0xFE,0x00}, /* N */
    {0x18,0x3C,0x6E,0x7E,0x3C,0x7E,0xFF,0x00}, /* B */
    {0xBD,0xFF,0x7E,0x7E,0x7E,0x7E,0xFF,0x00}, /* R */
    {0xA5,0xBD,0x7E,0x7E,0x7E,0x7E,0xFF,0x00}, /* Q */
    {0x18,0x3C,0x18,0x7E,0xFF,0x7E,0xFF,0x00}, /* K */
};

static void v_piece16(uint8_t type, bool is_white, uint8_t ox, uint8_t oy) {
    if (type < 1 || type > 6) type = 1;
    uint8_t rows[8];
    for (uint8_t r = 0; r < 8; r++) rows[r] = pgm_read_byte(&piece_bmp[type - 1][r]);
    for (uint8_t r = 0; r < 8; r++) {
        for (uint8_t c = 0; c < 8; c++) {
            if (!((rows[r] >> (7 - c)) & 1)) continue;
            bool edge = (r == 0 || r == 7 || c == 0 || c == 7 ||
                !((rows[r - 1] >> (7 - c)) & 1) || !((rows[r + 1] >> (7 - c)) & 1) ||
                !((rows[r] >> (8 - c)) & 1) || !((rows[r] >> (6 - c)) & 1));
            if (is_white || edge) {
                v_rect(ox + (c << 1), oy + (r << 1), 2, 2, true);
            }
        }
    }
}

/* ---------- On-board Chess AI vs AI Engine (2-ply Alpha-Beta) ---------- */
static const int8_t PROGMEM init_rank[8] = {4, 2, 3, 5, 6, 3, 2, 4};
static const int16_t PROGMEM piece_val[7] = {0, 100, 320, 330, 500, 900, 15000};
static const uint8_t PROGMEM mat_val[7]   = {0, 1, 3, 3, 5, 9, 0};

static const int8_t PROGMEM knight_dr[8] = {-2,-2,-1,-1, 1, 1, 2, 2};
static const int8_t PROGMEM knight_dc[8] = {-1, 1,-2, 2,-2, 2,-1, 1};
static const int8_t PROGMEM dir_dr[8]    = { 1,-1, 0, 0, 1, 1,-1,-1};
static const int8_t PROGMEM dir_dc[8]    = { 0, 0, 1,-1, 1,-1, 1,-1};

static void chess_init(void) {
    chess_state_t *c = &mem.ch;
    for (uint8_t i = 0; i < 64; i++) c->board[i] = 0;
    for (uint8_t col = 0; col < 8; col++) {
        int8_t p = (int8_t)pgm_read_byte(&init_rank[col]);
        c->board[col]      = -p;
        c->board[8 + col]  = -1;
        c->board[48 + col] =  1;
        c->board[56 + col] =  p;
    }
    c->turn = 0;
    c->last_from = 255;
    c->last_to = 255;
    c->last_piece = 1;
    c->last_white = 1;
    c->last_w_piece = 6;
    c->last_b_piece = 5;
    c->ply = 0;
    c->pause = 0;
    c->elapsed_sec = 0;
    c->w_clock = 300;
    c->b_clock = 300;
    c->sec_timer = timer_read();
    c->last_eval = 0;
    c->move_str[0] = 'R'; c->move_str[1] = 'E'; c->move_str[2] = 'A';
    c->move_str[3] = 'D'; c->move_str[4] = 'Y'; c->move_str[5] = 0;
}

static int16_t chess_eval(const int8_t *bd) {
    int16_t score = 0;
    for (uint8_t i = 0; i < 64; i++) {
        int8_t p = bd[i];
        if (!p) continue;
        uint8_t ap = (p > 0) ? (uint8_t)p : (uint8_t)(-p);
        uint8_t r = i >> 3, col = i & 7;
        int8_t cr = (r > 3) ? (7 - r) : r;
        int8_t cc = (col > 3) ? (7 - col) : col;
        int16_t v = (int16_t)pgm_read_word(&piece_val[ap]) + (cr + cc) * 6;
        score += (p > 0) ? v : -v;
    }
    return score;
}

/* Generate pseudo-legal moves into compact uint16_t array: (from << 6) | to */
static uint8_t chess_gen_moves(const int8_t *bd, uint8_t side, uint16_t *out, uint8_t max_m) {
    uint8_t n = 0;
    for (uint8_t i = 0; i < 64 && n < max_m; i++) {
        int8_t p = bd[i];
        if (p == 0 || (side == 0 && p < 0) || (side == 1 && p > 0)) continue;
        uint8_t r = i >> 3, c = i & 7;
        uint8_t ap = (p > 0) ? (uint8_t)p : (uint8_t)(-p);

        if (ap == 1) { /* Pawn */
            int8_t d = (side == 0) ? -1 : 1;
            int8_t nr = r + d;
            if (nr >= 0 && nr < 8) {
                uint8_t fwd = (uint8_t)((nr << 3) | c);
                if (bd[fwd] == 0 && n < max_m) {
                    out[n++] = ((uint16_t)i << 6) | fwd;
                    if ((side == 0 && r == 6) || (side == 1 && r == 1)) {
                        uint8_t fwd2 = (uint8_t)(((r + 2 * d) << 3) | c);
                        if (bd[fwd2] == 0 && n < max_m) out[n++] = ((uint16_t)i << 6) | fwd2;
                    }
                }
                for (int8_t dc = -1; dc <= 1; dc += 2) {
                    int8_t nc = c + dc;
                    if (nc >= 0 && nc < 8) {
                        uint8_t cap = (uint8_t)((nr << 3) | nc);
                        int8_t t = bd[cap];
                        if (t != 0 && ((side == 0 && t < 0) || (side == 1 && t > 0)) && n < max_m) {
                            out[n++] = ((uint16_t)i << 6) | cap;
                        }
                    }
                }
            }
        } else if (ap == 2) { /* Knight */
            for (uint8_t k = 0; k < 8 && n < max_m; k++) {
                int8_t nr = r + (int8_t)pgm_read_byte(&knight_dr[k]);
                int8_t nc = c + (int8_t)pgm_read_byte(&knight_dc[k]);
                if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                    uint8_t dst = (uint8_t)((nr << 3) | nc);
                    int8_t t = bd[dst];
                    if (t == 0 || (side == 0 && t < 0) || (side == 1 && t > 0)) {
                        out[n++] = ((uint16_t)i << 6) | dst;
                    }
                }
            }
        } else if (ap == 6) { /* King */
            for (uint8_t k = 0; k < 8 && n < max_m; k++) {
                int8_t nr = r + (int8_t)pgm_read_byte(&dir_dr[k]);
                int8_t nc = c + (int8_t)pgm_read_byte(&dir_dc[k]);
                if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
                    uint8_t dst = (uint8_t)((nr << 3) | nc);
                    int8_t t = bd[dst];
                    if (t == 0 || (side == 0 && t < 0) || (side == 1 && t > 0)) {
                        out[n++] = ((uint16_t)i << 6) | dst;
                    }
                }
            }
        } else { /* R, B, Q */
            uint8_t d0 = (ap == 3) ? 4 : 0;
            uint8_t d1 = (ap == 4) ? 4 : 8;
            for (uint8_t k = d0; k < d1 && n < max_m; k++) {
                int8_t dr = (int8_t)pgm_read_byte(&dir_dr[k]);
                int8_t dc = (int8_t)pgm_read_byte(&dir_dc[k]);
                int8_t nr = r + dr, nc = c + dc;
                while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && n < max_m) {
                    uint8_t dst = (uint8_t)((nr << 3) | nc);
                    int8_t t = bd[dst];
                    if (t == 0) {
                        out[n++] = ((uint16_t)i << 6) | dst;
                    } else {
                        if ((side == 0 && t < 0) || (side == 1 && t > 0)) {
                            out[n++] = ((uint16_t)i << 6) | dst;
                        }
                        break;
                    }
                    nr += dr; nc += dc;
                }
            }
        }
    }
    return n;
}

static uint16_t chess_pick_move(int8_t *bd, uint8_t side) {
    uint16_t moves[56];
    uint16_t opp_moves[56];
    uint8_t nm = chess_gen_moves(bd, side, moves, 56);
    if (nm == 0) return 0xFFFF;

    uint16_t best_m = moves[0];
    int16_t  best_v = (side == 0) ? -30000 : 30000;

    for (uint8_t i = 0; i < nm; i++) {
        uint8_t f = (moves[i] >> 6) & 63;
        uint8_t t = moves[i] & 63;
        int8_t  mp = bd[f], cap = bd[t];
        int8_t  np = mp;
        if (mp == 1 && (t >> 3) == 0) np = 5;
        if (mp == -1 && (t >> 3) == 7) np = -5;
        bd[f] = 0; bd[t] = np;

        uint8_t no = chess_gen_moves(bd, 1 - side, opp_moves, 56);
        int16_t val = (side == 0) ? 30000 : -30000;
        if (no == 0) {
            val = chess_eval(bd);
        } else {
            for (uint8_t j = 0; j < no; j++) {
                uint8_t of = (opp_moves[j] >> 6) & 63;
                uint8_t ot = opp_moves[j] & 63;
                int8_t omp = bd[of], ocap = bd[ot];
                int8_t onp = omp;
                if (omp == 1 && (ot >> 3) == 0) onp = 5;
                if (omp == -1 && (ot >> 3) == 7) onp = -5;
                bd[of] = 0; bd[ot] = onp;
                int16_t v = chess_eval(bd);
                bd[of] = omp; bd[ot] = ocap;
                if (side == 0) { if (v < val) val = v; if (val <= best_v) break; }
                else           { if (v > val) val = v; if (val >= best_v) break; }
            }
        }
        bd[f] = mp; bd[t] = cap;

        /* Small jitter so every game plays out differently */
        val += (int8_t)((fast_rand32() & 15) - 7);
        if ((side == 0 && val > best_v) || (side == 1 && val < best_v)) {
            best_v = val;
            best_m = moves[i];
        }
    }
    return best_m;
}

static void chess_draw_board(uint8_t by) {
    chess_state_t *c = &mem.ch;
    for (uint8_t r = 0; r < 8; r++) {
        for (uint8_t col = 0; col < 8; col++) {
            uint8_t idx = (r << 3) | col;
            uint8_t sx = col << 2, sy = by + (r << 2);
            bool hl = (idx == c->last_from || idx == c->last_to);
            if (hl) { v_px(sx, sy, true); v_px(sx + 3, sy + 3, true); }
            else if ((r + col) & 1) { v_px(sx, sy, true); }
            int8_t p = c->board[idx];
            if (p > 0) {
                v_rect(sx + 1, sy + 1, 2, 2, true);
                if (p > 1) v_px(sx + 1, sy, true);
            } else if (p < 0) {
                v_px(sx + 1, sy + 1, true); v_px(sx + 2, sy + 2, true); v_px(sx + 1, sy + 2, true);
                if (p < -1) v_px(sx + 2, sy + 1, true);
            }
        }
    }
}

static void chess_render(void) {
    chess_state_t *c = &mem.ch;
    oled_clear();

    int8_t wm = 0, bm = 0;
    for (uint8_t i = 0; i < 64; i++) {
        int8_t p = c->board[i];
        if (p > 0) wm += (int8_t)pgm_read_byte(&mat_val[p]);
        else if (p < 0) bm += (int8_t)pgm_read_byte(&mat_val[-p]);
    }
    int8_t b_adv = bm - wm, w_adv = wm - bm;

    int16_t ev = c->last_eval;
    if (ev > 1000) ev = 1000;
    if (ev < -1000) ev = -1000;
    uint8_t wbar = (uint8_t)(((int32_t)(ev + 1000) * 30) / 2000);

    if (chess_layout == 2) {
        /* 2 · Tournament Clocks */
        v_text("B:", 4, 2, true); v_num2(chess_b_wins, 12, 2, true);
        if (c->turn == 1) { v_rect(1, 10, 30, 11, true); v_clock(c->b_clock, 6, 13, false); }
        else { v_rect(1, 10, 30, 1, true); v_rect(1, 20, 30, 1, true); v_clock(c->b_clock, 6, 13, true); }
        v_text("BLACK", 6, 25, true);
        v_rect(0, 34, 32, 1, true);
        chess_draw_board(38);
        v_rect(0, 73, 32, 1, true);
        v_text(c->move_str, 2, 78, true);
        v_rect(1, 87, wbar, 2, true);
        v_rect(0, 94, 32, 1, true);
        v_text("WHITE", 6, 98, true);
        if (c->turn == 0) { v_rect(1, 106, 30, 11, true); v_clock(c->w_clock, 6, 109, false); }
        else { v_rect(1, 106, 30, 1, true); v_rect(1, 116, 30, 1, true); v_clock(c->w_clock, 6, 109, true); }
        v_text("W:", 4, 121, true); v_num2(chess_w_wins, 12, 121, true);
    } else if (chess_layout == 3) {
        /* 3 · Minimalist Zen */
        v_rect(0, 0, 32, 11, true);
        v_text("B ", 6, 3, false); v_num2(chess_b_wins, 14, 3, false);
        v_clock(c->elapsed_sec, 6, 20, true);
        v_rect(0, 42, 32, 1, true);
        chess_draw_board(46);
        v_rect(0, 81, 32, 1, true);
        v_text(c->move_str, 2, 95, true);
        v_rect(0, 117, 32, 11, true);
        v_text("W ", 6, 120, false); v_num2(chess_w_wins, 14, 120, false);
    } else if (chess_layout == 4) {
        /* 4 · Pixel Art Duel */
        v_text("B:", 1, 2, true); v_num2(chess_b_wins, 9, 2, true); v_adv(b_adv, 20, 2, true);
        v_piece16(c->last_b_piece, false, 8, 11);
        v_rect(0, 31, 32, 1, true);
        chess_draw_board(35);
        v_rect(0, 70, 32, 1, true);
        v_rect(1, 73, wbar, 2, true);
        v_piece16(c->last_w_piece, true, 8, 79);
        v_clock(c->elapsed_sec, 6, 99, true);
        v_text(c->move_str, 2, 108, true);
        v_rect(0, 116, 32, 1, true);
        v_text("W:", 1, 120, true); v_num2(chess_w_wins, 9, 120, true); v_adv(w_adv, 20, 120, true);
    } else {
        /* 1 · Classic Showcase */
        v_text("B:", 1, 2, true); v_num2(chess_b_wins, 9, 2, true); v_adv(b_adv, 20, 2, true);
        v_rect(0, 10, 32, 1, true);
        v_piece16(c->last_piece, c->last_white, 8, 14);
        v_text(c->move_str, 2, 34, true);
        v_rect(0, 42, 32, 1, true);
        chess_draw_board(46);
        v_rect(0, 81, 32, 1, true);
        v_rect(1, 86, wbar, 2, true);
        v_char('T', 2, 95, true); v_clock((uint16_t)(chess_total_sec % 6000), 10, 95, true);
        v_char('G', 2, 104, true); v_clock(c->elapsed_sec, 10, 104, true);
        v_rect(0, 114, 32, 1, true);
        v_text("W:", 1, 119, true); v_num2(chess_w_wins, 9, 119, true); v_adv(w_adv, 20, 119, true);
    }
}

static void chess_tick(void) {
    chess_state_t *c = &mem.ch;
    /* Drift-compensated accumulator: never drops overshoot during AI search */
    uint16_t step_ms = cal_sec_d10 / 10;
    while (timer_elapsed(c->sec_timer) >= step_ms) {
        c->sec_timer += step_ms;
        cal_frac_acc += (cal_sec_d10 % 10);
        if (cal_frac_acc >= 10) {
            cal_frac_acc -= 10;
            c->sec_timer += 1;
        }
        chess_total_sec++;
        if (c->pause == 0) {
            c->elapsed_sec++;
            if (c->turn == 0 && c->w_clock > 0) c->w_clock--;
            if (c->turn == 1 && c->b_clock > 0) c->b_clock--;
        }
    }
    if (timer_elapsed(anim_timer) < 650) return;
    anim_timer = timer_read();

    if (c->pause > 0) {
        c->pause--;
        if (c->pause == 0) chess_init();
        chess_render();
        return;
    }

    uint16_t m = chess_pick_move(c->board, c->turn);
    if (m != 0xFFFF) {
        uint8_t f = (m >> 6) & 63, t = m & 63;
        int8_t mp = c->board[f];
        int8_t np = mp;
        if (mp == 1 && (t >> 3) == 0) np = 5;
        if (mp == -1 && (t >> 3) == 7) np = -5;
        c->board[f] = 0; c->board[t] = np;
        c->last_from = f; c->last_to = t;
        c->last_piece = (mp > 0) ? (uint8_t)mp : (uint8_t)(-mp);
        c->last_white = (mp > 0) ? 1 : 0;
        if (c->last_white) c->last_w_piece = c->last_piece;
        else c->last_b_piece = c->last_piece;
        c->move_str[0] = 'A' + (f & 7);
        c->move_str[1] = '8' - (f >> 3);
        c->move_str[2] = '-';
        c->move_str[3] = 'A' + (t & 7);
        c->move_str[4] = '8' - (t >> 3);
        c->move_str[5] = 0;
        c->ply++;
    }

    bool wk = false, bk = false;
    for (uint8_t i = 0; i < 64; i++) {
        if (c->board[i] == 6) wk = true;
        if (c->board[i] == -6) bk = true;
    }
    c->last_eval = chess_eval(c->board);

    if (!wk) {
        chess_b_wins++;
        c->move_str[0]='B'; c->move_str[1]=' '; c->move_str[2]='W'; c->move_str[3]='I'; c->move_str[4]='N'; c->move_str[5]='S'; c->move_str[6]=0;
        c->pause = 6;
    } else if (!bk) {
        chess_w_wins++;
        c->move_str[0]='W'; c->move_str[1]=' '; c->move_str[2]='W'; c->move_str[3]='I'; c->move_str[4]='N'; c->move_str[5]='S'; c->move_str[6]=0;
        c->pause = 6;
    } else if (m == 0xFFFF || c->ply >= 80) {
        chess_draws++;
        c->move_str[0]='D'; c->move_str[1]='R'; c->move_str[2]='A'; c->move_str[3]='W'; c->move_str[4]=0;
        c->pause = 5;
    } else {
        c->turn = 1 - c->turn;
    }
    chess_render();
}

/* ---------- On-board 1x1 Conway's Game of Life ---------- */
static void gol_start_fade_in(void) {
    rng_state ^= ((uint32_t)timer_read() << 16) ^ timer_read() ^ 0x5A3C96A5u;
    if (rng_state == 0) rng_state = 0xACE1BEEFu;
    for (uint8_t x = 0; x < 128; x++) mem.gol_grid[x] = 0;
    gol_gen = 0; gol_pop = 0; gol_stale_count = 0;
    gol_prev_hash = 0; gol_prev2_hash = 0; gol_fade_step = 0;
    gol_state = GOL_FADE_IN;
}

static void gol_tick(void) {
    if (timer_elapsed(anim_timer) < 90) return;
    anim_timer = timer_read();

    if (gol_state == GOL_RUN) {
        uint16_t hash = 0;
        uint32_t alive = 0, left = 0;
        for (uint8_t x = 0; x < 128; x++) {
            uint32_t c = mem.gol_grid[x];
            uint32_t r = (x < 127) ? mem.gol_grid[x + 1] : 0;
            uint32_t n0 = left << 1, n1 = left, n2 = left >> 1;
            uint32_t n3 = c << 1, n4 = c >> 1;
            uint32_t n5 = r << 1, n6 = r, n7 = r >> 1;
            uint32_t s0 = n0 ^ n1, c0 = n0 & n1;
            uint32_t t1 = n2 ^ n3, s1 = t1 ^ n4, c1 = (n2 & n3) | (t1 & n4);
            uint32_t t2 = n5 ^ n6, s2 = t2 ^ n7, c2 = (n5 & n6) | (t2 & n7);
            uint32_t ta = s0 ^ s1, b0 = ta ^ s2, ca = (s0 & s1) | (ta & s2);
            uint32_t tb = c0 ^ c1, sb = tb ^ c2, cb = (c0 & c1) | (tb & c2);
            uint32_t b1 = sb ^ ca, b2 = cb | (sb & ca);
            uint32_t nxt = (~b2) & b1 & (b0 | c);
            left = c; mem.gol_grid[x] = nxt; alive |= nxt;
            hash = (hash * 33u) ^ (uint16_t)(nxt ^ (nxt >> 16));
        }
        gol_gen++;
        if (alive == 0 || hash == gol_prev_hash || hash == gol_prev2_hash) gol_stale_count++;
        else gol_stale_count = 0;
        gol_prev2_hash = gol_prev_hash; gol_prev_hash = hash;
        if (gol_gen >= 180 || gol_stale_count >= 14) { gol_state = GOL_FADE_OUT; gol_fade_step = 0; }
    } else if (gol_state == GOL_FADE_OUT) {
        if (++gol_fade_step >= 16) gol_start_fade_in();
        else for (uint8_t x = 0; x < 128; x++) mem.gol_grid[x] &= (fast_rand32() | fast_rand32());
    } else {
        gol_fade_step++;
        for (uint8_t x = 0; x < 128; x++) {
            mem.gol_grid[x] |= (fast_rand32() & fast_rand32() & fast_rand32() & fast_rand32() & fast_rand32());
        }
        if (gol_fade_step >= 12) gol_state = GOL_RUN;
    }

    uint16_t pop = 0;
    for (uint8_t x = 0; x < 128; x++) {
        uint32_t col = mem.gol_grid[x];
        oled_write_raw_byte((uint8_t)(col),       x);
        oled_write_raw_byte((uint8_t)(col >> 8),  128u + x);
        oled_write_raw_byte((uint8_t)(col >> 16), 256u + x);
        oled_write_raw_byte((uint8_t)(col >> 24), 384u + x);
        pop += (uint8_t)__builtin_popcountl(col);
    }
    gol_pop = pop;
}

/* ---------- On-board AI Breakout (vertical 32x128) ---------- */
static void breakout_init(void) {
    breakout_state_t *b = &mem.brk;
    for (uint8_t r = 0; r < 6; r++) b->bricks[r] = 0xFF;
    b->bx = 16; b->by = 90;
    b->vx = (fast_rand32() & 1) ? 1 : -1;
    b->vy = -2;
    b->pad = 12;
    b->score = 0;
}

static void breakout_tick(void) {
    if (timer_elapsed(anim_timer) < 45) return;
    anim_timer = timer_read();
    breakout_state_t *b = &mem.brk;

    b->bx += b->vx;
    b->by += b->vy;
    if (b->bx <= 1)  { b->bx = 1;  b->vx =  1; }
    if (b->bx >= 30) { b->bx = 30; b->vx = -1; }
    if (b->by <= 12) { b->by = 12; b->vy =  2; }

    /* Brick collision (y = 16..39, 6 rows of 4px each, 8 cols of 4px each) */
    if (b->by >= 16 && b->by < 40) {
        uint8_t r = (uint8_t)((b->by - 16) >> 2);
        uint8_t c = (uint8_t)(b->bx >> 2);
        if (b->bricks[r] & (1u << c)) {
            b->bricks[r] &= (uint8_t)~(1u << c);
            b->vy = -b->vy;
            b->score++;
        }
    }

    /* Simple AI paddle tracks ball */
    int8_t target = b->bx - 4;
    if (b->pad < target && b->pad < 24) b->pad += 2;
    else if (b->pad > target && b->pad > 0) b->pad -= 2;

    /* Paddle bounce at y = 118 */
    if (b->by >= 116 && b->by <= 120 && b->vy > 0 && b->bx >= b->pad - 1 && b->bx <= b->pad + 9) {
        b->vy = -2;
        b->vx = (b->bx < b->pad + 4) ? -1 : 1;
    }
    if (b->by >= 126) { breakout_init(); return; }

    /* Check if all bricks cleared */
    uint8_t rem = 0;
    for (uint8_t r = 0; r < 6; r++) rem |= b->bricks[r];
    if (!rem) { for (uint8_t r = 0; r < 6; r++) b->bricks[r] = 0xFF; }

    oled_clear();
    v_text("BRK ", 2, 2, true); v_num2(b->score, 18, 2, true);
    v_rect(0, 10, 32, 1, true);
    for (uint8_t r = 0; r < 6; r++) {
        for (uint8_t c = 0; c < 8; c++) {
            if (b->bricks[r] & (1u << c)) v_rect(c * 4 + 1, 16 + r * 4, 3, 3, true);
        }
    }
    v_rect((uint8_t)b->bx, (uint8_t)b->by, 2, 2, true);
    v_rect((uint8_t)b->pad, 118, 8, 2, true);
}

/* ---------- On-board Langton's Ant (1x1 vertical 32x128) ---------- */
static void ant_init(void) {
    ant_state_t *a = &mem.ant;
    for (uint16_t i = 0; i < 512; i++) a->grid[i] = 0;
    a->ax = 16; a->ay = 64; a->dir = (uint8_t)(fast_rand32() & 3);
    a->steps = 0;
    oled_clear();
}

static void ant_tick(void) {
    if (timer_elapsed(anim_timer) < 25) return;
    anim_timer = timer_read();
    ant_state_t *a = &mem.ant;
    static const int8_t dx[4] = {0, 1, 0, -1};
    static const int8_t dy[4] = {-1, 0, 1, 0};

    for (uint8_t k = 0; k < 6; k++) {
        uint16_t idx = ((uint16_t)a->ay << 2) | (a->ax >> 3);
        uint8_t  bit = 1u << (a->ax & 7);
        bool on = (a->grid[idx] & bit) != 0;
        a->dir = (a->dir + (on ? 3 : 1)) & 3;
        a->grid[idx] ^= bit;
        v_px(a->ax, a->ay, !on);
        a->ax = (a->ax + dx[a->dir]) & 31;
        a->ay = (a->ay + dy[a->dir]) & 127;
        if (++a->steps >= 6000) { ant_init(); return; }
    }
}

/* ---------- On-board 3D Starfield (vertical 32x128) ---------- */
static void stars_init(void) {
    stars_state_t *s = &mem.st;
    for (uint8_t i = 0; i < 24; i++) {
        s->x[i] = (int8_t)((fast_rand32() % 63) - 31);
        s->y[i] = (int8_t)((fast_rand32() % 127) - 63);
        s->z[i] = (uint8_t)(1 + (fast_rand32() & 31));
    }
}

static void stars_tick(void) {
    if (timer_elapsed(anim_timer) < 40) return;
    anim_timer = timer_read();
    stars_state_t *s = &mem.st;
    oled_clear();
    for (uint8_t i = 0; i < 24; i++) {
        if (s->z[i] <= 2) {
            s->x[i] = (int8_t)((fast_rand32() % 63) - 31);
            s->y[i] = (int8_t)((fast_rand32() % 127) - 63);
            s->z[i] = 32;
        } else {
            s->z[i] -= 2;
        }
        int16_t sx = 16 + ((int16_t)s->x[i] * 16) / s->z[i];
        int16_t sy = 64 + ((int16_t)s->y[i] * 32) / s->z[i];
        if (sx >= 0 && sx < 32 && sy >= 0 && sy < 128) {
            v_px((uint8_t)sx, (uint8_t)sy, true);
            if (s->z[i] < 12 && sx < 31 && sy < 127) v_px((uint8_t)(sx + 1), (uint8_t)sy, true);
        }
    }
}

bool oled_task_user(void) {
    if (!mode_inited) {
        mode_inited = true;
        rng_state ^= ((uint32_t)timer_read() << 16) ^ 0x9E3779B9u;
        if (oled_mode == MODE_CHESS) { chess_init(); chess_render(); }
        else if (oled_mode == MODE_GOL) { gol_start_fade_in(); }
        else if (oled_mode == MODE_BREAKOUT) { breakout_init(); }
        else if (oled_mode == MODE_ANT) { ant_init(); }
        else if (oled_mode == MODE_STARS) { stars_init(); }
        anim_timer = timer_read();
    }
    if (oled_mode == MODE_CHESS) chess_tick();
    else if (oled_mode == MODE_GOL) gol_tick();
    else if (oled_mode == MODE_BREAKOUT) breakout_tick();
    else if (oled_mode == MODE_ANT) ant_tick();
    else if (oled_mode == MODE_STARS) stars_tick();
    return false;
}

#endif

#ifdef VIA_ENABLE
bool via_command_kb(uint8_t *data, uint8_t length) {
    switch (data[0]) {
#ifdef OLED_ENABLE
        case CMD_OLED_CHUNK: {
            uint8_t page = data[1], offset = data[2], len = data[3];
            if (page < 4 && len <= 28 && (uint16_t)offset + len <= 128) {
                oled_mode = MODE_CUSTOM;
                uint16_t base = ((uint16_t)page << 7) | offset;
                for (uint8_t i = 0; i < len; i++) oled_write_raw_byte(data[4 + i], base + i);
            }
            return true;
        }
        case CMD_OLED_MODE: {
            oled_clear();
            anim_timer = timer_read();
            if (data[1] == 0) {
                oled_mode = MODE_GOL;
                gol_start_fade_in();
            } else if (data[1] == 1) {
                oled_mode = MODE_CUSTOM;
            } else if (data[1] == 2) {
                oled_mode = MODE_GOL;
                gol_start_fade_in();
            } else if (data[1] == 3) {
                if (data[2] >= 1 && data[2] <= 4) chess_layout = data[2];
                if (oled_mode != MODE_CHESS) { oled_mode = MODE_CHESS; chess_init(); }
                chess_render();
            } else if (data[1] == 4) {
                oled_mode = MODE_BREAKOUT;
                breakout_init();
            } else if (data[1] == 5) {
                oled_mode = MODE_ANT;
                ant_init();
            } else if (data[1] == 6) {
                oled_mode = MODE_STARS;
                stars_init();
            }
            return true;
        }
        case CMD_OLED_BRIGHT: {
            oled_set_brightness(data[1]);
            return true;
        }
        case CMD_TELEMETRY: {
            data[1] = (uint8_t)oled_mode;
            data[2] = chess_layout;
            if (oled_mode == MODE_CHESS) {
                chess_state_t *c = &mem.ch;
                data[3] = chess_w_wins;
                data[4] = chess_b_wins;
                data[5] = chess_draws;
                data[6] = (uint8_t)((uint16_t)c->last_eval >> 8);
                data[7] = (uint8_t)((uint16_t)c->last_eval & 0xFF);
                data[8] = c->ply;
                data[9] = (uint8_t)(c->elapsed_sec >> 8);
                data[10] = (uint8_t)(c->elapsed_sec & 0xFF);
            } else {
                data[3] = (uint8_t)(gol_gen >> 8);
                data[4] = (uint8_t)(gol_gen & 0xFF);
                data[5] = (uint8_t)(gol_pop >> 8);
                data[6] = (uint8_t)(gol_pop & 0xFF);
            }
            raw_hid_send(data, length);
            return true;
        }
        case CMD_TIME_SYNC: {
            /* If data[1] == 1, apply calibrated 0.1ms/sec period from host */
            if (data[1] == 1) {
                uint16_t d10 = ((uint16_t)data[2] << 8) | data[3];
                if (d10 >= 9000 && d10 <= 11000) {
                    cal_sec_d10 = d10;
                    cal_frac_acc = 0;
                }
            }
            /* Reply with MCU 32-bit timer_read32() + current cal_sec_d10 */
            uint32_t t = timer_read32();
            data[1] = (uint8_t)(t >> 24);
            data[2] = (uint8_t)(t >> 16);
            data[3] = (uint8_t)(t >> 8);
            data[4] = (uint8_t)(t & 0xFF);
            data[5] = (uint8_t)(cal_sec_d10 >> 8);
            data[6] = (uint8_t)(cal_sec_d10 & 0xFF);
            raw_hid_send(data, length);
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
