# F4U AI HD

AI-upscaled picture layer for the OEM original client of Fantasy for You, as an optional add-on. Made by **CA** (nickname).

- Works with the OEM original client on the C and P servers; using it does not change how you start the server launcher. In the game, **End** switches the AI upscale on and off.
- Three scales: **A = x18** (screens up to 1080 lines), **B = x24** (2560x1440), **C = x36** (3840x2160). The installer (`F4U_HD_Setup.exe`, Traditional Chinese by default, English selectable; Windows 7 SP1 to 11, 32/64-bit) shows your screen, recommends a scale, lets you choose, previews before / after pictures, and only then downloads and installs. It also shows the installed version and offers updates.
- The add-on is two things in the game folder: `winmm.dll` (a drawing hook) and the folder `f4u_hd` (AI-upscaled pictures). The client is not modified; the installer's Remove button deletes both and restores any `winmm.dll` it had to keep.
- It does not connect to any game server, does not touch network packets and does not speed the client up. It contains no original game files.

## Antivirus warnings

`F4U_HD_Setup.exe` and `winmm.dll` are not code-signed yet, so some antivirus programs warn about them or quarantine them, although the installer is built from the source in `gui/` (`sh gui/build_gui.sh`; MinGW, 32-bit) and `winmm.dll` is a drawing hook that does not touch the network. If it happens: compare the SHA-256 with the one in the release notes, restore the file from quarantine and add the installer folder and the game folder to the exclusions, or use the plain-text `.cmd` scripts of an unpacked package; please also report the false positive to your antivirus vendor.

## Status

**Private test repository.** Nothing here is public until the operators of the C and P servers have agreed.

## Files

- `gui/` : source of the installer (`setup_gui.c`, `lzmadec.h` = a small LZMA decoder written from the public specification, `setup_gui.rc` = icon and version information, `make_icon.py`, `build_gui.sh`).
- `make_assets.py` : makes the download volumes of a scale (many independent LZMA streams cut into volumes below 2 GiB, SHA-256 per volume).
- Release assets: `F4U_HD_Setup.exe`, and per scale `manifest_x<N>.json`, `assets_x<N>.json`, `F4U_HD_x<N>_<version>.lzma.NNN`.

## 說明

給 OEM 原裝客戶端用的選用 AI 放大畫質外掛，製作：**CA**。C 服、P 服都已測試，啟動 Launcher 的方法不變；進遊戲按 **End** 鍵可以開關。安裝程式會偵測螢幕解析度、建議 A / B / C 倍數、提供前後對照預覽，由你選擇後才開始下載。目前是私人測試儲存庫，等 C、P 同意後才會公開。
