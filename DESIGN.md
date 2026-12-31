# Rust Motion 選單節能版

本版從 Steam 安裝的 Rust Motion 精簡版 v0.14.1-beta 建立，套件版號為 v0.14.4-beta。兩種渲染器共用同一個選單限幀機制，未引入矩陣版或 CUDA 實驗版。Geode 仍然只有 Beta 勾選框。

## 研究與實作依據

[Optimizing Power Consumption of Mobile Games](https://fyy.cs.illinois.edu/files/optimizing-hotpower15.pdf) 的作者分析了 40 款手機遊戲，發現畫面變化很少時維持高幀率仍可能消耗大量電力。[RAVEN](https://www.microsoft.com/en-us/research/blog/raven-reducing-power-consumption-mobile-games-without-compromising-user-experience/) 研究依畫面變化調整繪製率。這兩項研究的實驗平台是行動裝置，無法直接預測 Windows 版 GD 的節電幅度。

本機 Geode SDK 的 CCDirector.h 和產生的 modify/CCDirector.hpp 提供 drawScene 掛鉤及場景切換狀態。計時使用 Windows 的 [CreateWaitableTimerExW](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw) 和 [MsgWaitForMultipleObjectsEx](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-msgwaitformultipleobjectsex)。以下秒數和幀率是本次選擇，並非論文建議的固定數值。

## 實作決策與取捨

| 做法 | 理由 | 考慮過的其他選項及代價 |
|---|---|---|
| 有操作時沿用遊戲控制 | 不改 Graphics、VSync 或其他模組保存的設定 | 首次測試嘗試將操作也限制在 120 FPS，實際約 110 至 115 FPS，最後移除此限制 |
| 主畫面等有明顯動畫的頁面，閒置 1.5 秒後目標 60 FPS，滿 4 秒後目標 30 FPS | 讓短暫停頓仍有較平順的動畫，長時間掛機降低繪製次數 | 初版固定 60 FPS 的主畫面沒有穩定降低 GPU 使用率。30 FPS 下動畫更新較疏，沒有停止或移除動畫 |
| 搜尋、已儲存關卡等清單閒置 1.5 秒後目標 30 FPS | 清單閒置時無須以遊戲幀率重繪 | 凍結最後一幀或以截圖快取會影響彈窗、載入進度、背景動畫與其他模組 |
| 只辨識指定的頂層頁面 | 排除未知場景、轉場、關卡、暫停與編輯器 | 以「不在關卡內」作唯一判斷可能誤限載入或自訂場景。未辨識的場景維持原速，選單上的自訂彈窗會繼承該頁節奏 |
| 每次繪製完成後，只等剩餘的時間 | 原本的繪圖和交換緩衝區時間都算入預算，沒有忙等，不需要修改或恢復全域 FPS | 全域修改幀率在例外離開時可能無法還原，逐幀讀回像素偵測靜止也有額外同步成本 |
| 滑鼠位置、按鍵、點擊、滾輪事件重設閒置計時。等候時可由滑鼠或鍵盤訊息提前喚醒 | 不移除原本的遊戲訊息，不記錄輸入內容 | 未另設常駐輸入輪詢執行緒。未轉成遊戲鍵盤或觸控事件的自訂控制器需等下一幀，實體控制器未測 |
| 保留單一版本選項 | 符合原本設定精簡偏好 | 沒有加入額外上限或節能開關，需換回備份才能停用這項改動 |

支援主畫面、官方選關、車庫、部分世界和地圖、創作者主頁、關卡搜尋、瀏覽與資訊、列表、排行榜和編輯前的關卡資訊頁等。實際識別類別見 menu.hpp。選單目標為上限，若 VSync、外部限幀或裝置負載更嚴格，實際 FPS 可能更低。

## 本機重跑

此專案依賴原工作區的 SDK、Rust 離線套件及隔離遊戲副本。測試探針只放在測試副本，沒有裝進玩家遊戲。遊戲、其他作者的模組與關卡素材未打包。

```powershell
& ./rust_motion_menu/build.ps1 -Test
python -B rust_motion_menu/probe/build.py
python -B rust_motion_menu/menu_test.py A B B A
python -B rust_motion_menu/measure.py
python -B rust_motion_menu/verify.py
```

A 為原精簡版，B 為選單節能版。測試副本以程式填入十個內建關卡到暫存清單，沒有讀寫玩家關卡清單，也沒有執行線上關卡搜尋。測試紀錄不包含玩家帳戶或輸入內容。
