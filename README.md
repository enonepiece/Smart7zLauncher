# Smart7zLauncher

輕量級、開源的 **Windows 11 智慧解壓縮與壓縮檔管理啟動器**，整合 **Windows 11 原生右鍵選單（.NET 8 Native AOT `IExplorerCommand` + Sparse Package）**、**舊版 ZIP 檔名編碼自動偵測修正（`-mcp`）** 與 **現代化 Fluent 深／淺色介面**。

本專案**不內嵌、不打包、亦不散布任何 7-Zip 二進位檔案**，直接透過命令列呼叫使用者系統既有的 `7z.exe`，無需安裝 .NET Desktop Runtime 或第三方右鍵管理工具即可使用。

---

## 核心特色

### 解壓縮與編碼修正
- **智慧解壓結構判斷**：自動忽略 `__MACOSX`、`.DS_Store`、`Thumbs.db`、`desktop.ini`。
  - 根目錄有效項目 `<= 1` 個：直接解壓至當前目錄。
  - 根目錄有效項目 `> 1` 個（或加密無法預讀）：自動建立同名資料夾（撞名自動加流水號 `(1)`、`(2)`，取消時自動刪除新建的空資料夾）。
- **舊版 ZIP 編碼自動偵測（`-mcp`）**：單次二進位掃描標準 EOCD 與 ZIP64 中央目錄（Bit 11 為 `0` 且含非 ASCII 的檔名），以嚴格解碼驗證及常用字區段加權自動辨識 **CP932 (Shift-JIS)**、**CP936 (GBK)**、**CP950 (Big5)**；檢視器內亦可手動即時切換編碼。
- **雙層壓縮檔一次解到底**：`.tar.gz` / `.tar.xz` / `.tar.bz2` / `.tar.zst` / `.tgz` / `.txz` / `.tbz2` 自動連續解開兩層並清除暫存 `.tar`。
- **分卷壓縮檔支援**：支援 `.001`、`.part1.rar`、`.z01`、`.r00` 等分卷命名辨識，啟用 `--delete-after` 時一併將所有分卷安全移至資源回收筒。
- **強制解壓模式**：支援「解壓縮至此處」與「解壓縮至同名資料夾」。
- **安全防呆與便利選項**：解壓前磁碟剩餘空間警告、解壓完成後自動開啟目標資料夾、自訂 Fluent 覆蓋衝突處理對話框（覆蓋全部／略過已存在／自動重新命名／取消）。

### 壓縮功能
- **精簡常用格式**：`.zip`、`.7z`、`.tar.gz`、`.tar.xz`（自動兩段式封裝）。
- **壓縮等級與分卷**：支援儲存／快速／標準／極致壓縮與分卷大小（不分卷、`10 MB`、`100 MB`、`700 MB`、`4092 MB`）。
- **完整加密控制**：密碼輸入欄（含顯示／隱藏切換與確認密碼）、`.zip` 可選 **`AES-256` / `ZipCrypto`**、`.7z` 支援 **加密檔案名稱（`-mhe=on`）**；`.tar.gz`/`.tar.xz` 自動停用加密欄並提示。
- **批次各別壓縮 & 壓縮後回收**：支援每個項目各自壓縮成獨立壓縮檔，並可勾選完成後將原檔移至資源回收筒。
- **偏好記憶**：自動記住上次使用的格式、壓縮等級、加密方式與分卷大小。

### 現代化 Fluent GUI 與即時預覽
- **Windows 11 深／淺色主題**：自動跟隨系統 `AppsUseLightTheme`（含深色標題列與控制項），亦可於「選項 ▾ → 介面主題」手動切換。
- **自訂 Fluent 進度視窗**：完全取代舊版 `7zG.exe` 視窗，提供即時 `%`、目前檔名、**Windows 工作列進度條（`ITaskbarList3`）**、**預估剩餘時間（ETA）**與**暫停／繼續**功能。
- **三窗格檢視器**：左上資料夾樹狀結構、左下**可折疊即時預覽窗格**（圖片縮放＋解析度、文字／程式碼自動編碼＋一鍵複製、二進位摘要＋前 2 KB Hex Dump、大檔案與加密保護）、右側完整高度檔案清單。
- **Windows 原生副檔名圖示**：透過 `SHGetFileInfoW` 非同步快取載入各副檔名真實圖示，加密檔案右下角疊加迷你鎖頭角標並於檔名後方標示 `*`。
- **雙向拖拉互動**：支援從清單拖出檔案／資料夾直接解壓、從左側樹狀拖出壓縮檔根節點解壓為同名資料夾、以及拖入外部檔案／資料夾加入壓縮檔。
- **常用密碼管理（DPAPI）**：本機以 Windows **DPAPI (`CurrentUser`)** 加密儲存常用密碼，開啟／解壓加密檔時自動依序嘗試解密。
- **巢狀壓縮檔與內部編輯**：雙擊壓縮檔內的另一個壓縮檔直接以新檢視器視窗開啟；支援內部重新命名（`F2`）、刪除（`Delete`）、註解檢視與完整性測試。
- **極速最佳化**：`.zip` 單次二進位掃描免啟動 `7z.exe`、非 ZIP 格式短路偵測、全線 `-mmt=on` 多核加速、背景平行預讀、O(1) 資料夾索引與預覽快取重用。

### 系統整合
- **Windows 11 情境動態右鍵選單（`Smart7z`）**：
  - 內建 `AppxManifest.xml` 與圖示資產，於 App 的「選項 ▾ → 檔案關聯與 Win11 右鍵選單...」即可一鍵自動提權註冊／移除 Sparse Package。
  - 選取壓縮檔顯示解壓與檢視子項；選取一般檔案／資料夾顯示「快速壓縮為 `<名稱>.zip`」與「壓縮為...」。
  - *備註*：Windows 11 Build 26300 以上若將第三方擴充收折於 `App extensions >` 子選單中，可至「設定 → 個人化 → 右鍵選單」將 `Smart7zLauncher` 設為直接顯示。
- **免管理員副檔名關聯**：支援 `.zip`、`.7z`、`.rar`、`.tar`、`.gz`、`.xz`、`.bz2`、`.iso`、`.001` 寫入 `HKCU`，並附一鍵開啟 Windows 預設應用程式設定頁面。
- **7-Zip 安裝與更新提醒**：啟動時若偵測不到本機 7-Zip，將彈出友善提示並提供一鍵前往官網下載；開啟檢視器時會於背景每日檢查一次官方最新穩定版 7-Zip，若有新版則提示更新（支援「略過此版本」與手動從「選項 ▾ → 檢查 7-Zip 更新...」觸發）。

---

## 下載與使用

1. 前往本專案的 **GitHub Releases** 下載最新的 `Smart7zLauncher-vX.Y.Z-win-x64.zip`（含 SHA-256 校驗檔）。
2. 解壓縮至任意固定資料夾（例如 `C:\Tools\Smart7zLauncher\`）。
3. 執行 `Smart7zLauncher.exe`：
   - 若本機尚未安裝 7-Zip，程式會提示並引導至 [7-Zip 官方網站](https://www.7-zip.org/download.html) 下載安裝。
   - 進入主視窗後，可於「選項 ▾ → 檔案關聯與 Win11 右鍵選單...」註冊預設開啟程式與 Win11 原生右鍵選單。
   - 若要產生相同發行壓縮包，可執行 `powershell -ExecutionPolicy Bypass -File scripts\package_release.ps1 -Version "1.0.0"`。

---

## 專案結構

```text
Smart7zLauncher/
├── src/
│   ├── Launcher/
│   │   ├── Smart7zLauncher.csproj     # .NET Framework 4.8 WinExe 主程式
│   │   ├── app.manifest               # Per-Monitor V2 高 DPI 設定
│   │   ├── Assets/Smart7zLauncher.ico # 16–256px 多解析度 Fluent 圖示
│   │   ├── Program.cs                 # CLI 參數與 GUI 啟動入口
│   │   ├── SevenZipService.cs         # 7-Zip 偵測、壓縮、智慧解壓、編輯與測試引擎
│   │   ├── SevenZipUpdateChecker.cs   # 啟動時 7-Zip 缺失引導與每日官方更新檢查
│   │   ├── ZipEncodingDetector.cs     # 單次掃描 ZIP/ZIP64 結構與舊版編碼偵測
│   │   ├── ArchiveViewerForm.cs       # 雙／三窗格檢視器主視窗
│   │   ├── PreviewPaneControl.cs      # 左下即時預覽面板（圖片／文字／Hex）
│   │   ├── ExtractionProgressDialog.cs # Fluent 進度、工作列進度、ETA 與暫停視窗
│   │   ├── CreateArchiveDialog.cs     # 建立壓縮檔對話框（格式／加密／分卷／批次）
│   │   ├── PasswordManager.cs         # DPAPI 常用密碼加密儲存與自動解密
│   │   ├── FileIconProvider.cs        # 非同步快取 Windows 原生副檔名圖示
│   │   ├── FileAssociationManager.cs  # HKCU 副檔名註冊管理與設定視窗
│   │   ├── Win11ContextMenuRegistrar.cs # 內建 Sparse Package 註冊／移除器
│   │   ├── UiSettings.cs              # 視窗排版、主題、壓縮偏好與路徑快取
│   │   └── ModernTheme.cs             # Fluent 深／淺色主題、渲染器與向量圖示
│   └── ShellExt/
│       ├── Smart7zShellExt.csproj     # .NET 8 Native AOT (win-x64) DLL
│       ├── ComExports.cs              # DllGetClassObject / DllCanUnloadNow
│       └── ExplorerCommand.cs         # IExplorerCommand 情境動態右鍵選單
├── packaging/
│   ├── AppxManifest.xml               # Sparse Package 清單（desktop4 * + desktop5 Directory）
│   └── Assets/                        # MSIX 配套 PNG 圖示
├── scripts/
│   ├── build.bat                      # 一鍵編譯主程式與 Native AOT DLL 至 dist/
│   ├── package_release.ps1            # 打包乾淨 x64 發行壓縮包與 SHA-256 至 release/
│   ├── generate_icons.ps1             # 重新產生多解析度 .ico 與 PNG 圖示
│   ├── install_win11_menu.ps1         # 命令列版 Sparse Package 安裝腳本
│   └── uninstall_win11_menu.ps1       # 命令列版 Sparse Package 移除腳本
├── integration/
│   ├── nilesoft_7z_smart.nss          # Nilesoft Shell 備用整合設定
│   └── register_classic_menu.reg      # Win10 / 傳統右鍵選單備用註冊檔
├── .gitignore
├── LICENSE
└── README.md
```

---

## 環境需求與編譯

### 編譯環境需求
- Windows 10 / 11 (x64)
- .NET 8 SDK（含 Native AOT 支援）
- Visual Studio 2022（含「使用 C++ 的桌面開發」MSVC 工具鏈，供 Native AOT 連結）
- .NET Framework 4.8 Developer Pack / Reference Assemblies
- Windows SDK（需包含 `x64\makeappx.exe` 與 `x64\signtool.exe`，僅註冊 Sparse Package 時需要）

### 執行環境需求
- Windows 10 / 11 (x64)（內建 .NET Framework 4.8，無需額外安裝 Runtime）
- 本機已安裝 **7-Zip**（建議 21.00 以上版本以支援 `-mcp` 自動編碼修正）

### 一鍵編譯

```bat
scripts\build.bat
```

編譯完成後將於 `dist\` 產生：
- `Smart7zLauncher.exe`
- `Smart7zShellExt.dll`

---

## 使用方式與命令列參數

| 指令 | 說明 |
|---|---|
| `Smart7zLauncher.exe` | 開啟 GUI 壓縮檔檢視器 |
| `Smart7zLauncher.exe "<壓縮檔路徑>" [...]` | 無介面智慧解壓縮（支援多檔批次） |
| `Smart7zLauncher.exe --delete-after "<壓縮檔路徑>"` | 智慧解壓成功後，將原檔（及分卷）移至資源回收筒 |
| `Smart7zLauncher.exe --view "<壓縮檔路徑>"` | 以 GUI 檢視器開啟指定壓縮檔 |
| `Smart7zLauncher.exe --quick-zip "<檔案或資料夾>" [...]` | 快速壓縮為 `.zip`（同名自動加流水號） |
| `Smart7zLauncher.exe --compress "<檔案或資料夾>" [...]` | 開啟建立壓縮檔視窗並預填選取項目 |
| `Smart7zLauncher.exe --register-assoc` / `--unregister-assoc` | 註冊／移除 `HKCU` 支援副檔名關聯 |
| `Smart7zLauncher.exe --install-win11-menu` / `--uninstall-win11-menu` | 安裝／移除 Windows 11 原生右鍵選單（自動觸發 UAC） |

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
- 本軟體的「安裝 Win11 右鍵選單」功能僅在使用者明確同意 UAC 授權後，於使用者本機產生並匯入自簽開發憑證（`CN=Smart7zLauncherDev`）以滿足 Windows Sparse Package 簽章規範；可隨時透過「移除右鍵選單」一鍵清理。

---

## 👨‍💻 作者

**Andrew Chen** — [LinkedIn](https://tw.linkedin.com/in/andrew-chen-a76900264)
