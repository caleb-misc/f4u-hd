# F4U AI HD（AI 放大畫質外掛）

給 Fantasy for You **OEM 原裝客戶端**用的選用 AI 放大畫質外掛，製作：**CA**（暱稱）。English version below / 英文版在下方。

- 可搭配 C 服、P 服的 OEM 原裝客戶端使用，啟動 Launcher 的方法不變。進遊戲按 **End** 鍵可以開關 AI 放大。**新增：遊戲時間下方的 FPS 顯示；30 是 OEM 遊戲最高支持的速度（30 即全速）。**
- 三種倍率：**A = x18**（螢幕高度 1080 以下）、**B = x24**（2560x1440）、**C = x36**（3840x2160）。安裝程式（`F4U_HD_Setup.exe`，預設繁體中文，可切換英文；Windows 7 SP1 到 11，32／64 位元）會偵測你的螢幕、建議倍率、讓你選擇、顯示前後對照預覽，確認後才開始下載與安裝。它也會顯示已安裝的版本，並提供更新。
- 外掛由兩樣東西組成，都放在遊戲資料夾：`winmm.dll`（繪圖 hook）和 `f4u_hd` 資料夾（AI 放大圖片）。客戶端本身不會被修改；安裝程式的「移除」按鈕會刪除這兩樣，並還原它當初為了安裝而保留的 `winmm.dll`。
- 它不會連到任何遊戲伺服器、不碰網路封包，也不會讓客戶端變快。內容不含任何遊戲原始檔案。

## 安裝程式畫面（繁體中文）

![F4U AI HD installer](docs/screenshot_main_b12_zh-TW.png)

裝了多個倍率時，按「移除」會跳出這個視窗：保留目前使用的版本，並讓你勾選要移除哪些其他倍率。

![移除其他倍數視窗](docs/screenshot_remove_zh-TW.png)

「其他調整」視窗：地圖線粗度（按鈕或 1.0 到 3.0 的滑桿，超過 1.5 會紅字提醒）、系統游標、游標殘影、地面光照平滑，每一項都說明用途並顯示目前設定；螢幕較小時視窗可以捲動。

![其他調整視窗](docs/screenshot_tweaks_b12_zh-TW.png)

## 授權與用途

- 本儲存庫的**原始碼**（安裝程式、壓縮檔產生程式）採用 MIT 授權（見 `LICENSE`）。
- **AI 放大圖片**（Release 裡的 `F4U_HD_x*` 資料，以及 `gui/preview_emb/` 裡的對照圖）是遊戲原圖的衍生品，**不**適用 MIT 授權，僅供學術參考，以及搭配你自己已有的遊戲個人使用，**不得販售，也不得作任何商業用途**。作者也請求不要把整個專案拿去販售。遊戲本身和它的圖片屬於原權利人。

## 防毒軟體警告

`F4U_HD_Setup.exe` 和 `winmm.dll` 目前沒有數位簽章，所以部分防毒軟體會警告或隔離它們。安裝程式可由 `gui/` 的原始碼自行建置（`sh gui/build_gui.sh`；MinGW，32 位元），`winmm.dll` 是不碰網路的繪圖 hook。遇到這種情況：把檔案的 SHA-256 與發佈說明裡的比對；從隔離區還原檔案，並把安裝程式資料夾和遊戲資料夾加入排除清單；或使用解壓縮套件裡的純文字 `.cmd` 腳本。也請向你的防毒軟體廠商回報誤判。

## 狀態

**已公開。** C 服、P 服的營運者都已知情並同意。請到最新 Release（本頁右側的 Releases）下載 `F4U_HD_Setup.exe`，它的 SHA-256 寫在發佈說明裡；其他檔案由安裝程式自己下載。

## 檔案

- `gui/`：安裝程式的原始碼（`setup_gui.c`；`lzmadec.h` 是依公開規格寫的小型 LZMA 解碼器；`setup_gui.rc` 是圖示與版本資訊；`f4uhd_ico01.ico`；`preview_emb/` 是內建於安裝程式的前後對照圖；`build_gui.sh`）。
- `tools/`：製作 Release 用的腳本。`make_assets.py`（某個倍率的下載分卷：獨立的 LZMA 串流，切成 2 GiB 以下的分卷，每卷有 SHA-256）、`make_hook_assets.py`（小型的繪圖 hook 檔案）、`make_installer_json.py`（`F4U_HD_installer.json`：安裝程式的版本號、大小、SHA-256）、`release_files/`（「新功能」文字）。`tools/PUBLISH.md` 列出發佈步驟。
- `docs/`：本頁用的截圖（安裝程式畫面、移除其他倍數視窗）。

## 檔案放在哪裡

所有 Release 檔案的名稱都以 `F4U_HD_` 開頭。Release 有兩種：

- **最新 Release**（`app-...`，「Latest」標籤指向的那個）：安裝程式 `F4U_HD_Setup.exe`（玩家只需要這個檔案）、`F4U_HD_installer.json`（安裝程式版本）、`F4U_HD_hook_x<N>.json` 與 `F4U_HD_winmm_x<N>.dll`（各倍率的小型繪圖 hook）、`F4U_HD_manifest_x<N>.json` 與 `F4U_HD_assets_x<N>.json`（資料版本與它的分卷；`base` 指出分卷放在哪個 Release）、`F4U_HD_whatsnew_*.txt`。安裝程式用 `releases/latest/download/<檔名>` 讀取這些檔案。
- **資料 Release**（`data-v...`）：大型分卷 `F4U_HD_x<N>_<version>.lzma.NNN`。只更新安裝程式或 hook 時，它們維持不動；安裝程式會自己下載，沒有人需要手動下載。

---

# F4U AI HD (English)

AI-upscaled picture layer for the OEM original client of Fantasy for You, as an optional add-on. Made by **CA** (nickname).

- Works with the OEM original client on the C and P servers; using it does not change how you start the server launcher. In the game, **End** switches the AI upscale on and off. **New: an FPS line under the in-game clock; 30 is the highest speed the OEM game supports (so 30 = full speed).**
- Three scales: **A = x18** (screens up to 1080 lines), **B = x24** (2560x1440), **C = x36** (3840x2160). The installer (`F4U_HD_Setup.exe`, Traditional Chinese by default, English selectable; Windows 7 SP1 to 11, 32/64-bit) shows your screen, recommends a scale, lets you choose, previews before / after pictures, and only then downloads and installs. It also shows the installed version and offers updates.
- The add-on is two things in the game folder: `winmm.dll` (a drawing hook) and the folder `f4u_hd` (AI-upscaled pictures). The client is not modified; the installer's Remove button deletes both and restores any `winmm.dll` it had to keep.
- It does not connect to any game server, does not touch network packets and does not speed the client up. It contains no original game files.

## License and use

- The **source code** in this repository (installer, asset builder) is under the MIT License (`LICENSE`).
- The **AI-upscaled pictures** (the `F4U_HD_x*` release data and the pictures in `gui/preview_emb/`) are derivatives of the game's own pictures. They are **not** covered by the MIT License. They are provided for academic reference and personal use with the game you already have only, and must **not** be sold or used for any commercial purpose. The author also asks that this project as a whole not be sold. The game itself and its pictures belong to their owners.

## Antivirus warnings

`F4U_HD_Setup.exe` and `winmm.dll` are not code-signed yet, so some antivirus programs warn about them or quarantine them, although the installer is built from the source in `gui/` (`sh gui/build_gui.sh`; MinGW, 32-bit) and `winmm.dll` is a drawing hook that does not touch the network. If it happens: compare the SHA-256 with the one in the release notes, restore the file from quarantine and add the installer folder and the game folder to the exclusions, or use the plain-text `.cmd` scripts of an unpacked package; please also report the false positive to your antivirus vendor.

## Status

**Public.** The operators of the C and P servers have been told and agreed. Download `F4U_HD_Setup.exe` from the latest release (Releases page, right side of this page); its SHA-256 is in the release notes. The other release files are downloaded by the installer itself.

## Files

- `gui/`: source of the installer (`setup_gui.c`, `lzmadec.h` = a small LZMA decoder written from the public specification, `setup_gui.rc` = icon and version information, `f4uhd_ico01.ico`, `preview_emb/` = the before / after pictures built into the installer, `build_gui.sh`).
- `tools/`: the scripts that make a release. `make_assets.py` (download volumes of a scale: independent LZMA streams cut into volumes below 2 GiB, SHA-256 per volume), `make_hook_assets.py` (the small drawing-hook files), `make_installer_json.py` (`F4U_HD_installer.json`: build number, size and SHA-256 of the installer), `release_files/` (the "What's new" texts). `tools/PUBLISH.md` lists the steps.
- `docs/`: screenshots for this page (the installer window, the Remove-other-scales window, the Other-tweaks window).

## Where the files are

All release files have names that start with `F4U_HD_`. There are two kinds of releases:

- **The latest release** (`app-...`, the one the "Latest" label points to): the installer `F4U_HD_Setup.exe` (the only file a player needs), `F4U_HD_installer.json` (installer build), `F4U_HD_hook_x<N>.json` + `F4U_HD_winmm_x<N>.dll` (the small drawing hook per scale), `F4U_HD_manifest_x<N>.json` + `F4U_HD_assets_x<N>.json` (the data version and its volumes; `base` says in which release the volumes are), `F4U_HD_whatsnew_*.txt`. The installer reads these with `releases/latest/download/<name>`.
- **A data release** (`data-v...`): the big volumes `F4U_HD_x<N>_<version>.lzma.NNN`. They stay as they are when only the installer or the hook is updated; the installer downloads them by itself, nobody needs to download them by hand.
