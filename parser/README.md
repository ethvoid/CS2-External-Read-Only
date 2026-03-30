# VPK + KV3 Parser

This folder contains a standalone parser:

- `vpk_kv3_parser.cpp`

## What it does

- Finds `pak01_dir.vpk` automatically (or uses a path argument).
- Opens and parses the VPK directory tree.
- Parses map-related entries under `maps/` and prints unique map tokens.
- Parses weapon icon entries under:
  - `panorama/images/icons/equipment/`
  - `panorama/images/econ/weapons/base_weapons/`
- Opens compiled icon payloads (`.vsvg_c`, `.vtex_c`) and performs KV3-oriented parsing:
  - Detects KV3-like text markers.
  - Extracts quoted KV3 key/value pairs (best effort).
  - Detects embedded SVG payloads when present.

## Build (MSVC)

Menu-driven build UI:

```powershell
cd C:\Users\user\Desktop\project69\Source\parser
.\build.bat
```

Direct `cl` command:

```powershell
cd C:\Users\user\Desktop\project69\Source\parser
cl /std:c++20 /EHsc /W4 /O2 vpk_kv3_parser.cpp /Fe:vpk_kv3_parser.exe
```

## Run

Auto-find VPK:

```powershell
.\vpk_kv3_parser.exe
```

Explicit VPK path:

```powershell
.\vpk_kv3_parser.exe "C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game\csgo\pak01_dir.vpk"
```

You can also set:

```powershell
$env:PROJECT69_CS2_PAK_PATH = "C:\...\pak01_dir.vpk"
```
