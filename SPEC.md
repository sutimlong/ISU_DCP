# 開發規格：符合 SMPTE Bv2.1 放映標準的 DCP 製作工具

> 本專案的正式規格。第 0 節的決策已於 2026-12-03 確認採用預設值（閉源 BSD 類元件、C++20 + CMake、先 CLI、JSON 專案檔、Linux 優先、OpenJPEG、Python 3）。

---

## 工作原則（請嚴格遵守）

1. **標準優先於猜測**：凡是 MXF UL、XML namespace、XSD 結構、KDM 格式，一律以標準原文或 asdcplib 原始碼為依據，**禁止自行編造 UL 或 namespace**。不確定時，先停下來說明需要查哪份文件的哪一節（SMPTE 標準自 2026 年 6 月起已免費開放，DCI 文件向來免費）。
2. **輸出目標預設為 SMPTE DCP + RDD 52 Bv2.1**；Interop 只做為選用的相容輸出。
3. **每個階段都要能跑、能測、能驗證**：每完成一個里程碑，就要產出一個實際的測試 DCP，並用內建驗證器 + ClairMeta 檢查，全部通過才進入下一階段。
4. **先寫測試再寫功能**：關鍵數學（色彩轉換、位元組上限、音訊樣本數、Hash）都要有單元測試。
5. 遇到規範彼此衝突（例如 Netflix 與 Deluxe 的交付規格不同），不要寫死規則，改做成「交付規格 Preset」。
6. 每完成一段工作，簡短回報：做了什麼、怎麼驗證、還剩哪些風險。

---

## 0. 專案決策

| 項目 | 採用 | 可選項 |
|---|---|---|
| 授權模式 | **閉源/可商用：只用 BSD 類元件**（asdcplib + OpenJPEG），不連結 libdcp / DCP-o-matic 程式碼，只參考其行為 | 開源 GPL：可直接使用 libdcp |
| 核心語言 | **C++20 + CMake** | Rust（以 FFI 綁 asdcplib） |
| 介面 | **先 CLI，後 GUI**：macOS 用 SwiftUI 原生 App（只呼叫 CLI，見 §3「macOS GUI」）；Linux / Windows 用 Qt 6（階段 3） | 只做 CLI；Web 前端；全平台 Qt |
| 專案檔格式 | **JSON** | YAML |
| 目標平台 | **Linux 優先，再支援 Windows / macOS** | 單一平台 |
| JPEG 2000 編碼器 | **OpenJPEG（預設）**，保留抽象介面接 Kakadu / Grok / nvJPEG2000 | — |
| 腳本/驗證自動化 | **Python 3** | — |

---

## 1. 系統架構

```
┌──────────────────────────────────────────────┐
│  介面層：CLI（批次/算圖農場） / macOS SwiftUI App / Qt GUI / JSON 專案檔 │
├──────────────────────────────────────────────┤
│  1. 輸入/解碼層   FFmpeg(libav*)、OpenImageIO/OpenEXR、字幕解析器 │
│  2. 影像處理層    縮放、補黑、影格率轉換、色彩管理、XYZ 量化、燒入字幕 │
│  3. 編碼層        J2K 編碼器抽象介面 + 執行緒池 + codestream 檢查  │
│  4. 音訊層        重取樣、聲道對應、MCA、Leq(m)/真峰值量測       │
│  5. 封裝層        asdcplib 寫 MXF；自寫 CPL/PKL/ASSETMAP/VOLINDEX │
│  6. 安全層        證書鏈、金鑰庫、XML-DSig、KDM/DKDM、影院證書庫  │
│  7. 驗證/交付層   Bv2.1 規則引擎、ClairMeta 整合、ext3 寫碟       │
└──────────────────────────────────────────────┘
```

依賴：asdcplib（BSD 類）、OpenJPEG（BSD-2）、FFmpeg（LGPL、動態連結）、OpenSSL、xmlsec1 或 OpenSSL + Exclusive C14N、libxml2、fontTools / HarfBuzz subset、SQLite、ClairMeta（外部驗證）。

---

## 2. 必須遵守的技術規格（硬性）

### 2.1 影像

**容器（RDD 52 Table 1）**

| 格式 | 像素 | 允許影格率 | 2D/3D |
|---|---|---|---|
| 2K Flat 1.85 | 1998×1080 | 24、25、48 | 2D/3D |
| 2K Scope 2.39 | 2048×858 | 24、25、48 | 2D/3D |
| 4K Flat | 3996×2160 | 24 | 僅 2D |
| 4K Scope | 4096×1716 | 24 | 僅 2D |

- **禁止使用 Full 容器**（2048×1080、4096×2160）。
- 其他畫幅一律置中補黑放入 Flat/Scope 容器（例：1.78 → 1998×1080 內的 1922×1080）。內建補黑對照表。
- 30/50/60 fps 及 HFR 可做，但要在 UI 和報告中標示「非 Bv2.1 主流、相容性風險」。
- **不支援 drop-frame**（23.976、29.97）：必須轉為整數影格率（例如 23.976→24 加速，音訊同步調整）。
- 3D 依 ST 429-10 左右眼交錯（每個 edit unit 一對 codestream），僅限 2K。

**色彩轉換管線（ST 428-1）**，全程以 32-bit float 線性運算：

1. 依來源 transfer function 線性化（Rec.709/BT.1886 gamma 2.4、sRGB、P3-D65 gamma 2.6、PQ）
2. 3×3 矩陣轉 XYZ
   - Rec.709/D65：`X=0.4124R+0.3576G+0.1805B`、`Y=0.2126R+0.7152G+0.0722B`、`Z=0.0193R+0.1192G+0.9505B`
   - DCI-P3 原色 R(0.680,0.320) G(0.265,0.690) B(0.150,0.060)，DCI 白點 (0.314,0.351)
3. 乘以 `48 / 52.37`
4. 取 `^(1/2.6)`
5. 量化為 12-bit：`CV = round(4095 × (L·XYZ / 52.37)^(1/2.6))`，L = 48 cd/m²，並 clamp 至 0–4095
   - 註：第 3 步與第 5 步是同一個縮放，實作中只套用一次。
- 選項：Bradford 白點適應（D65 → DCI 白）開/關（預設保留 D65 白）；Rec.709 素材的 gamma 2.4→2.6 調整。
- 色彩預設：Rec.709、P3-D65、P3-DCI、XYZ 直通。可選用 OpenColorIO。

**JPEG 2000 編碼（RDD 52 §10.2.1 + DCSS）**

- 符合 ISO/IEC 15444-1 Amd.1 D-Cinema profile：2K `Rsiz=3`、4K `Rsiz=4`
- 影像與 tile 原點 (0,0)；**單一 tile（untiled）**
- Code-block 32×32、code-block style 0
- QCD guard bits：2K = 1、4K = 2
- Decomposition levels：2K ≤ 5、4K ≤ 6
- 2K：progression **CPRL**，**禁止 POC**，每幀**恰好 3 個 tile-part**（每色彩分量一個）
- 4K：主標頭恰一個 POC，兩段 progression 確保 2K 資料先於 4K；每幀**恰好 6 個 tile-part**
- **必須有 TLM marker**
- 位元組上限（以 250 Mb/s 總量、每分量 200 Mb/s 推算）：
  - 24 fps 2K：每幀 ≤ 1,302,083 bytes，每分量 ≤ 1,041,666 bytes
  - 48 fps 2K：每幀 ≤ 651,041 bytes，每分量 ≤ 520,833 bytes
  - 4K：每幀 ≤ 1,302,083 bytes，且其中 2K 部分符合 24 fps 規則
  - 其他影格率：`250,000,000 / 8 / fps`
- 逐幀 rate control（PCRD 截斷），**保證永不超過上限**；預設目標碼率 150 Mb/s，可調 50–250。
- **禁止 HTJ2K 寫入 DCP**（可用於內部中間檔或預覽）。
- 每幀編碼後執行 codestream 檢查器：解析 SIZ/COD/QCD/POC/TLM/SOT，驗證以上每一項。

### 2.2 音訊

- 24-bit PCM、**48 kHz**（Bv2.1 不用 96 kHz）
- 每個 edit unit 的樣本數 = `48000 / fps`（24 fps = 2000、25 fps = 1920），非整除影格率直接拒絕
- 聲道配置：ST 429-2 **Static Container Channel Configuration 4**，16 聲道容器：

| 聲道 | 用途 | 聲道 | 用途 |
|---|---|---|---|
| 1 | L | 9, 10 | 未用 |
| 2 | R | 11 | Lrs（7.1） |
| 3 | C（Mono 放這裡） | 12 | Rrs（7.1） |
| 4 | LFE | 13 | Motion Data |
| 5 | Ls / Lss | 14 | Sync Signal（僅沉浸式） |
| 6 | Rs / Rss | 15 | Sign Language Video |
| 7 | HI | 16 | 未用 |
| 8 | VI-N | | |

- 未用聲道寫入數位靜音；全片聲道配置必須一致。
- **MCA**：Sound Track File 須符合 ST 377-4，含 Audio Channel Label 與 Soundfield Group Label Sub-Descriptors（對應 ST 428-12），**不得含 GroupOfSoundfieldGroupsLabelSubdescriptor**；CPL 的 CompositionMetadataAsset 內需有 MCASubDescriptors（Reg-XML, ST 2001-1）。**MCA 要做成可切換**。
- 響度量測：內建 Leq(m) 與真峰值；預告片 > 85 dB Leq(m)、廣告 > 82 dB Leq(m) 時發出警告。
- 沉浸式音訊（第二階段）：只能**接收、驗證、重新封裝、加密**既有 IAB / Atmos MXF（ST 429-18 frame wrapping、RDD 57 Profile 1 限制、CPL ExtensionMetadata「IAB Profile」=`SMPTE-ST-2098-2:2019-P1`）。**不自行產生 Atmos 母帶**。沉浸式 DCP 仍必須有 Main Sound。

### 2.3 字幕

- SMPTE Timed Text（ST 428-7）XML，經 ST 429-5 包成 MXF，可加密；支援文字 + 嵌入字型、PNG 字幕
- 匯入格式：SRT、ASS、TTML、EBU STL、Interop CineCanvas XML、SMPTE XML
- 硬性限制：
  - `Language` 必填（RFC 5646）；`StartTime` = `00:00:00:00`；字幕軌 EntryPoint = 0
  - 每卷 Timed Text（XML + PNG + 字型）≤ 115 MB；字型 ≤ 10 MB（.ttf）；CCAP XML 建議 ≤ 256 kB
  - Timed Text MXF 的 AssetUUID ≠ ResourceID；ResourceID = XML 的 Id；ContainerDuration = 卷 Duration
  - CPL **不得使用** MainCaption / ClosedSubtitle
  - 若任一卷有 MainSubtitle，**每一卷都要有**（無字幕的卷用 ISDCF Doc 16 空白 Timed Text）
- 建議值（驗證器以警告呈現）：首個字幕 TimeIn ≥ 4 秒；每則 ≥ 15 幀、間隔 ≥ 2 幀；Main subtitle 建議 ≤ 52 字元/行（上限 79）、≤ 3 行；CCAP ≤ 32 字元/行、≤ 3 行
- **CJK 專門處理**：
  1. 自動字型子集化（只保留用到的字符），確保 ≤ 10 MB
  2. 驗證每一個字符都在嵌入字型的 cmap 中，缺字直接報錯並列出字元
  3. 三種模式：文字字幕（預設）、預先點陣化為 PNG、燒入影像（最相容）
- 支援 Ruby 與 3D 字幕（第二階段）。

### 2.4 封裝與 Metadata

- MXF：使用 asdcplib 寫入；三個 partition、KLV、frame wrapping；保持與 ST 377:2004 相容的寫法
- 產出檔案：`VOLINDEX.xml`、`ASSETMAP.xml`（ST 429-9）、`PKL_*.xml`（ST 429-8）、`CPL_*.xml`（ST 429-7）、MXF 檔
- 所有 Id 為 `urn:uuid:` RFC 4122 type 4
- Hash = 檔案 SHA-1 的 base64
- **CPL 必要內容**：
  - `AnnotationText` 存在且等於 `ContentTitleText`
  - `ContentKind`（feature、trailer、advertisement…）
  - 每卷各軌 Duration 相等（含字幕、AuxData）；Reel Duration 由 MainPicture 決定；每卷都要有影像與聲音
  - 每個參照的 track file 都要有 `Hash`
  - feature 必須有 FFEC、FFMC 標記；建議 FFOC = 1、LFOC = 最後一卷 Duration − 1
  - `CompositionMetadataAsset`（ST 429-16）完整填寫，VersionNumber 預設 1
  - ExtensionMetadata：`SMPTE-RDD-52:2020-Bv2.1`
- **PKL**：AnnotationText 必填，單一 CPL 時等於 CPL 的 ContentTitleText
- **Reels**：自動切卷（依時間長度）與手動切卷；整數幀切卷；過短的卷發出警告
- **ISDCF 命名產生器**（Doc 1），例：`TheFilm_FTR-1_F-178_EN-XX_US-PG_51_2K_STUDIO_20260114_DIS_SMPTE_OV`；命名資訊同步寫入 CPL metadata。
- **VF**：只包含新增/替換的資產，CPL 以 UUID 參照 OV 的 track file；ASSETMAP 只列 VF 內實際存在的檔案。

### 2.5 加密、簽章與 KDM

- AES-128-CBC 加密每個 KLV essence（ST 429-6）；**任一軌加密則全部加密**；HMAC-SHA1 + MIC 必須存在
- CPL / PKL 一律 XML-DSig 簽章（enveloped；SMPTE 用 RSA-SHA256，Interop 用 RSA-SHA1），`<Signer>` 與 `<ds:KeyInfo>` 附完整證書鏈。未加密 DCP 也預設簽章。
- 證書（ST 430-2）：X.509v3、RSA 2048、e = 65537、dnQualifier = 公鑰 SHA-1 的 base64、CommonName 含角色（如 CS）、鏈長 ≥ 3。首次啟動自動產生自有證書鏈。
- KDM（ST 430-1）：CPL Id、有效期間（正確處理時區）、收件者 Media Block 證書、RSA-OAEP 包裝每把 content key，整體簽章；ContentAuthenticator **只指向 CPL signer 的 leaf 證書**（ISDCF Doc 5）；「DCI」KDM 只能用於 SMPTE 內容。
- DKDM：發給自己的 KDM 產生器證書。
- 影院證書庫（SQLite）：匯入、驗證、依影院/影廳分組、批次產生 KDM。
- 私鑰以加密金鑰庫保存，並提供安全備份/還原流程。

### 2.6 驗證與交付

- 內建 **Bv2.1 規則引擎**：涵蓋本文件所有硬性規則，輸出 JSON + HTML 報告，區分 Error / Warning / Info
- 所有 XML 以 XSD 驗證；重新計算所有 Hash 與檔案大小
- 可選呼叫 ClairMeta 做第二重驗證
- **ISDCF Doc 3 硬碟寫入**：MBR、單一主分割區 type 0x83、ext2/ext3、**inode 128**（等同 `mkfs -t ext3 -I 128 -m 0`）、≤ 2 TB；DCP 放在根目錄或下一層；寫入後重新比對校驗和。

---

## 3. 開發里程碑

### 階段 1：MVP（2K 未加密 DCP，Bv2.1 零錯誤）
1. 專案骨架：CMake、依賴管理、CI、單元測試、JSON 專案檔 schema
2. 輸入層：FFmpeg 讀取影音、圖片序列
3. 影像層：縮放/補黑、色彩管線（含單元測試）
4. 編碼層：OpenJPEG DCI 2K、執行緒池、codestream 檢查器、位元組上限 rate control
5. 音訊層：48 kHz/24-bit、5.1/7.1 + HI/VI-N → Config 4、MCA
6. 字幕層：SRT → SMPTE Timed Text、子集化、CJK cmap 檢查、空白字幕
7. 封裝層：asdcplib MXF；CPL/PKL/ASSETMAP/VOLINDEX；ST 429-16；ISDCF 命名
8. 簽章：自產證書鏈 + CPL/PKL 簽章
9. 驗證器：Bv2.1 規則引擎 + ClairMeta
10. CLI：`dcpmaker new / add / encode / package / verify`

**驗收**：24 fps 2K Flat 與 Scope 各一支、5.1 + 中文字幕的 2 分鐘測試片；內建驗證器與 ClairMeta 零 Error；DCP-o-matic Player 或 easyDCP Player 正常播放、字幕正確。

### 階段 2：加密/KDM/DKDM、影院證書庫、VF、48 fps 3D、4K、IAB、Interop、交付 Preset、ext3 寫碟
### 階段 3：HFR、HDR、手語/Motion Data、GPU 編碼、Leq(m) 報告、J2K 預覽、DCP 合併與再編輯、Linux/Windows GUI（Qt 6）、Windows/macOS 寫碟

### macOS GUI（提前完成，`gui/macos`）
SwiftUI 原生 App（macOS 14 以上），所有工作都交給 `dcpmaker` CLI，App 本身不連結任何 DCP 程式庫：
- **名稱**：App 叫「ISU DCP」（bundle `ISU DCP.app`、CFBundleName／DisplayName、bundle 內的執行檔、視窗標題與介面文字；程式內以 `AppInfo.name` 為準，`build_app.sh` 的 `NAME` 必須相同，有測試檢查）。以下維持 `dcpmaker` 不變：命令列工具與環境變數、專案副檔名 `.dcpmaker`、bundle identifier `tw.edu.isu.dcpmaker` 與 UTI（偏好設定、鑰匙圈項目、既有專案與檔案關聯因此都不受改名影響）、Swift 套件與模組名（`DCPMaker`／`DCPMakerKit`）、CMake 目標 `dcpmaker_app`。
- **畫面（單一視窗、步驟化）**：整個 App 只有一個主視窗（另有系統慣例的「設定」⌘,），開始畫面 → 專案 → 驗證 DCP 資料夾都在同一個視窗內切換，不另開視窗。專案以七個固定順序的步驟進行：1 影像 → 2 聲音 → 3 字幕 → 4 影片資訊 → 5 標記 → 6 製作 → 7 驗證。左側步驟列顯示每一步的狀態（目前／完成／缺項目／可略過／製作進度）與一行摘要，可自由跳步；底部列固定為「上一步（⌘[）｜提示｜繼續・略過・製作 DCP・停止・查看驗證結果（⌘]）」，該步驟必要項目未齊時「繼續」停用並說明缺什麼。開啟專案時落在第一個還缺項目的步驟（都齊了 → 製作；已有成品 → 驗證）；製作成功後自動前進到驗證。畫幅／比例／影格率／色彩放在影像步驟（就在預覽旁），碼率／分段／輸出資料夾／簽章狀態放在製作步驟。步驟的判定邏輯在 `DCPMakerKit/Flow.swift`（有單元測試），畫面只負責呈現。
- **預覽**：影像步驟與標記步驟內嵌預覽，畫面依 DCP 畫幅顯示（補黑邊或裁切後的樣子）。系統能播的檔案（ProRes／H.264／HEVC 的 MOV／MP4）用 AVFoundation 播放，可播放／暫停、逐格、拖曳（零容差 seek，格數精確）；其餘（MKV、FFV1、圖片序列…）改用 `dcpmaker frame` 逐格解碼成 PNG 顯示。來源第 N 格就是 DCP 第 N 格（dcpmaker 只改標影格率、不增減格），所以標記可直接「設為預覽目前的這一格」。預覽只用來看構圖與找位置，不做 XYZ 色彩轉換，不能拿來判斷顏色。
- **專案檔**：與 CLI 同一份 JSON（`docs/project.schema.json`），新專案副檔名 `.dcpmaker`（UTI `tw.edu.isu.dcpmaker.project`，符合 public.json），`.json` 專案也能開；自動儲存（400 ms）、原子寫入；素材在專案資料夾內時存相對路徑。
- **App ↔ CLI 介面**：`dcpmaker probe <檔案> [--font F]` 輸出 JSON（影片／聲音／SRT／字型）；`encode --progress` 在 stdout 輸出 `progress <picture|sound|subtitles> <done> <total>`（total −1 = 未知）；`verify --json --html` 寫報告到專案旁的 `<名稱>.verify.json/.html`；`dcpmaker frame <檔案|序列樣式> <格數> <out.png> [--width W] [--sequence --rate N --start-number N]` 解出單一來源影格（8-bit RGB PNG，依顯示寬高比縮放、不放大），stdout 輸出 JSON `{file,index,width,height,out}`，格數超過結尾時 exit 1。底層是 `VideoSource::seek(frame)`（下一次 `read()` 回傳指定格）。
- **簽章密語**：存在「鑰匙圈」（service `tw.edu.isu.dcpmaker.keystore`，account = 金鑰庫路徑），以 `DCPMAKER_KEY_PASSPHRASE` 環境變數交給 CLI，不寫入專案檔。
- **建置**：`cmake --build --preset dev --target dcpmaker_app` → `build/dev/ISU DCP.app`（`gui/macos/build_app.sh`，會順手移除改名前的 `DCPMaker.app`；CLI 與 asdcp-info 放 `Contents/Helpers`，schema 與 ClairMeta 腳本放 `Contents/share/dcpmaker`；ad-hoc 簽章）。CLI 仍連結 Homebrew 的 GPL FFmpeg → 只是開發用 bundle，不可散布。
- **可散布的版本**：`gui/macos/build_dist.sh` → `build/dist/ISU-DCP-<版本>-arm64.dmg`（arm64、macOS 14 以上）。流程：`tools/build_macos_deps.sh` 從固定版本原始碼（SHA-256）編譯 OpenSSL、OpenJPEG、HarfBuzz（靜態）與 LGPL 的 FFmpeg（動態、`--disable-autodetect`、只留 demuxer／decoder）到 `build/deps/macos-arm64` → CMake preset `dist`（Release、`CMAKE_OSX_DEPLOYMENT_TARGET=14.0`、`PKG_CONFIG_LIBDIR` 只指向該前綴、`DCP_ALLOW_GPL_FFMPEG=OFF`）→ ctest → `build_app.sh --self-contained`（FFmpeg dylib 放 `Contents/Frameworks`，install name 改成相對於 bundle；有外部路徑、minos 高於 14.0 或 FFmpeg 為 GPL 就拒絕產出；授權條款放 `Contents/Resources/Licenses`）→ DMG（含「Applications」捷徑與「請先讀我.txt」）。只有 ad-hoc 簽章、未公證：沒有 Apple Developer ID。
- **測試**：`gui_macos_kit`（ctest，Swift 單元測試：專案檔來回與 schema 一致、畫面配置與 C++ `place` 相同、時間碼、進度行、報告與 probe 解碼、CLI 定位與執行）；`"ISU DCP.app/Contents/MacOS/ISU DCP" --build-check <專案>` 以與按鈕相同的流程無視窗製作並驗證；`--preview-check <檔案|序列樣式> [--stills] [--start-number N]` 無視窗載入預覽並檢查跳格、播放、逐格的格數；`--snapshot <資料夾> [--project <專案>]` 把每個畫面以淺色／深色輸出成 PNG（每個步驟各一張）。步驟流程、預覽的格數／時間換算、圖片序列計數另有 Swift 單元測試（`FlowTests`）；C++ 端 `[seek]` 測試用長 GOP + B-frame + 23.976 的素材逐格比對，`cli_e2e` 檢查 `frame` 的輸出尺寸與錯誤碼。

---

## 4. 測試策略

- 單元測試：色彩矩陣、量化、位元組上限、音訊樣本數、UUID、SHA-1 base64、ISDCF 命名、字幕時間碼
- Golden file：固定輸入 → 比對 XML 結構（忽略 UUID 與時間戳）
- 負面測試：參考 DCI CTP 故意產生違規 DCP
- 互通測試：DCP-o-matic verifier、ClairMeta、asdcp-info 交叉檢查
- 實機驗收：每階段至少一台真實影院伺服器

## 5. 已知陷阱

- 舊型 Doremi 無法讀取 inode 256 的磁碟
- 新版 ST 377-1 MXF 標頭可能造成舊伺服器問題
- 空白 Timed Text 未依 ISDCF Doc 16 會被 QC 退件
- CCAP > 256 kB 部分系統無法載入
- 字型不含中文字形 → 預覽正常但上機沒字幕
- 字型副檔名非 .ttf 曾被退件
- 各家伺服器 CJK 渲染不一致 → 提供 PNG / 燒入模式
- 4K 3D、60 fps 以上 HFR、HDR 安裝基數小
- 單一幀超過位元組上限就可能讓伺服器報錯
- 連結 libdcp / DCP-o-matic 則整個軟體必須 GPL
- Homebrew 的 ffmpeg 以 `--enable-gpl` 編譯，只能用於開發，發行版須自編 LGPL FFmpeg
- ST 428-7 2010 XSD 的 Font@Effect 預設為 shadow，但正文 6.4.3 說是 none（衝突時以正文為準）→ Effect 一律明寫
- 空白 Timed Text 現依 SMPTE RP 428-22（取代 ISDCF Doc 16）；有廠商（Deluxe）拒收空 Text，且字型須含 .notdef / U+0000 / U+000D / U+0020
- 字幕與字型容量上限的「MB」取 10^6 位元組（較嚴格的解讀）
- ClairMeta 1.6.3 對 RP 428-22 空白字幕（Subtitle 只能有 TimeIn/TimeOut，RP 428-22:2025 §5.5）會因讀 `SpotNumber` 而內部錯誤 → `tools/clairmeta_check.py` 只略過那兩項檢查；若交付方 QC 用 ClairMeta，可能需要「空白字幕加 SpotNumber」的交付 preset（偏離 RP 428-22）
- asdcplib 的 CMake 目標名為 `libasdcp`/`libkumu` 且 PREFIX 為空 → 封存檔是 `libasdcp.a`，不是 `liblibasdcp.a`；寫錯會讓 ExternalProject 每次重建
- Sound MXF 的 ChannelAssignment 與 MCA 子描述子在 `OpenWrite` 之後才加入標頭（與 asdcp-wrap 相同），`Finalize` 重寫標頭時才落地 → 一定要以讀回驗證
- `ScreenAspectRatio` 寫未約分的寬高（`1998 1080`）；約分後（`37 20`）在 XSD 上合法但與業界慣例不同
- CPL 的 XSD 以 `processContents="lax"` 收 ST 429-16 metadata：只載入 CPL XSD 時 metadata 等於沒驗 → 用 `schemas/cpl-validation.xsd` 同時載入兩份 schema（有負面測試保證）
- 測試用固定 IssueDate 可能落在未來，ClairMeta 會判 post-dated 錯誤 → 端到端測試用目前時間
- 聲音整支節目只算一次、再依 reel 切開：逐 reel 各自重取樣會在 reel 邊界不連續，且 `render_sound_track` 為了計算截斷會多讀到結尾後 10 秒
- XML-DSig 的 KeyInfo：ST 430-3 §8.4 不限順序，但 ClairMeta 把第 0 張當葉證書 → 一律葉證書在前、根在後（反序時內建驗證器給 SIG-KEYINFO 警告）
- ClairMeta 要求簽章葉證書的 KeyUsage 同時有 digitalSignature 與 keyEncipherment → 自產葉證書兩者都設
- ClairMeta 把 IssueDate 當成無時區時間來比對證書效期 → 自產證書 notBefore 往前推 1 天；證書效期一律截在 2038-01-19 之前（UTCTime / 32 位元 time_t）
- DCP-o-matic（libdcp）對帶時區的字幕 IssueDate 給「invalid value」警告；ST 428-7 是 xs:dateTime、範例帶時區 → 維持帶時區，列為交付 preset 候選
- ClairMeta 1.6.3 的 `check_subtitle_cpl_language` 用 pycountry 查語言，遇到帶子標籤的 RFC 5646 標籤（`zh-Hant`、`zh-TW`）會內部錯誤 → 若交付 QC 跑 ClairMeta，字幕語言用 `zh`（或 3 字母碼）；dcpmaker 不會擅自改使用者的標籤
- 第一個 reel 短於 4 秒 + 15 格時，RP 428-22 空白字幕只能放在 4 秒前，ClairMeta 與 DCP-o-matic 都會警告「第一句字幕早於 4 秒」→ encode 與內建驗證器同樣給 SUB-FIRST-TIME-IN 警告
- MainMarkers 的 Label 沒有 scope 屬性時只能用 ST 429-7:2006 §8.3.1 Table 4 的 12 個值（FFOC/LFOC/FFTC/LFTC/FFOI/LFOI/FFEC/LFEC/FFOB/LFOB/FFMC/LFMC）
- 簽章金鑰庫備份就是整個資料夾的複本；私鑰只有在設了密語時才以 PKCS#8 + AES-256-CBC 加密，沒有密語的備份等於明文私鑰
- DCP-o-matic（libdcp）的字幕每行 52 / 79「字元」上限看來是以 UTF-8 位元組計：19 個中文字（57 位元組）就會出現「more than 52 characters」警告 → 內建驗證器照字元數算（SUB-LINE-LENGTH），中文每行超過 17 字時預期 DCP-o-matic 會有這個警告；可列為 CJK 交付 preset 候選
- APFS 預設不分大小寫：App 執行檔還叫 `DCPMaker` 時，把 CLI 放進 `Contents/MacOS/dcpmaker` 會直接覆蓋 App 本身的執行檔（現在 App 執行檔叫 `ISU DCP`，規則照舊）→ CLI 放 `Contents/Helpers`，App 找 CLI 時也排除自己（以 inode 比對）
- SF Symbols 的授權不允許用在 App 圖示 → 圖示以 Core Graphics 自繪（`gui/macos/make_icon.swift`）；介面內使用 SF Symbols 沒問題
- 以時間 seek 影片：MOV／MP4 的 demuxer 以 DTS 找關鍵格，有 B-frame 時 DTS 領先 PTS，直接 seek 到目標時間會落在目標「之後」的關鍵格（實測要第 13 格卻拿到第 15 格）→ `VideoSource::seek` 先往前多退 `video_delay + 1` 格、丟掉第一個關鍵格之前的輸出，若該關鍵格仍晚於目標就把退後量加倍重來，再逐格丟到目標 PTS
- `AVPlayerLayer` 的畫面不會被 `cacheDisplay`／離屏截圖擷取 → `--snapshot` 以 `AVAssetImageGenerator` 的靜態影格代替；播放器本身以 `--preview-check`（時間與格數）驗證
- SwiftUI 的 `Text("第 \(n) 格")` 會依地區加千分位（「第 1,151 格」）→ 格數、編號一律用 `Text(verbatim:)`
- Homebrew 的 bottle 以打包當時的 macOS 為最低版本（`minos`，本機為 27.0），而且 FFmpeg 是 GPL 版 → 不能把 Homebrew 的 dylib 塞進 App 散布；發行用的程式庫一律自己從原始碼以 `-mmacosx-version-min=14.0` 編譯（`tools/build_macos_deps.sh`）
- 散布用 bundle 內的 dylib 參照要改成 `@executable_path/../Frameworks`／`@loader_path`，並刪掉連結器留下的絕對 `LC_RPATH`；改完 install name 簽章就失效，arm64 不執行未簽章的程式 → 由內而外重新 ad-hoc 簽章（`build_app.sh --self-contained` 會檢查並拒絕不合格的 bundle）
- 沒有 Developer ID 簽章與公證的 App，別人下載後會被 Gatekeeper 擋下（macOS 15 起不能再用右鍵「打開」繞過，要到「系統設定 → 隱私權與安全性」按「仍要打開」）；開發機若關閉了 Gatekeeper（`spctl` 顯示 `override=security disabled`）就看不到這個行為
- App 內附 SMPTE 的 XSD（驗證用，與 ClairMeta、DCP-o-matic 的做法相同）；儲存庫本身不含這些檔案。正式對外散布前應確認 SMPTE 對 schema 檔的再散布條件
- 開發機的 Homebrew FFmpeg 比發行版新很多（本機 9.x，Ubuntu 24.04 是 6.1）：`AV_PIX_FMT_FLAG_XYZ` 要 libavutil 58.31（FFmpeg 7.0）才有，直接使用在 CI 編不過 → 旗標以 `#ifdef` 判斷，並一律再以格式 ID（`AV_PIX_FMT_XYZ12LE/BE`）排除；少了這一步，舊版 FFmpeg 的 xyz12（三個全解析度分量、沒有 RGB 旗標）會被當成 4:4:4 YCbCr。用到新的 FFmpeg API 之前先查 `doc/APIchanges`
- FFmpeg 6.1 的 swscale 浮點輸出不可靠（CI 在 Ubuntu 24.04 測到，新版 FFmpeg 正常）：`gbrpf32` → `gbrpf32`（EXR 解碼後的平面浮點 RGB）有一部分畫面是黑的；8-bit 來源（灰階 PNG）→ `gbrpf32` 整張都是 0 → 平面浮點 RGB 不經 swscale，直接複製到 `ImageF32`（`convert_float_planar`）；其餘走 swscale 的格式一律輸出 16-bit 整數的 `rgb48` 再由 `convert_exact` 讀取（新版 FFmpeg 上數值與浮點輸出完全相同）。測試檢查整張畫面每個色版的最小與最大值，並以灰階 PNG 與 4:1:1 YUV 涵蓋 swscale 這條路
- 串流層級的色彩範圍（`codecpar->color_range`）會因 FFmpeg 版本而不同：同一個 ProRes MOV，新版回報 `tv`，6.1 回報 `unknown`。ProRes 與 QuickTime 的 `colr` atom 本來就不記錄範圍；未標記的 YCbCr 一律當 limited range，測試以像素值為準，不比對這個標記
- Swift 6 的並行檢查結果取決於 SDK：`AVAssetTrack` 在 macOS 15 的 SDK 不是 `Sendable`，從 main actor 呼叫 `asset.loadTracks` 在 CI（macos-15）編不過，在 SDK 較新的開發機卻沒有任何警告 → 影片的資訊在 `nonisolated` 函式裡讀完，只把純值（`Sendable` 的 struct）帶回 main actor
