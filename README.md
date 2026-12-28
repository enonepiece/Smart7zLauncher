脫

# Smart7zLauncher

輕量級、開源的 **純 C++20 原生 Windows 11 智慧解壓縮與壓縮檔管理啟動器**（MSVC `/MT` 靜態連結，**零外部執行階段相依**）。
整合 **Windows 11 原生右鍵選單（純 C++20 COM `IExplorerCommand` + Sparse Package，僅 131 KB）**、**舊版 ZIP 檔名編碼自動偵測修正（`-mcp`）** 與 **現代化深／淺色 Win32 介面**。

本專案**不內嵌、不打包、亦不散布任何 7-Zip 二進位檔案**，直接透過命令列呼叫使用者系統既有的 `7z.exe`，無需安裝 .NET Runtime 或 VC++ Redistributable 即可使用。

---

## 核心效能特色（純 C++20 原生重寫）

| 指標                                   | 舊版 C# (.NET 4.8 + Native AOT) | 新版 C++20 (`/MT` + `/O2 /GL /LTCG`)                            |
| -------------------------------------- | ------------------------------- | ------------------------------------------------------------------- |
| 主程式啟動至視窗出現（熱啟動）         | `1,002 ms`                    | **`183–199 ms`（快 5 倍以上）**                            |
| 記憶體工作集（待機）                   | `40.7 MB`                     | **`18.9–20.1 MB`（減少約 52%）**                           |
| 開啟 5,000 個檔案 `.zip` 至清單就緒  | —                              | **`312 ms` / `27.0 MB`**                                  |
| 右鍵選單 DLL (`Smart7zShellExt.dll`) | `2,243 KB`                    | **`131 KB`（縮小 17.1 倍）**                                |
| 外部執行階段相依                       | .NET Framework 4.8 / Native AOT | **無（僅 Windows 系統 DLL；無頭模式不載入 `gdiplus.dll`）** |

---

## 核心功能

### 解壓縮與編碼修正

- **智慧解壓結構判斷**：自動忽略 `__MACOSX`、`.DS_Store`、`Thumbs.db`、`desktop.ini`。
  - 根目錄有效項目 `<= 1` 個：直接解壓至當前目錄。
  - 根目錄有效項目 `> 1` 個（或加密無法預讀）：自動建立同名資料夾（撞名自動加流水號 `(1)`、`(2)`，取消時自動刪除新建的空資料夾）。
- **原生零子行程 `.zip` 讀取與舊版編碼偵測（`-mcp`）**：單次讀取標準 EOCD 與 ZIP64 中央目錄（含 `std::span` 邊界檢查），以嚴格 `MB_ERR_INVALID_CHARS` 解碼與常用字區段加權自動辨識 **CP932 (Shift-JIS)**、**CP936 (GBK)**、**CP950 (Big5)**；檢視器內亦可手動即時切換編碼。
- **雙層壓縮檔與分卷支援**：`.tar.gz` / `.tar.xz` / `.tar.bz2` / `.tgz` / `.txz` / `.tbz2` 自動兩段式解開並清理暫存檔；支援 `.001`、`.part1.rar` 等分卷命名辨識與完整分卷安全回收（`IFileOperation` + `FOFX_RECYCLEONDELETE`）。
- **自訂 Win32 Fluent 進度視窗**：即時 `-bsp1` 進度條、**工作列進度（`ITaskbarList3`）**、**預估剩餘時間（ETA）**、**暫停／繼續（`NtSuspendProcess`/`NtResumeProcess`）** 與「完成後開啟資料夾」。

### 壓縮功能

- **精簡常用格式**：`.zip`、`.7z`、`.tar.gz`、`.tar.xz`（自動兩段式封裝）。
- **壓縮等級與分卷**：支援儲存／快速／標準／極致壓縮與分卷大小（不分卷、`10 MB`、`100 MB`、`700 MB`、`4092 MB`）。
- **完整加密控制**：密碼輸入欄（含顯示／隱藏切換與確認密碼）、`.zip` 可選 **`AES-256` / `ZipCrypto`**、`.7z` 支援 **加密檔案名稱（`-mhe=on`）**；`.tar.gz`/`.tar.xz` 自動停用加密欄並提示。
- **批次各別壓縮 & 壓縮後回收**：支援每個項目各自壓縮成獨立壓縮檔，並可勾選完成後將原檔移至資源回收筒。

### 原生 Win32 GUI 與即時預覽

- **Per-Monitor V2 高 DPI 自適應**：原生處理 `WM_DPICHANGED`，在 100% / 125% / 150% / 200% 雙螢幕拖曳時即時等比例縮放字體、圖示與視窗大小。
- **深／淺色 Fluent 主題與向量圖示**：自動跟隨 Windows 11 `AppsUseLightTheme`（含 DWM 深色標題列、原生深／淺色快顯選單、`DarkMode_Explorer` 控制項、GDI+ 延遲載入圓角向量工具列圖示與 Tooltip），亦可於「選項 ▾ → 介面主題」手動切換。
- **三窗格檢視器與虛擬清單**：左上資料夾樹狀結構（批次重繪）、左下可折疊即時預覽窗格（**WIC 非同步圖片縮放**、**延遲載入 `Msftedit.dll` 文字／程式碼智慧編碼與一鍵複製**、**二進位 Hex Dump**、大檔與加密保護卡片）、右側 **虛擬清單 `LVS_OWNERDATA`**（搭配副檔名圖示索引快取與零配置即時搜尋）與可拖曳雙向分隔線（自動記憶版面）。
- **雙向拖曳（OLE `CF_HDROP` + `WM_DROPFILES`）**：
  - **拖出解壓**：從左側樹狀目錄拖出整個壓縮檔（自動包一層壓縮檔同名資料夾）或子資料夾、或從右側清單單選／多選拖曳至桌面／檔案總管解壓（含加密密碼提示與大檔狀態提示）。
  - **拖入開啟／加入**：拖入檔案或資料夾直接加入目前所在子資料夾；尚未開啟時拖入壓縮檔直接開啟；已開啟時拖入單一壓縮檔會詢問開啟或加入。
- **系統原生圖示 & 加密標示**：共用 Windows 系統 `SHGetFileInfoW` 原生副檔名圖示（依副檔名快取），加密檔案後方標示 `*`。
- **常用密碼管理（DPAPI）**：本機以 Windows **DPAPI (`CurrentUser`)** 加密儲存常用密碼，開啟／解壓加密檔時自動依序嘗試解密。

### 系統整合

- **Windows 11 情境動態右鍵選單（`Smart7z`）**：內建 `AppxManifest.xml` 與圖示資產，於 App 的「選項 ▾ → 檔案關聯與 Win11 右鍵選單...」即可一鍵自動提權註冊／移除 Sparse Package（自動使用 `CurrentUser\My` 簽章、移除／重裝前自動釋放 `dllhost.exe` 避免卡頓，完成後可直接重啟檔案總管立即套用）。
- **9 種格式專屬檔案總管圖示**：內嵌 `.zip`、`.7z`、`.rar`、`.tar`、`.gz`、`.xz`、`.bz2`、`.iso`、`.001` 多解析度 Fluent 圖示，註冊關聯時為每個副檔名建立獨立 ProgID。
- **7-Zip 安裝與更新提醒**：啟動時若找不到本機 7-Zip 會引導至官網下載；開啟檢視器時透過 WinHTTP（TLS 1.2+）每日檢查一次官方最新穩定版，亦可手動從「選項 ▾ → 檢查 7-Zip 更新...」觸發。

---

## 下載與使用

1. 前往本專案的 **GitHub Releases** 下載最新的 `Smart7zLauncher-vX.Y.Z-win-x64.zip`（含 SHA-256 校驗檔）。
2. 解壓縮至任意固定資料夾（例如 `C:\Tools\Smart7zLauncher\`）。
3. 執行 `Smart7zLauncher.exe` 即可開始使用（建議本機已安裝 **7-Zip 21.00+**）。

---

## 專案結構

```text
Smart7zLauncher/
├── src/
│   ├── CoreCpp/                       # C++20 核心引擎靜態庫 (smart7z_core.lib)
│   │   ├── CoreTypes.h                # 核心資料結構與 UTF-8/路徑工具
│   │   ├── UiSettings.h/.cpp          # HKCU 版面、主題與更新檢查設定
│   │   ├── ZipFastReader.h/.cpp       # 原生零子行程 ZIP/ZIP64 與編碼偵測
│   │   ├── SevenZipEngine.h/.cpp      # 7-Zip 偵測、雙執行緒管道、智慧解壓/壓縮
│   │   ├── PasswordStore.h/.cpp       # Win32 DPAPI 常用密碼儲存與自動嘗試
│   │   ├── UpdateChecker.h/.cpp       # WinHTTP TLS 1.2+ 官方更新檢查
│   │   ├── FileAssoc.h/.cpp           # 獨立副檔名關聯、圖示釋出與 Sparse Package
│   │   └── tests/CoreTests.cpp        # 25 項單元與邊界安全測試
│   ├── LauncherCpp/                   # 純 C++20 Win32 主程式 (Smart7zLauncher.exe)
│   │   ├── main.cpp                   # wWinMain 與完整 CLI 參數分派
│   │   ├── ArchiveViewerWindow.h/.cpp # 三窗格檢視器與即時 WM_DPICHANGED 縮放
│   │   ├── PreviewPane.h/.cpp         # WIC 圖片與延遲載入 RichEdit 文字/Hex 預覽
│   │   ├── ProgressDialog.h/.cpp      # 原生進度視窗、工作列進度、ETA 與暫停
│   │   ├── FeatureDialogs.h/.cpp      # 建立壓縮檔、常用密碼與檔案關聯對話框
│   │   ├── CommonDialogs.h/.cpp       # 密碼、覆蓋確認、7-Zip 缺失與更新對話框
│   │   ├── SmartOperations.h/.cpp     # 智慧解壓與快速壓縮流程
│   │   ├── Win32Theme.h/.cpp          # 深/淺色 Fluent 主題、DWM 標題列與 DPI 工具
│   │   ├── ResourceIds.h              # Win32 資源 ID 定義
│   │   ├── Smart7zFast.rc             # 內嵌主圖示、9 種格式 .ico 與 Sparse 資產
│   │   ├── app.manifest               # Per-Monitor V2 高 DPI 與 ComCtl v6 清單
│   │   └── Assets/                    # Smart7zLauncher.ico 與 Icons/*.ico
│   └── ShellExtCpp/                   # 純 C++20 Win11 右鍵 COM DLL (131 KB)
│       ├── ShellExt.cpp               # IExplorerCommand + IEnumExplorerCommand
│       └── Smart7zShellExt.def        # PRIVATE 匯出 DllGetClassObject/DllCanUnloadNow
├── packaging/
│   ├── AppxManifest.xml               # Sparse Package 清單
│   └── Assets/                        # MSIX 配套 PNG 圖示
├── scripts/
│   ├── build.bat                      # 一鍵編譯全部 C++20 目標至 dist/
│   ├── build_cpp_core.ps1             # 編譯 smart7z_core.lib 與執行 CoreTests.exe
│   ├── build_cpp_launcher.ps1         # 編譯 Smart7zLauncher.exe 至 dist/
│   ├── build_cpp_shellext.ps1         # 編譯 Smart7zShellExt.dll 至 dist/
│   ├── package_release.ps1            # 打包乾淨 x64 發行壓縮包與 SHA-256
│   ├── generate_icons.ps1             # 重新產生多解析度 .ico 與 PNG 圖示
│   ├── install_win11_menu.ps1         # 命令列版 Sparse Package 安裝腳本
│   └── uninstall_win11_menu.ps1       # 命令列版 Sparse Package 移除腳本
├── integration/
│   ├── nilesoft_7z_smart.nss          # Nilesoft Shell 備用整合設定
│   └── register_classic_menu.reg      # Win10 / 傳統右鍵選單備用註冊檔
├── .github/workflows/release.yml      # GitHub Actions 自動測試與發行流程
├── LICENSE                            # MIT License
└── README.md
```

---

## 本機編譯與測試

### 編譯環境需求

- Windows 10 / 11 (x64)
- Visual Studio 2022（含「使用 C++ 的桌面開發」MSVC 工具鏈與 Windows SDK；**無需安裝 .NET SDK**）

### 一鍵編譯與執行單元測試

```bat
:: 編譯核心庫並執行 25 項單元測試
powershell -ExecutionPolicy Bypass -File scripts\build_cpp_core.ps1

:: 一鍵編譯 Smart7zLauncher.exe 與 Smart7zShellExt.dll 至 dist\
scripts\build.bat

:: 產生發行壓縮包與 SHA-256 校驗檔至 release\
powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1 -Version "2.0.0"
```

---

## 授權與第三方聲明

- **本專案授權**：採用 [MIT License](LICENSE) 開源授權，可自由使用、修改與散布，並保留原版權與授權聲明。
- **7-Zip 相關聲明**：本儲存庫**不包含、不內嵌、亦不散布任何 7-Zip 原始碼或二進位檔案**。本程式僅作為啟動器，透過作業系統命令列呼叫使用者自行安裝之 7-Zip（`7z.exe`）。7-Zip 由 Igor Pavlov 開發，依 GNU LGPL 授權發行（詳見 [7-zip.org](https://www.7-zip.org/)）。
- **商標聲明**：Windows 與 Windows 11 為 Microsoft Corporation 之註冊商標；7-Zip 為 Igor Pavlov 之商標。本專案與上述官方皆無從屬或背書關係。

---

## 免責聲明

- 本軟體係依據 [MIT License](LICENSE) 之「**依現狀（AS IS）**」原則提供，**不附帶任何明示或默示之擔保**（包含但不限於適售性、特定用途適用性及未侵權之擔保）。
- 作者與貢獻者不對因使用或無法使用本軟體所導致之任何直接、間接、附帶、特殊或衍生性損害（包括資料遺失、檔案毀損、覆蓋或誤刪）負任何法律責任。
- 使用「完成後移至資源回收筒」、「覆蓋全部」、「從壓縮檔刪除」或修改系統右鍵／檔案關聯設定前，請自行確認並備份重要資料。
