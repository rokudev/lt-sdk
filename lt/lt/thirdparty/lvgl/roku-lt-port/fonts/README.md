# Roku UI Fonts

This directory stores the Roku UI font assets used by the streamer launcher.

- `source/` contains the original OTF files.
- `generated/` contains LVGL C font files generated with `lv_font_conv`.

Current generated fonts:

| JSON font name | Source | Size |
|---|---|---:|
| `roku_regular_14` | `RokuUI-Regular.otf` | 14 px |
| `roku_regular_16` | `RokuUI-Regular.otf` | 16 px |
| `roku_medium_20` | `RokuUI-Medium.otf` | 20 px |
| `roku_medium_24` | `RokuUI-Medium.otf` | 24 px |
| `roku_medium_28` | `RokuUI-Medium.otf` | 28 px |
| `roku_medium_32` | `RokuUI-Medium.otf` | 32 px |
| `roku_medium_33` | `RokuUI-Medium.otf` | 33 px |
| `roku_medium_34` | `RokuUI-Medium.otf` | 34 px |
| `roku_medium_35` | `RokuUI-Medium.otf` | 35 px |
| `roku_medium_36` | `RokuUI-Medium.otf` | 36 px |
| `roku_medium_38` | `RokuUI-Medium.otf` | 38 px |
| `roku_bold_32` | `RokuUI-Bold.otf` | 32 px |

Regenerate example:

```bash
npx --yes lv_font_conv \
  --font fonts/source/RokuUI-Bold.otf \
  --size 32 \
  --bpp 4 \
  --format lvgl \
  --lv-font-name roku_bold_32 \
  --lv-include lvgl.h \
  -r 0x20-0x7E \
  -o fonts/generated/roku_bold_32.c
```

The generated C files are compiled into both the simulator and device builds.
