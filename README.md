# Rust Motion

Rust Motion 是 Windows 版 Geometry Dash 的 Geode 模組。它提供 Classic 和 Beta 兩種渲染模式，並在選單閒置時自動降低繪製頻率。移動滑鼠、點擊、捲動或按鍵後，選單會恢復遊戲原本的幀率設定。

**v0.14.4-beta** · Geometry Dash 2.2091 · Geode 6.1.0 · Windows x64

## 使用方式

本儲存庫提供原始碼。若已有建置好的 `local.rust-motion.geode`，將它放入遊戲目錄下的 `geode/mods/`，重新啟動遊戲，並保持 **Bismuth 停用**。

在 Geode 開啟 Rust Motion 的設定。唯一的選項 **Beta** 預設關閉，使用 Classic。勾選後使用 Beta。切換模式後請退出並重新進入關卡。

## 選單何時降幀？

兩種模式共用相同的閒置計時。下表列出目標上限，實際幀率仍受 VSync、外部限幀和硬體負載影響。

| 畫面 | 操作中或閒置未滿 1.5 秒 | 閒置 1.5 至未滿 4 秒 | 閒置滿 4 秒 |
| --- | --- | --- | --- |
| 主畫面、車庫等動畫選單 | 沿用遊戲設定 | 60 FPS | 30 FPS |
| 搜尋、已儲存關卡等清單 | 沿用遊戲設定 | 30 FPS | 30 FPS |

關卡、暫停畫面、編輯器、轉場和未辨識的場景不套用選單限幀。模組不會改寫遊戲的圖形設定。完整場景判斷見 [menu.hpp](menu.hpp)。

## 實測結果

在 RTX 5060 Laptop、2880 × 1800 的測試環境中，與 v0.14.1-beta 相比，三個選單長時間閒置時的平均繪製幀率從約 119 FPS 降到約 29.5 FPS。遊戲行程的 3D 引擎使用率相對下降 27.0% 至 66.3%。這些數字只涵蓋兩輪配對測試，不能換算為整台電腦的省電比例。

詳見[測試方法與結果](RESULTS.md)及[設計紀錄](DESIGN.md)。

## 從原始碼建置

**單獨複製本儲存庫仍缺少部分依賴。** [建置腳本](build.ps1) 使用原工作區的目錄配置，需先準備以下項目。

- [Cargo.toml](Cargo.toml) 指向本機的 `../runs/skill-build/cadence/crates/cadence-core`。離線建置還需要 `../runs/skill-build/` 下的 Cargo 快取與 Rust 工具鏈。
- [CMakeLists.txt](CMakeLists.txt) 使用 `../runs/geode-build/` 下的 Geode SDK、CLI、CMake 快取、已編譯的 bindings 和相依程式庫。
- 腳本指定 Visual Studio 2026 的 x64 C++ 建置工具與 CMake 的 `Visual Studio 18 2026` 產生器。

在上述環境中，從儲存庫根目錄執行下列 PowerShell 指令，會先執行 Rust 測試，再編譯並封裝模組。

```powershell
.\build.ps1 -Test
```

輸出位置為 `../runs/rust-motion-menu-build/local.rust-motion.geode`。[probe/](probe/) 是供隔離遊戲副本使用的測試工具，一般遊玩不需要安裝。

Cadence 的授權聲明見 [CADENCE-LICENSE.txt](CADENCE-LICENSE.txt)。
