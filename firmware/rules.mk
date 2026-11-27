VIA_ENABLE = yes
OLED_ENABLE = yes
ENCODER_MAP_ENABLE = yes
LTO_ENABLE = yes

# Strip unused QMK subsystems to reclaim Flash
MOUSEKEY_ENABLE = no
SPACE_CADET_ENABLE = no
GRAVE_ESC_ENABLE = no
MAGIC_ENABLE = no
CONSOLE_ENABLE = no
COMMAND_ENABLE = no
MUSIC_ENABLE = no

# AVR GCC size optimization: share function prologues/epilogues
EXTRAFLAGS += -mcall-prologues
