#pragma once

#define OLED_TIMEOUT 0
#define DYNAMIC_KEYMAP_LAYER_COUNT 4

/* Use 1-byte stub font (raw-pixel OLED only) -> saves ~1.5 KB Flash */
#define OLED_FONT_H "keyboards/nullbitsco/tidbit/keymaps/gol/tiny_font.h"
#define OLED_FONT_START 0
#define OLED_FONT_END 0
#define OLED_FONT_WIDTH 1

/* Trim unused QMK action features */
#define NO_ACTION_ONESHOT
#define NO_MUSIC_MODE

/* Keep solid + breathing + rainbow mood; strip heavy unused RGB animations */
#undef RGBLIGHT_EFFECT_RAINBOW_SWIRL
#undef RGBLIGHT_EFFECT_SNAKE
#undef RGBLIGHT_EFFECT_KNIGHT
#undef RGBLIGHT_EFFECT_CHRISTMAS
#undef RGBLIGHT_EFFECT_STATIC_GRADIENT
#undef RGBLIGHT_EFFECT_RGB_TEST
#undef RGBLIGHT_EFFECT_ALTERNATING
#undef RGBLIGHT_EFFECT_TWINKLE
