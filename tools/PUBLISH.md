# How a release is made

Names: every release file starts with `F4U_HD_`. Two release kinds: the **latest** (`app-...`: installer and the small files) and a **data release** (`data-v...`: the big volumes). The installer reads the small files from `releases/latest/download/` and the volumes from the `base` address written in `F4U_HD_assets_x<N>.json`.

## New installer build
1. Raise `#define INSTALLER_BUILD` in `gui/setup_gui.c`, edit `tools/release_files/whatsnew_*.txt` (copied to `F4U_HD_whatsnew_*.txt`).
2. `sh gui/build_gui.sh` -> `gui/F4U_HD_Setup.exe`.
3. `python tools/make_installer_json.py gui/F4U_HD_Setup.exe <dir>` -> `F4U_HD_installer.json` (build, size, SHA-256).
4. Create a new release (it becomes "Latest") that holds ALL the small files again: installer, `F4U_HD_installer.json`, `F4U_HD_hook_x*.json`, `F4U_HD_winmm_x*.dll`, `F4U_HD_manifest_x*.json`, `F4U_HD_assets_x*.json`, `F4U_HD_whatsnew_*.txt`. (`latest/download` only sees the newest release.)

## New drawing hook
`python tools/make_hook_assets.py <version> <folder with winmm_hd_x18/24/36.dll> <dir>` and a new latest release as above. The big volumes are not touched; the installer downloads only the 0.1 MB hook of an installed scale.

## New picture data
`python tools/make_assets.py --scale N --base https://github.com/<owner>/<repo>/releases/download/data-v<version> ...` makes the volumes and `F4U_HD_assets_xN.json` / `F4U_HD_manifest_xN.json`; upload the volumes to a new release `data-v<version>`, the json files to a new latest release.
