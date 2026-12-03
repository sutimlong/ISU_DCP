# ISU DCP

[![ci](https://github.com/sutimlong/ISU_DCP/actions/workflows/ci.yml/badge.svg)](https://github.com/sutimlong/ISU_DCP/actions/workflows/ci.yml)

把影片、聲音與字幕製作成符合 **SMPTE DCP（RDD 52 Bv2.1）** 放映標準的數位電影封裝（Digital Cinema Package）。

專案有兩個部分：

- **`dcpmaker`**：命令列工具（C++20），負責編碼、封裝、簽章與驗證。
- **ISU DCP**：macOS 原生 App（SwiftUI），一步一步帶你完成同樣的流程；所有工作都交給 `dcpmaker`。

完整的規格、設計決策與已知陷阱在 [SPEC.md](SPEC.md)。

## 目前狀態

階段 1（MVP）已完成：**2K、未加密的 SMPTE DCP**，以內建驗證器與 ClairMeta 檢查零錯誤。

| 已完成 | 尚未做 |
|---|---|
| 2K Flat（1998×1080）、2K Scope（2048×858），24 fps | 加密、KDM／DKDM |
| 5.1／7.1 聲音、SRT 字幕（含中文） | 3D、HFR、HDR、IAB、Interop 輸出 |
| CPL／PKL 簽章、Bv2.1 驗證 | Linux／Windows 圖形介面 |
| macOS App，可打包成給其他 Mac 用的 DMG | Apple 簽章與公證（需要開發者帳號） |

4K 畫幅（3996×2160、4096×1716）可以選，但還沒經過驗收測試。

> 交付前請務必用播放軟體與實際的影院伺服器測試。這個專案仍在開發中，不保證任何一台伺服器都能播放。

**已知問題**：目前只在 macOS（Apple Silicon、Homebrew）上建置並通過全部測試。Linux 尚未建置成功：Ubuntu 24.04 內建的 FFmpeg 6.1 沒有程式用到的 `AV_PIX_FMT_FLAG_XYZ`，編譯會失敗，所以上方的 CI 標章目前是紅的。

## 功能

- **影像**：以 FFmpeg 讀取影片檔或圖片序列；置中補黑或裁切到 Flat／Scope 畫幅；Rec.709、P3 轉 XYZ（ST 428-1）；以 OpenJPEG 編碼 JPEG 2000，逐格檢查 codestream 與位元組上限。
- **聲音**：轉成 48 kHz／24-bit；5.1、7.1（可含 HI／VI-N）對應到 SMPTE Configuration 4（16 聲道）並寫入 MCA 標籤。
- **字幕**：SRT 轉 SMPTE ST 428-7 Timed Text；字型子集化；檢查字型是否涵蓋每一個字（中文字幕缺字時會直接擋下）。
- **封裝**：以 asdcplib 寫 MXF；產生 CPL、PKL、ASSETMAP、VOLINDEX；ST 429-16 metadata；ISDCF 命名；依長度分段（reel）。
- **簽章**：自行產生符合 ST 430-2 的憑證鏈，以 XML-DSig 簽 CPL 與 PKL。
- **驗證**：內建 Bv2.1 規則引擎（XSD、雜湊、MXF、J2K、聲音、字幕、簽章），可另外呼叫 ClairMeta；輸出 JSON 與 HTML 報告。

## macOS App

App 只有一個視窗，專案依七個步驟進行：影像 → 聲音 → 字幕 → 影片資訊 → 標記 → 製作 → 驗證。

匯入影片後可以直接預覽它在銀幕畫幅中的構圖，並從預覽畫面設定標記：

![步驟 5：從預覽設定標記](docs/images/step5-markers.png)

製作時顯示每個階段的進度，完成後自動驗證：

![步驟 6：製作中](docs/images/step6-build-running.png)

![步驟 7：驗證結果](docs/images/step7-verify.png)

預覽用來確認構圖與找位置，不做 XYZ 色彩轉換，不能用來判斷顏色。

## 建置

需要 CMake 3.25 以上、Ninja、支援 C++20 的編譯器、Python 3（測試另外需要 `fonttools` 套件與 `ffmpeg` 指令）。持續整合的設定（[.github/workflows/ci.yml](.github/workflows/ci.yml)）就是可重現的建置步驟。

### macOS（Homebrew）

```bash
brew install cmake ninja pkg-config ffmpeg openjpeg harfbuzz openssl@3 nlohmann-json
python3 -m pip install fonttools          # Homebrew 的 Python 要加 --break-system-packages，或改用虛擬環境
python3 -I tools/fetch_schemas.py         # 下載驗證用的 XML schema（固定版本，檢查 SHA-256）
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

### Linux（Ubuntu 24.04，使用 vcpkg）

以下是 CI 使用的步驟；如「已知問題」所述，目前會在編譯階段失敗，待修正。

```bash
sudo apt-get install -y ninja-build pkg-config ffmpeg \
  libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev \
  libopenjp2-7-dev libharfbuzz-dev libxml2-dev python3-fonttools
git clone --depth 1 https://github.com/microsoft/vcpkg && ./vcpkg/bootstrap-vcpkg.sh -disableMetrics
export VCPKG_ROOT="$PWD/vcpkg"
python3 -I tools/fetch_schemas.py
cmake --preset vcpkg
cmake --build --preset vcpkg
ctest --preset vcpkg
```

asdcplib 會在建置時從固定版本的原始碼編譯，不需要另外安裝。SMPTE 的 XML schema 不隨本儲存庫散布，由 `tools/fetch_schemas.py` 下載到 `schemas/`。

> **關於 FFmpeg**：Homebrew 與多數發行版的 FFmpeg 是以 GPL 選項編譯的。`dev` 與 `vcpkg` 兩個 preset 允許這樣的 FFmpeg，只供本機開發使用，**做出來的執行檔不可散布**。`release` 與 `dist` preset 會拒絕 GPL 的 FFmpeg；要散布請用下面「打包給其他 Mac」的做法，它會自行編譯 LGPL 版本。

### macOS App

需要 macOS 14 以上與 Swift 6 工具鏈（Xcode 16 以上）。先建好 `dcpmaker`，再執行：

```bash
cmake --build --preset dev --target dcpmaker_app
open "build/dev/ISU DCP.app"
```

這個 bundle 內含上面建好的 `dcpmaker`，同樣只供本機開發使用，不可散布。

### 打包給其他 Mac

```bash
gui/macos/build_dist.sh
```

產出 `build/dist/ISU-DCP-<版本>-arm64.dmg`：一個不依賴 Homebrew、可以拿到其他 Apple Silicon Mac（macOS 14 以上）使用的 App。腳本會：

1. 以 `tools/build_macos_deps.sh` 從固定版本的原始碼（檢查 SHA-256）編譯 OpenSSL、OpenJPEG、HarfBuzz 與 **LGPL 版的 FFmpeg**（不啟用任何 GPL 或 nonfree 選項，只保留讀檔與解碼）。
2. 以 `dist` preset 建置 `dcpmaker` 並跑完整測試。
3. 把 FFmpeg 的動態程式庫放進 App 的 `Contents/Frameworks`，並檢查 App 內沒有任何東西指向這台電腦的路徑、每個執行檔都能在 macOS 14 啟動。
4. 附上各第三方元件的授權條款（`Contents/Resources/Licenses`），做成 DMG。

這個 App 只有 ad-hoc 簽章，**沒有 Apple 開發者簽章與公證**。別人下載後第一次開啟會被 macOS 擋下，需要到「系統設定 → 隱私權與安全性」按「仍要打開」（DMG 裡的「請先讀我.txt」有說明）。要免除這一步，需要 Apple Developer 帳號來簽章並公證。

## 使用命令列工具

以下假設 `dcpmaker` 在 `PATH` 中（建置後位於 `build/dev/dcpmaker`）。

```bash
# 只需要做一次：建立簽章用的憑證
dcpmaker cert init

# 建立專案並加入素材
dcpmaker new film.dcpmaker --title "海港" --isdcf-title HAIGANG \
  --studio ISU --facility ISU --territory TW \
  --kind short --container 2k-flat --sound-language zh
dcpmaker add film.dcpmaker video picture.mov
dcpmaker add film.dcpmaker audio sound.wav
dcpmaker add film.dcpmaker subtitle zh.srt --language zh --font NotoSansTC-Regular.ttf

# 編碼、封裝（含簽章）、驗證
dcpmaker encode film.dcpmaker
dcpmaker package film.dcpmaker
dcpmaker verify dcp/HAIGANG_SHR-1_F_ZH-ZH_TW_51_2K_ISU_20261203_ISU_SMPTE_OV
```

幾點說明：

- 片名不含英文字母時，必須用 `--isdcf-title` 提供 ISDCF 命名用的英文片名；`--studio` 與 `--facility` 是 2 到 4 個大寫英數字。
- DCP 預設放在專案檔旁邊的 `dcp/<ISDCF 名稱>/`；名稱中的日期是製作當天。
- 劇情長片（`--kind feature`）需要 FFEC 與 FFMC 標記：`dcpmaker add film.dcpmaker marker FFEC <格數>`。
- DCP 只用整數影格率：23.976 的來源會改標為 24 fps（不增減影格，聲音與字幕時間跟著調整）。
- 字型必須涵蓋字幕中的每一個字；可以先用 `dcpmaker probe zh.srt --font <字型檔>` 檢查。
- `dcpmaker verify <DCP 資料夾>` 可以檢查任何 DCP，加上 `--html report.html` 輸出報告。
- 簽章金鑰庫的位置與密語由環境變數 `DCPMAKER_KEYSTORE`、`DCPMAKER_KEY_PASSPHRASE` 指定。

不加參數執行 `dcpmaker` 會列出所有指令。專案檔是 JSON，格式見 [docs/project.schema.json](docs/project.schema.json)；App 與命令列工具使用同一份專案檔。

## 目錄

| 路徑 | 內容 |
|---|---|
| `include/`、`src/` | 核心程式庫與 `dcpmaker`：輸入、影像、J2K、聲音、字幕、封裝、簽章、驗證 |
| `gui/macos/` | macOS App（Swift 套件）與打包腳本（`build_app.sh`、`build_dist.sh`） |
| `tests/` | 單元測試與命令列端到端測試 |
| `tools/` | 下載 schema、產生測試素材、ClairMeta 檢查、編譯發行用相依套件等腳本 |
| `docs/` | 專案檔 schema 與截圖 |
| `SPEC.md` | 規格、里程碑、測試策略、已知陷阱 |

## 授權

本儲存庫目前**沒有附授權條款**（LICENSE）。在加入授權條款之前，原始碼僅供閱讀參考。

使用的第三方元件與其授權：

| 元件 | 授權 | 用途 |
|---|---|---|
| [asdcplib](https://github.com/cinecert/asdcplib) | BSD-3-Clause | MXF 讀寫 |
| OpenJPEG | BSD-2-Clause | JPEG 2000 編碼 |
| FFmpeg | LGPL（動態連結） | 讀取影音素材 |
| OpenSSL | Apache-2.0 | 雜湊、憑證、簽章 |
| HarfBuzz | MIT | 字型子集化 |
| libxml2 | MIT | XML 與 XSD 驗證 |
| nlohmann/json | MIT | JSON |
| Catch2 | BSL-1.0 | 測試 |

本專案不連結 libdcp 或 DCP-o-matic 的程式碼（GPL）；它們與 ClairMeta 只作為外部驗證工具使用。
