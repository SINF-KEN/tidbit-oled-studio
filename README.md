# TIDBIT OLED Studio

Lightweight WebHID OLED controller + custom 1×1 Conway's Game of Life firmware for the **nullbits TIDBIT R01** (ATmega32U4 BIT-C).

## Features
- **1×1 pixel Conway's Game of Life** running full-time on the 128×32 SSD1306 OLED with hard screen-edge boundaries and slow dissolve/fade-in to new random seeds.
- **GitHub Pages WebHID Studio (`docs/index.html`)** — drag & drop PNG, JPG, or animated GIFs, draw pixel art, or resume/reseed Game of Life live over USB with zero reflashing.
- **Software DFU reboot** — click **Reboot to DFU** in the web app (or press `FN1 + Top-Right`) without ever touching the physical reset button.
- **Full VIA + RGB + encoder support** preserved (`firmware/tidbit_via_v2.json`).

## Host on GitHub Pages
1. Push this folder (`tidbit-oled-studio/`) to a GitHub repository.
2. In GitHub: **Settings → Pages → Build and deployment → Source: Deploy from a branch**, select `main` and `/docs`.
3. Open your GitHub Pages URL in any Chromium browser (Chrome, Brave, Edge, Helium) and click **Connect TIDBIT**.

## Flash Firmware (one-time)
```sh
dfu-programmer atmega32u4 erase --force
dfu-programmer atmega32u4 flash firmware/nullbitsco_tidbit_gol.hex
dfu-programmer atmega32u4 reset
```
