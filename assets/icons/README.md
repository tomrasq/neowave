# UI icons

Lucide 1.77.0 SVGs (ISC license, see `LICENSE`) used by the Neowave UI.

To regenerate `assets/icon_atlas.rgba` and `include/gfx/icon_atlas.h`:

```sh
python3 -m pip install resvg-py Pillow
python3 tools/build_icon_atlas.py
```

The generated atlas is committed. The application loads it as a plain RGBA
texture at startup, so no SVG library is needed at build or runtime.
