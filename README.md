# F4U AI HD

AI-upscaled picture layer for the OEM original client of Fantasy for You, as an optional add-on. Made by **CA** (nickname).

- Works with the OEM original client on the C and P servers; using it does not change how you start the server launcher. In the game, **End** switches the AI upscale on and off. **New: an FPS line under the in-game clock; 30 is the highest speed the OEM game supports (so 30 = full speed).**
- Three scales: **A = x18** (screens up to 1080 lines), **B = x24** (2560x1440), **C = x36** (3840x2160). The installer (`F4U_HD_Setup.exe`, Traditional Chinese by default, English selectable; Windows 7 SP1 to 11, 32/64-bit) shows your screen, recommends a scale, lets you choose, previews before / after pictures, and only then downloads and installs. It also shows the installed version and offers updates.
- The add-on is two things in the game folder: `winmm.dll` (a drawing hook) and the folder `f4u_hd` (AI-upscaled pictures). The client is not modified; the installer's Remove button deletes both and restores any `winmm.dll` it had to keep.
- It does not connect to any game server, does not touch network packets and does not speed the client up. It contains no original game files.

## Screenshot of the installer (Traditional Chinese) / 安裝程式畫面（繁體中文）

![F4U AI HD installer](docs/screenshot_zh-TW.png)

## License and use

- The **source code** in this repository (installer, asset builder) is under the MIT License (`LICENSE`).
- The **AI-upscaled pictures** (the `F4U_HD_x*` release data and the pictures in `gui/preview_emb/`) are derivatives of the game's own pictures. They are **not** covered by the MIT License. They are provided for academic reference and personal use with the game you already have only, and must **not** be sold or used for any commercial purpose. The author also asks that this project as a whole not be sold. The game itself and its pictures belong to their owners.

## Antivirus warnings

`F4U_HD_Setup.exe` and `winmm.dll` are not code-signed yet, so some antivirus programs warn about them or quarantine them, although the installer is built from the source in `gui/` (`sh gui/build_gui.sh`; MinGW, 32-bit) and `winmm.dll` is a drawing hook that does not touch the network. If it happens: compare the SHA-256 with the one in the release notes, restore the file from quarantine and add the installer folder and the game folder to the exclusions, or use the plain-text `.cmd` scripts of an unpacked package; please also report the false positive to your antivirus vendor.

## Status

**Public.** The operators of the C and P servers have been told and agreed. Download `F4U_HD_Setup.exe` from the latest release (Releases page, right side of this page); its SHA-256 is in the release notes. The other release files are downloaded by the installer itself.

## Files

- `gui/` : source of the installer (`setup_gui.c`, `lzmadec.h` = a small LZMA decoder written from the public specification, `setup_gui.rc` = icon and version information, `f4uhd_ico01.ico`, `preview_emb/` = the before / after pictures built into the installer, `build_gui.sh`).
- `make_hook_assets.py` : makes the small drawing-hook files of a release (`winmm_x<N>.dll` and `hook_x<N>.json` with version and SHA-256); the installer downloads them after the big volumes and replaces `winmm.dll`, and can update only them later.
- `make_installer_json.py`, `release_files/` : `F4U_HD_installer.json` (build number, size, SHA-256 of the installer) and the "What's new" texts of a release. Every time it starts, the installer reads them: a higher build replaces the installer by itself, and the data and hook versions are checked.
- `make_assets.py` : makes the download volumes of a scale (many independent LZMA streams cut into volumes below 2 GiB, SHA-256 per volume).
- Release assets: `F4U_HD_Setup.exe`, and per scale `manifest_x<N>.json`, `assets_x<N>.json`, `F4U_HD_x<N>_<version>.lzma.NNN`.

## 授權與用途

- 本儲存庫的**原始碼**（安裝程式、壓縮檔產生程式）採用 MIT 授權（見 `LICENSE`）。
- **AI 放大圖片**（Release 裡的 `F4U_HD_x*` 資料，以及 `gui/preview_emb/` 裡的對照圖）是遊戲原圖的衍生品，**不**適用 MIT 授權，僅供學術參考，以及搭配你自己已有的遊戲個人使用，**不得販售，也不得作任何商業用途**。作者也請求不要把整個專案拿去販售。遊戲本身和它的圖片屬於原權利人。

## 說明

給 OEM 原裝客戶端用的選用 AI 放大畫質外掛，製作：**CA**。C 服、P 服都已測試，啟動 Launcher 的方法不變；進遊戲按 **End** 鍵可以開關。**新增 FPS 顯示（遊戲時間下方），30 為 OEM 遊戲最高支持的速度。**安裝程式會偵測螢幕解析度、建議 A / B / C 倍數、提供前後對照預覽，由你選擇後才開始下載。C、P 都已知情並同意公開。到 Releases 頁面下載最新版的 `F4U_HD_Setup.exe`，SHA-256 寫在發佈說明裡；其他檔案由安裝程式自己下載。
