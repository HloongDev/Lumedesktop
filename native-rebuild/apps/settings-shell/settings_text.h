#pragma once
#include <array>
#include <string_view>

namespace lume::remake::labels {
// Keep all three translations until paint time, including results received asynchronously.
struct Text {
    const wchar_t* simplified;
    const wchar_t* traditional;
    const wchar_t* english;

    constexpr const wchar_t* For(std::string_view language) const {
        return language == "en" ? english : language == "zh-TW" ? traditional : simplified;
    }
};
inline constexpr Text Empty{L"", L"", L""};
inline constexpr Text ResetGroup{L"重置", L"重設", L"Reset"};
inline constexpr Text TrayOpen{L"打开 Lume", L"開啟 Lume", L"Open Lume"};
inline constexpr Text TrayQuit{L"退出", L"結束", L"Quit"};
inline constexpr Text Search{L"搜索", L"搜尋", L"Search"};
inline constexpr Text Account{L"账户", L"帳戶", L"Account"};
inline constexpr Text Guide{L"新手引导", L"新手導覽", L"Getting started"};
inline constexpr Text GuideTerms{L"新手教程 使用指南 功能介绍 导览 帮助", L"新手教學 使用指南 功能介紹 導覽 說明", L"guide tour tutorial help"};
inline constexpr Text General{L"通用", L"一般", L"General"};
inline constexpr Text Taskbar{L"任务栏美化", L"工作列美化", L"Taskbar"};
inline constexpr Text TaskbarTerms{
    L"任务栏美化 透明 自动隐藏 完全隐藏 恢复",
    L"工作列美化 透明 自動隱藏 完全隱藏 還原",
    L"taskbar appearance transparency auto hide fully hidden restore"};
inline constexpr Text MenuBar{L"顶部菜单栏", L"頂部選單列", L"Menu Bar"};
inline constexpr Text MenuBarTerms{
    L"顶部菜单栏 顶栏 状态栏 快捷入口 壁纸快捷入口 组件快捷入口 应用菜单 文件 编辑 窗口 帮助 显示器 全屏 时间 输入法 控制中心",
    L"頂部選單列 頂欄 狀態列 快速入口 桌布快速入口 元件快速入口 應用程式選單 檔案 編輯 視窗 說明 螢幕 全螢幕 時間 輸入法 控制中心",
    L"top menu bar status bar quick access wallpapers wallpaper shortcut widgets widget shortcut application menus file edit window help displays fullscreen clock input control center"};
inline constexpr Text Dock{L"Dock 栏美化", L"Dock 列美化", L"Dock"};
inline constexpr Text DockTerms{
    L"Dock 栏美化 启动台 图标 圆角 运行窗口 显示器 反射 动画 材质 快捷键 屏幕边缘 系统托盘 控制中心 桌面右上角状态图标 顶栏",
    L"Dock 列美化 啟動台 圖示 圓角 執行視窗 顯示器 反射 動畫 材質 快捷鍵 螢幕邊緣 系統匣 控制中心 桌面右上角狀態圖示 頂欄",
    L"dock appearance launchpad icons corner radius running windows display reflection animation material shortcut edge notification area control center status icons top right"};
inline constexpr Text StageManager{L"台前调度", L"幕前調度", L"Stage Manager"};
inline constexpr Text StageManagerTerms{
    L"台前调度 侧边栏 3D 卡片 透视 分组 实时预览 WGC 自动隐藏 窗口切换 未读角标",
    L"幕前調度 側邊欄 3D 卡片 透視 分組 即時預覽 WGC 自動隱藏 視窗切換 未讀角標",
    L"stage manager sidebar 3d cards perspective group live preview wgc auto hide window switcher unread badge"};
inline constexpr Text IconHiding{L"图标隐藏", L"圖示隱藏", L"Icon hiding"};
inline constexpr Text DesktopIcons{L"图标美化", L"圖示美化", L"Icon appearance"};
inline constexpr Text DesktopIconsTerms{
    L"图标隐藏 图标自动隐藏 桌面图标 隐藏图标 显示图标 隐藏方式 双击隐藏 完全隐藏 空闲 延迟 任意输入 恢复",
    L"圖示隱藏 圖示自動隱藏 桌面圖示 隱藏圖示 顯示圖示 隱藏方式 按兩下隱藏 完全隱藏 閒置 延遲 任意輸入 還原",
    L"icon hiding desktop icons appearance auto hide auto-hide show hiding mode double-click to hide always hidden idle delay restore input"};
inline constexpr Text MouseAppearance{L"鼠标美化", L"滑鼠美化", L"Mouse appearance"};
inline constexpr Text MouseAppearanceTerms{
    L"午夜黑猫 Midnight 小猫大小 跟随鼠标 皮肤 透明度 玩具 打盹 音效 键鼠搭子 桌宠 键鼠同步 Clack "
    L"鼠标美化 鼠标 指针 光标 鼠标指针 光标主题 鼠标样式 粗线 卡通 像素 动态 手绘 下载 闪电 蓝绿霓虹拖尾 核能绿光 曲面镀铬 气泡 水滴 翠绿光标 紫色霓光 手绘线条 RGB 流光 黑曜石 等离子闪电 燃烧火焰 黑客",
    L"午夜黑貓 Midnight 小貓大小 跟隨滑鼠 外觀 透明度 玩具 打盹 音效 鍵鼠夥伴 桌寵 鍵鼠同步 Clack "
    L"滑鼠美化 滑鼠 指標 游標 滑鼠指標 游標主題 滑鼠樣式 粗線 卡通 像素 動態 手繪 下載 閃電 藍綠霓虹拖尾 核能綠光 曲面鍍鉻 氣泡 水滴 翠綠游標 紫色霓光 手繪線條 RGB 流光 黑曜石 電漿閃電 燃燒火焰 駭客",
    L"midnight cat size follows cursor skin opacity toy nap sound desk pet keyboard clack "
    L"mouse appearance mouse pointer cursor pointer style cursor theme bold cartoon pixel animated drawn download lightning the green and blue trailing neon the green glowing nuclear curvy chrome bubbles water green gee indeed purple glowing hand drawn glowing rgb obsidian lightning plasma internal combustion (animated fire) hacker"};
inline constexpr Text MouseAppearanceGroup{L"鼠标样式", L"滑鼠樣式", L"Mouse styles"};
inline constexpr Text MouseAppearanceDownloadFailed{
    L"鼠标主题下载失败，请检查网络后重试。",
    L"滑鼠主題下載失敗，請檢查網路後重試。",
    L"Couldn't download the cursor theme. Check your connection and try again."};
inline constexpr Text MouseAppearanceMidnight{L"午夜黑猫", L"午夜黑貓", L"Midnight"};
inline constexpr Text MouseAppearanceMidnightDescription{L"跟随鼠标", L"跟隨滑鼠", L"Follows cursor"};
inline constexpr Text DeskPet{L"键鼠搭子", L"鍵鼠夥伴", L"Desk Buddy"};
inline constexpr Text DeskPetDescription{L"键鼠同步", L"鍵鼠同步", L"Input sync"};
inline constexpr Text DeskFade{L"鼠标悬停时淡化", L"滑鼠懸停時淡化", L"Fade on hover"};
inline constexpr Text DeskKeyNames{L"输入时显示按键", L"輸入時顯示按鍵", L"Show keys while typing"};
inline constexpr Text DeskKeyNamesNote{L"字母和数字会显示在屏幕上，输入密码或共享屏幕前请关闭",
    L"字母和數字會顯示在螢幕上，輸入密碼或分享螢幕前請關閉",
    L"Shows letters and numbers on screen. Turn off before entering passwords or sharing your screen."};
inline constexpr Text DeskSwap{L"换班动画", L"換班動畫", L"Animate skin changes"};
inline constexpr Text DeskFullscreen{L"全屏时隐藏", L"全螢幕時隱藏", L"Hide in full screen"};
inline constexpr Text MidnightSize{L"角色大小", L"角色大小", L"Character size"};
inline constexpr Text MidnightSkin{L"皮肤", L"外觀", L"Skin"};
inline constexpr Text MidnightSkins[]{
    MouseAppearanceMidnight, {L"橘猫", L"橘貓", L"Marmalade"}, {L"礼服猫", L"禮服貓", L"Tuxedo"},
    {L"三花猫", L"三花貓", L"Calico"}, {L"暹罗猫", L"暹羅貓", L"Siamese"},
    {L"烟灰猫", L"煙灰貓", L"Smoke"}, {L"橘白虎斑", L"橘白虎斑", L"Ginger and White Tabby"},
    {L"金渐层", L"金漸層", L"Golden Shaded"}, {L"银渐层", L"銀漸層", L"Silver Shaded"},
    {L"布偶猫", L"布偶貓", L"Ragdoll"}, {L"狮子猫", L"獅子貓", L"Lion Cat"},
    {L"狸花猫", L"狸花貓", L"Dragon Li"}, {L"豹猫", L"豹貓", L"Bengal"},
    {L"美短虎斑", L"美短虎斑", L"American Tabby"}, {L"蓝白猫", L"藍白貓", L"Blue and White"},
    {L"蓝猫", L"藍貓", L"British Blue"}};
inline constexpr Text MidnightOpacity{L"不透明度", L"不透明度", L"Opacity"};
inline constexpr Text MidnightHidePointer{L"隐藏系统指针", L"隱藏系統指標", L"Hide system pointer"};
inline constexpr Text MidnightDot{L"显示定位点", L"顯示定位點", L"Show pointer dot"};
inline constexpr Text MidnightTyping{L"打字时隐藏角色", L"打字時隱藏角色", L"Hide character while typing"};
inline constexpr Text MidnightNap{L"空闲时打盹", L"閒置時打盹", L"Nap when idle"};
inline constexpr Text MidnightToy{L"玩具", L"玩具", L"Toy"};
inline constexpr Text MidnightToys[]{
    {L"无", L"無", L"None"}, {L"随机", L"隨機", L"Random"}, {L"毛线球", L"毛線球", L"Yarn"},
    {L"玩具鼠", L"玩具鼠", L"Toy mouse"}, {L"羽毛", L"羽毛", L"Feather"}, {L"小鱼", L"小魚", L"Fish"}};
inline constexpr Text MidnightSounds{L"互动音效", L"互動音效", L"Sound effects"};
inline constexpr Text MidnightVolume{L"音效音量", L"音效音量", L"Effects volume"};
inline constexpr Text MouseAppearanceLightning{L"闪电", L"閃電", L"Lightning"};
inline constexpr Text MouseAppearanceNeonTrail{L"蓝绿霓虹拖尾", L"藍綠霓虹拖尾", L"Neon Trail"};
inline constexpr Text MouseAppearanceNuclearGlow{L"核能绿光", L"核能綠光", L"Nuclear Glow"};
inline constexpr Text MouseAppearanceCurvyChrome{L"曲面镀铬", L"曲面鍍鉻", L"Curvy Chrome"};
inline constexpr Text MouseAppearanceBubbles{L"气泡", L"氣泡", L"Bubbles"};
inline constexpr Text MouseAppearanceWater{L"水滴", L"水滴", L"Water"};
inline constexpr Text MouseAppearanceGreenGee{L"翠绿光标", L"翠綠游標", L"Green Gee"};
inline constexpr Text MouseAppearancePurpleGlowing{L"紫色霓光", L"紫色霓光", L"Purple Glow"};
inline constexpr Text MouseAppearanceHandDrawn{L"手绘线条", L"手繪線條", L"Hand Drawn"};
inline constexpr Text MouseAppearanceGlowingRgb{L"RGB 流光", L"RGB 流光", L"Glowing RGB"};
inline constexpr Text MouseAppearanceObsidian{L"黑曜石", L"黑曜石", L"Obsidian"};
inline constexpr Text MouseAppearanceLightningPlasma{L"等离子闪电", L"電漿閃電", L"Plasma Bolt"};
inline constexpr Text MouseAppearanceInternalCombustion{L"燃烧火焰", L"燃燒火焰", L"Inner Flame"};
inline constexpr Text MouseAppearanceHacker{L"黑客", L"駭客", L"Hacker"};
inline constexpr Text MouseAppearanceFullThemeDescription{
    L"完整主题", L"完整主題", L"Full scheme"};
inline constexpr Text MouseAppearanceBoldCartoonPixel{
    L"粗线卡通像素", L"粗線卡通像素", L"Bold Cartoon Pixel"};
inline constexpr Text MouseAppearanceAnimatedDrawn{
    L"动态手绘", L"動態手繪", L"Animated Drawn"};
inline constexpr Text MouseAppearanceAnimatedDrawnDescription{
    L"5 种指针", L"5 種指標", L"5 cursors"};
inline constexpr Text MouseAppearanceSettings{L"鼠标设置", L"滑鼠設定", L"Mouse settings"};
inline constexpr Text MouseAppearanceSize{
    L"系统指针", L"系統指標", L"System pointer"};
inline constexpr Text MouseAppearanceApplyFailed{
    L"无法应用鼠标方案，请检查鼠标设置权限后重试。",
    L"無法套用滑鼠方案，請檢查滑鼠設定權限後重試。",
    L"Could not apply the cursor scheme. Check cursor settings permissions and try again."};
inline constexpr Text MouseAppearanceRestoreFailed{
    L"无法恢复原鼠标方案，请重试。",
    L"無法還原原滑鼠方案，請重試。",
    L"Could not restore the previous cursor scheme. Try again."};
inline constexpr Text MouseAppearanceAssetsUnavailable{
    L"鼠标主题文件不完整，请重新安装 Lume。",
    L"滑鼠主題檔案不完整，請重新安裝 Lume。",
    L"Cursor theme files are incomplete. Reinstall Lume."};
inline constexpr Text MouseAppearanceSaveFailed{
    L"无法保存原鼠标方案，请重试。",
    L"無法儲存原滑鼠方案，請重試。",
    L"Could not save the original cursor scheme. Try again."};
inline constexpr Text Performance{L"性能", L"效能", L"Performance"};
inline constexpr Text PerformanceTerms{
    L"性能设置 全屏 焦点 电池 节能模式 远程桌面 锁屏 恢复播放 屏幕 暂停范围 暂停算法 网格",
    L"效能設定 全螢幕 焦點 電池 節能模式 遠端桌面 鎖定 恢復播放 螢幕 暫停範圍 暫停演算法 網格",
    L"performance settings fullscreen focus battery energy saver remote desktop unlock playback pause display algorithm grid"};
inline constexpr Text PerformanceFailed{L"无法应用播放设置，请重试。", L"無法套用播放設定，請重試。", L"Couldn’t apply playback settings. Try again."};
inline constexpr Text PerformanceRollback{L"无法恢复原播放设置，请重启应用。", L"無法還原播放設定，請重新啟動應用程式。", L"Couldn’t restore playback settings. Restart the app."};
inline constexpr Text Materials{L"材质设置", L"材質設定", L"Material Settings"};
inline constexpr Text UserSettings{L"用户设置", L"使用者設定", L"User Settings"};
inline constexpr Text UserData{L"用户数据", L"使用者資料", L"User Data"};
inline constexpr Text UserDataTerms{
    L"用户设置 用户数据目录 壁纸目录 壁纸下载目录 存储位置 数据文件夹 壁纸文件夹 更改目录",
    L"使用者設定 使用者資料目錄 用戶資料目錄 桌布目錄 桌布下載目錄 儲存位置 資料夾 變更目錄",
    L"User Settings User data folder Wallpaper folder Wallpaper directory Download folder Storage location Change folder"};
inline constexpr Text Island{L"灵动岛", L"動態島", L"Dynamic Island"};
inline constexpr Text IslandStandardMaterial{L"普通材质", L"普通材質", L"Standard material"};
inline constexpr Text IslandFeatures{L"灵动岛功能", L"動態島功能", L"Island Features"};
inline constexpr Text IslandWidgets{L"灵动岛组件", L"動態島元件", L"Island Widgets"};
inline constexpr Text Wallpaper{L"壁纸", L"桌布", L"Wallpapers"};
inline constexpr Text WallpaperSettings{L"壁纸设置", L"桌布設定", L"Wallpaper Settings"};
inline constexpr Text WallpaperSettingsTerms{
    L"壁纸设置 轮播 播放列表 更换间隔 随机 顺序 过渡 淡化",
    L"桌布設定 輪播 播放清單 更換間隔 隨機 順序 轉場 淡化",
    L"wallpaper settings slideshow playlist rotation interval shuffle order transition fade"};
inline constexpr Text WallpaperTerms{
    L"壁纸库 我的壁纸 预览 动态 静态 喜欢 点赞 下载 导入 显示器",
    L"桌布庫 我的桌布 預覽 動態 靜態 喜歡 按讚 下載 匯入 顯示器",
    L"wallpaper library my wallpapers preview live still likes downloads import display"};
inline constexpr Text DesktopWidgets{L"桌面组件", L"桌面元件", L"Desktop widgets"};
inline constexpr Text DesktopWidgetsTerms{
    L"桌面组件 时间 时钟 日历 天气 待办清单 黄历 性能 桌面音乐 音频频谱 番茄钟 时光 照片 视频 轮播 倒数日 倒计时 图标收纳",
    L"桌面元件 時間 時鐘 日曆 天氣 待辦清單 黃曆 效能 桌面音樂 音訊頻譜 番茄鐘 時光 相片 影片 輪播 倒數日 倒計時 圖示收納",
    L"desktop widgets time clock calendar weather to-do list tasks todo almanac performance desktop music audio spectrum pomodoro moments photos videos slideshow countdown organizer"};
inline constexpr Text WidgetTime{L"时间", L"時間", L"Time"};
inline constexpr Text WidgetCalendar{L"日历", L"日曆", L"Calendar"};
inline constexpr Text WidgetWeather{L"天气", L"天氣", L"Weather"};
inline constexpr Text WidgetTodayTodo{L"待办清单", L"待辦清單", L"To-do list"};
inline constexpr Text TodoTerms{
    L"任务 列表 日历 月历 四象限 重要 紧急",
    L"任務 列表 日曆 月曆 四象限 重要 緊急",
    L"tasks todo list calendar month quadrants matrix important urgent"};
inline constexpr Text WidgetAlmanac{L"黄历", L"黃曆", L"Almanac"};
inline constexpr Text WidgetPerformance{L"性能", L"效能", L"Performance"};
inline constexpr Text WidgetMusic{L"桌面音乐", L"桌面音樂", L"Desktop music"};
inline constexpr Text WidgetSpectrum{L"音频频谱", L"音訊頻譜", L"Audio spectrum"};
inline constexpr Text WidgetPomodoro{L"番茄钟", L"番茄鐘", L"Pomodoro"};
inline constexpr Text WidgetMoments{L"时光", L"時光", L"Moments"};
inline constexpr Text WidgetCountdown{L"倒数日", L"倒數日", L"Countdown"};
inline constexpr Text WidgetOrganizer{L"图标收纳", L"圖示收納", L"Organizer"};
namespace wall {
inline constexpr Text AddToPlaylist{L"加入轮播", L"加入輪播", L"Add to playlist"};
inline constexpr Text RemoveFromPlaylist{L"移出轮播", L"移出輪播", L"Remove from playlist"};
inline constexpr Text PlaylistDone{L"完成", L"完成", L"Done"};
inline constexpr Text SelectForPlaylist{L"选择要加入轮播的壁纸", L"選擇要加入輪播的桌布", L"Select wallpapers for the playlist"};
inline constexpr Text PlaylistSaveFailed{L"播放列表保存失败，请重试。", L"播放清單儲存失敗，請再試一次。", L"Could not save the playlist. Try again."};
inline constexpr Text Search{L"搜索壁纸", L"搜尋桌布", L"Search"};
inline constexpr Text MineShort{L"我的壁纸", L"我的桌布", L"Mine"};
inline constexpr Text Categories{L"壁纸分类", L"桌布分類", L"Categories"};
inline constexpr Text More{L"加载更多壁纸", L"載入更多桌布", L"Load more wallpapers"};
inline constexpr Text MoreMatches{L"继续搜索", L"繼續搜尋", L"Search more"};
inline constexpr Text Return{L"返回", L"返回", L"Back"};
inline constexpr Text Library{L"壁纸库", L"桌布庫", L"Library"};
inline constexpr Text Mine{L"我的壁纸", L"我的桌布", L"My Wallpapers"};
inline constexpr Text All{L"全部", L"全部", L"All"};
inline constexpr Text Saved{L"已喜欢", L"已喜歡", L"Liked"};
inline constexpr Text Local{L"本地导入", L"本機匯入", L"Imported"};
inline constexpr Text Downloaded{L"已下载", L"已下載", L"Downloads"};
inline constexpr Text Import{L"导入", L"匯入", L"Import"};
inline constexpr Text Loading{L"正在加载壁纸…", L"正在載入桌布…", L"Loading wallpapers…"};
inline constexpr Text Processing{L"正在处理…", L"正在處理…", L"Working…"};
inline constexpr Text NoMatches{L"没有符合条件的壁纸", L"沒有符合條件的桌布", L"No matching wallpapers"};
inline constexpr Text EmptyMine{L"还没有壁纸", L"還沒有桌布", L"No wallpapers yet"};
inline constexpr Text EmptyDownloads{L"还没有下载或导入壁纸", L"還沒有下載或匯入桌布", L"No downloads or imports yet"};
inline constexpr Text EmptyDownloadsHint{
    L"从壁纸库下载，或点击右上角的 + 导入本地文件。",
    L"從桌布庫下載，或點選右上角的 + 匯入本機檔案。",
    L"Download a wallpaper or use + to import a local file."};
inline constexpr Text EmptyHint{L"喜欢、下载的壁纸和导入的本地文件会出现在这里。", L"喜歡、下載的桌布和匯入的本機檔案會出現在這裡。", L"Liked wallpapers, downloads and imported files appear here."};
inline constexpr Text Preview{L"预览壁纸", L"預覽桌布", L"Preview"};
inline constexpr Text RetryPreview{L"重新加载视频预览", L"重新載入影片預覽", L"Retry video preview"};
inline constexpr Text ApplyNow{L"应用", L"套用", L"Apply"};
inline constexpr Text DownloadApply{L"下载并应用", L"下載並套用", L"Download & apply"};
inline constexpr Text Unapply{L"取消应用", L"取消套用", L"Unapply"};
inline constexpr Text Screen{L"屏幕", L"螢幕", L"Screen "};
inline constexpr Text ChooseScreen{L"选择屏幕", L"選擇螢幕", L"Choose display"};
inline constexpr Text MainScreen{L"主屏", L"主螢幕", L"Main"};
inline constexpr Text TotalLikes{L"喜欢总数", L"喜歡總數", L"Likes"};
inline constexpr Text TotalDownloads{L"下载总数", L"下載總數", L"Downloads"};
inline constexpr Text NoCover{L"暂无预览", L"暫無預覽", L"No preview"};
inline constexpr Text RetryCover{L"重新加载封面", L"重新載入封面", L"Retry cover"};
inline constexpr Text LikeSignIn{L"登录后即可点赞", L"登入後即可按讚", L"Sign in to like wallpapers."};
inline constexpr Text LikeFailed{L"点赞失败，请稍后重试", L"按讚失敗，請稍後重試", L"Couldn’t update like. Try again later."};
inline constexpr Text MissingFile{L"文件丢失", L"檔案遺失", L"Missing"};
inline constexpr Text Favorite{L"加入喜欢", L"加入喜歡", L"Like"};
inline constexpr Text Unfavorite{L"取消喜欢", L"取消喜歡", L"Unlike"};
inline constexpr Text Download{L"下载壁纸", L"下載桌布", L"Download"};
inline constexpr Text Apply{L"设置壁纸", L"設定桌布", L"Apply"};
inline constexpr Text CancelDownload{L"取消下载", L"取消下載", L"Cancel"};
inline constexpr Text CancelQueue{L"取消排队", L"取消排隊", L"Unqueue"};
inline constexpr Text Active{L"使用中", L"使用中", L"Active"};
inline constexpr Text Paused{L"已暂停", L"已暫停", L"Paused"};
inline constexpr Text AutoPaused{L"自动暂停", L"自動暫停", L"Auto-paused"};
inline constexpr Text Pause{L"暂停", L"暫停", L"Pause"};
inline constexpr Text Resume{L"继续", L"繼續", L"Resume"};
inline constexpr Text Stop{L"停止壁纸", L"停止桌布", L"Stop"};
inline constexpr Text Displays{L"所有显示器", L"所有顯示器", L"All displays"};
inline constexpr Text Primary{L"主显示器", L"主顯示器", L"Main display"};
inline constexpr Text Remove{L"移除", L"移除", L"Remove"};
inline constexpr Text ConfirmRemove{L"移除壁纸？", L"移除桌布？", L"Remove wallpaper?"};
inline constexpr Text RemoveHint{L"仅移除 Lume 中的本地副本。", L"僅移除 Lume 中的本機副本。", L"Only the local copy in Lume will be removed."};
inline constexpr Text CancelRemove{L"取消", L"取消", L"Cancel"};
inline constexpr Text Missing{L"文件已丢失，请重新导入或下载。", L"檔案已遺失，請重新匯入或下載。", L"File missing. Import or download it again."};
inline constexpr Text Unavailable{L"壁纸已不可用，请返回列表。", L"桌布已無法使用，請返回清單。", L"Wallpaper unavailable. Return to the list."};
inline constexpr Text CatalogFailed{L"无法更新壁纸库，请检查网络。", L"無法更新桌布庫，請檢查網路。", L"Check your connection and try again."};
inline constexpr Text Offline{L"暂时无法更新，正在显示本地缓存。", L"暫時無法更新，正在顯示本機快取。", L"Offline. Showing cached wallpapers."};
inline constexpr Text Quota{L"免费额度已用尽。", L"免費額度已用盡。", L"Free downloads used up."};
inline constexpr Text VipQuota{L"系统繁忙", L"系統繁忙", L"System busy"};
inline constexpr Text Auth{L"无法验证下载额度，请检查登录状态和网络。", L"無法驗證下載額度，請檢查登入狀態和網路。", L"Check your sign-in and connection to download."};
inline constexpr Text Player{L"播放器不可用，请检查安装文件。", L"播放器無法使用，請檢查安裝檔案。", L"Player unavailable. Check the installation."};
inline constexpr Text InUse{L"壁纸正在使用，请先停止播放。", L"桌布使用中，請先停止播放。", L"Stop the wallpaper before removing it."};
inline constexpr Text InvalidImport{L"导入失败，请检查文件和格式。", L"匯入失敗，請檢查檔案和格式。", L"Import failed. Check the file and format."};
inline constexpr Text SaveFailed{L"无法保存更改，请检查存储空间后重试。", L"無法儲存變更，請檢查儲存空間後重試。", L"Could not save changes. Check storage and retry."};
inline constexpr Text DisplayMissing{L"显示器已断开，请重新选择。", L"顯示器已中斷連線，請重新選擇。", L"Display disconnected. Choose another display."};
inline constexpr Text Failed{L"壁纸操作失败，请重试。", L"桌布操作失敗，請重試。", L"Wallpaper action failed. Please try again."};
inline constexpr Text DownloadStarting{L"准备下载", L"準備下載", L"Preparing"};
inline constexpr Text DownloadNetwork{L"下载中断，请检查网络后重试。", L"下載中斷，請檢查網路後重試。", L"Download interrupted. Check your connection."};
inline constexpr Text DownloadInvalid{L"壁纸文件校验失败，请重新下载。", L"桌布檔案驗證失敗，請重新下載。", L"File verification failed. Download again."};
inline constexpr Text DownloadStorage{L"无法保存壁纸，请检查磁盘空间和权限。", L"無法儲存桌布，請檢查磁碟空間和權限。", L"Could not save wallpaper. Check disk space and permissions."};
inline constexpr Text DownloadFailure(std::string_view code, Text fallback) {
    if (code == "WALLPAPER_LEGACY_STORAGE_UNAVAILABLE")
        return {L"旧壁纸库暂时无法访问，请检查原存储位置后重试。", L"舊桌布庫暫時無法存取，請檢查原儲存位置後重試。",
                L"Check the original wallpaper folder and try again."};
    if (code == "WALLPAPER_HTTP_404" || code == "WALLPAPER_HTTP_410") return Unavailable;
    if (code == "WALLPAPER_SHA256_MISMATCH" || code == "WALLPAPER_SIZE_MISMATCH" ||
        code == "WALLPAPER_RANGE_MISMATCH" || code == "WALLPAPER_CONTENT_TYPE_INVALID" ||
        code == "WALLPAPER_CONTENT_ENCODING" || code == "WALLPAPER_DOWNLOAD_TOO_LARGE") return DownloadInvalid;
    if (code.find("WALLPAPER_HTTP_") == 0 || code == "WALLPAPER_RANGE_UNSUPPORTED") return DownloadNetwork;
    if (code.find("WALLPAPER_PROTECTION_") == 0 || code == "WALLPAPER_DOWNLOAD_REPLACE" ||
        code == "WALLPAPER_LIBRARY_WRITE" || code == "WALLPAPER_LIBRARY_REPLACE") return DownloadStorage;
    return fallback;
}
}
inline constexpr Text IslandTerms{
    L"灵动岛功能 消息通知 喝水 久坐 睡眠 下班 降温 QQ 微信 剪切板 文件暂存 音频播放 灵动岛组件 预览 收缩态 展开态 岛内 未加入 农历 日期 时钟 网速 电量 处理器 天气 外观 样式 大小 材质 液态 磨砂 普通 动画 打开方式 点击展开 悬停展开 悬停延迟 展开速度 收缩速度 弹动幅度 "
    L"显示器 通知 播放弹出 空闲时自动隐藏 全屏时隐藏 显示层级 桌面层 应用上方 音乐 文件 剪贴板",
    L"靈動島 動態島功能 訊息通知 喝水 久坐 睡眠 下班 降溫 QQ 微信 檔案暫存 音訊播放 動態島元件 預覽 收合態 展開模式 島內 未加入 農曆 日期 時鐘 網速 電量 處理器 天氣 外觀 樣式 大小 材質 液態 磨砂 一般 動畫 開啟方式 按一下展開 懸停展開 懸停延遲 展開速度 收合速度 彈動幅度 "
    L"顯示器 通知 播放彈出 閒置時自動隱藏 全螢幕時隱藏 顯示層級 桌面層 應用程式上方 音樂 檔案 剪貼簿",
    L"island features daily care water stand bedtime off work QQ WeChat file stash audio playback dynamic island widgets preview collapsed compact expanded in island not added lunar date clock network battery processor weather appearance notch capsule style size material liquid frosted standard glass animation expansion mode click to expand "
    L"hover to expand hover delay expand collapse speed bounce amount display screen notifications playback hide idle full screen "
    L"display layer desktop layer above applications music files clipboard"};
inline constexpr Text GeneralTerms{
    L"关于本机 软件更新 检查更新 下载更新 安装并重启 更新通知 此版本的新功能 偏好设置 语言 开机启动 开机自启 天气位置 手动定位 城市 材质设置 全局材质 液态 磨砂",
    L"通用 關於本機 軟體更新 檢查更新 下載更新 安裝並重新啟動 更新通知 此版本的新功能 偏好設定 語言 開機啟動 開機自啟 天氣位置 手動定位 城市 材質設定 全域材質 液態 磨砂",
    L"About This PC Software Update Check for updates Download update Install and restart Update notifications What’s New "
    L"Preferences Language Startup Start with Windows Launch at sign-in Autostart Weather Location City Material Settings Liquid Frosted Glass"};
inline constexpr Text GeneralDescription{
    L"管理软件更新、语言、开机启动、材质和用户数据。",
    L"管理軟體更新、語言、開機啟動、材質和使用者資料。",
    L"Manage updates, language, startup, materials, and user data."};
inline constexpr std::array<Text, 3> GeneralTitles{{
    {L"关于本机", L"關於本機", L"About This PC"},
    {L"软件更新", L"軟體更新", L"Software Update"},
    {L"此版本的新功能", L"此版本的新功能", L"What’s New"},
}};
inline constexpr Text WhatsNew{
    L"全新设置窗口，支持登录账户、修改名字和更换头像。",
    L"全新設定視窗，支援登入帳戶、修改名字和更換頭像。",
    L"Sign in and change your name or photo in the new Settings window."};
inline constexpr Text Preferences{L"偏好设置", L"偏好設定", L"Preferences"};
inline constexpr Text Language{L"语言", L"語言", L"Language"};
inline constexpr Text Startup{L"开机启动", L"開機啟動", L"Start with Windows"};
inline constexpr Text Location{L"位置", L"位置", L"Location"};
inline constexpr Text LocationUnset{L"未设置", L"未設定", L"Not set"};
inline constexpr Text LocationHint{L"请在「通用 → 位置」中手动选择城市。", L"請在「一般 → 位置」中手動選擇城市。",
    L"Choose a city in General → Location."};
inline constexpr Text ChooseLocation{L"去设置", L"前往設定", L"Set location"};
// Autonyms stay readable when a user needs to switch back from an unfamiliar language.
inline constexpr std::array<const wchar_t*, 3> LanguageNames{L"简体中文", L"繁體中文", L"English"};
inline constexpr std::array<const char*, 3> LanguageCodes{"zh-CN", "zh-TW", "en"};

inline constexpr Text Name{L"名字", L"名字", L"Name"};
inline constexpr Text Photo{L"头像", L"頭像", L"Photo"};
inline constexpr Text SignOut{L"退出登录", L"登出", L"Sign Out"};
inline constexpr Text SignIn{L"登录", L"登入", L"Sign In"};
inline constexpr Text SigningIn{L"正在登录…", L"正在登入…", L"Signing in…"};
inline constexpr Text RestoringAccount{L"正在恢复登录…", L"正在恢復登入…", L"Restoring sign-in…"};
inline constexpr Text SignedOut{L"未登录", L"未登入", L"Signed out"};
inline constexpr Text CancelLogin{L"取消登录", L"取消登入", L"Cancel Sign-In"};
inline constexpr Text RetryLogin{L"立即重试", L"立即重試", L"Retry now"};
inline constexpr Text RestoreUnavailable{
    L"账户服务暂未响应，将自动重试。", L"帳戶服務暫未回應，將自動重試。",
    L"Account service is not responding. Retrying automatically."};
inline constexpr Text InvalidOrganizerName{L"请输入 1 至 80 个字符的名称。", L"請輸入 1 至 80 個字元的名稱。", L"Enter a name with 1 to 80 characters."};
inline constexpr Text Saving{L"保存中…", L"儲存中…", L"Saving…"};
inline constexpr Text AccountUnavailable{L"账户服务暂时不可用", L"帳戶服務暫時無法使用", L"Account services are unavailable."};
inline constexpr Text AccountReadFailed{L"无法读取账户状态。", L"無法讀取帳戶狀態。", L"Couldn’t read the account status."};
inline constexpr Text NetworkFailed{L"连接失败，请检查网络后重试。", L"連線失敗，請檢查網路後重試。", L"Check your connection and try again."};
inline constexpr Text DeviceInactive{L"此设备已退出，请重新登录。", L"此裝置已登出，請重新登入。", L"This device was signed out. Sign in again."};
inline constexpr Text InvalidName{L"请输入 2 至 32 个字符的名字。", L"請輸入 2 至 32 個字元的名字。", L"Enter a name with 2 to 32 characters."};
inline constexpr Text InvalidPhoto{L"请选择有效的 JPG、PNG 或 WebP 图片。", L"請選擇有效的 JPG、PNG 或 WebP 圖片。", L"Choose a valid JPG, PNG, or WebP image."};
inline constexpr Text PhotoTooLarge{L"请选择不超过 2 MB 的图片。", L"請選擇不超過 2 MB 的圖片。", L"Choose an image no larger than 2 MB."};
inline constexpr Text UploadFailed{L"头像上传失败，请重试。", L"頭像上傳失敗，請重試。", L"Couldn’t upload your photo. Try again."};
inline constexpr Text StorageFailed{
    L"无法更新本机登录状态，请检查存储权限后重试。", L"無法更新本機登入狀態，請檢查儲存權限後重試。",
    L"Couldn’t save sign-in details. Check storage permissions."};
inline constexpr Text BrowserFailed{L"无法打开默认浏览器，请重试。", L"無法開啟預設瀏覽器，請重試。", L"Couldn’t open your default browser. Try again."};
inline constexpr Text LoginServiceFailed{L"无法启动本机登录服务，请重试。", L"無法啟動本機登入服務，請重試。", L"Couldn’t start the sign-in service. Try again."};
inline constexpr Text LoginExpired{L"本次授权已结束，请重新登录。", L"本次授權已結束，請重新登入。", L"Authorization ended. Sign in again."};
inline constexpr Text AccountFailed{L"账户操作失败，请重试。", L"帳戶操作失敗，請重試。", L"The account action failed. Try again."};
// The browser handoff uses UTF-8. Only static, trusted copy is inserted into its HTML.
inline constexpr std::string_view LoginReceived(std::string_view language) {
    if (language == "en") return "Sign-in request received. Return to Lume to see the result.";
    if (language == "zh-TW") return "已收到登入要求，請返回 Lume 查看結果。";
    return "已收到登录请求，请返回 Lume 查看结果。";
}

inline constexpr Text StartupConflict{L"开机启动项与其他程序冲突。", L"開機啟動項目與其他程式衝突。", L"Another app is using this startup entry."};
inline constexpr Text StartupReadFailed{L"无法读取开机启动状态。", L"無法讀取開機啟動狀態。", L"Couldn’t read the startup setting."};
inline constexpr Text StartupDisabled{
    L"Windows 已禁用自启，请在任务管理器中重新启用。",
    L"Windows 已停用自動啟動，請在工作管理員中重新啟用。",
    L"Windows disabled startup. Re-enable it in Task Manager."};
inline constexpr Text StartupMigrationFailed{
    L"开机启动接续未完成，原启动项已保留。请重试开关或重新打开 Lume。",
    L"開機啟動接續未完成，原啟動項目已保留。請重試開關或重新開啟 Lume。",
    L"Startup migration is incomplete. Existing entries were kept. Retry the switch or reopen Lume."};
inline constexpr Text StartupSaveFailed{L"无法保存开机启动设置。", L"無法儲存開機啟動設定。", L"Couldn’t save the startup setting."};
inline constexpr Text StartupPathFailed{L"无法读取当前程序路径。", L"無法讀取目前的程式路徑。", L"Couldn’t read the app path."};
inline constexpr Text SettingsSaveFailed{L"无法保存设置，请稍后重试。", L"無法儲存設定，請稍後重試。", L"Couldn’t save settings. Try again later."};
inline constexpr Text InvalidLanguage{L"无法应用所选语言。", L"無法套用所選語言。", L"Couldn’t apply the selected language."};
inline constexpr Text SettingsBusy{L"设置正在应用，请稍候。", L"正在套用設定，請稍候。", L"Applying settings. Please wait."};
inline constexpr Text SettingsUnavailable{L"设置暂时不可用。", L"設定暫時無法使用。", L"Settings are temporarily unavailable."};

inline constexpr Text DeviceName{L"设备名称", L"裝置名稱", L"Device name"};
inline constexpr Text Processor{L"处理器", L"處理器", L"Processor"};
inline constexpr Text Memory{L"内存", L"記憶體", L"Memory"};
inline constexpr Text Graphics{L"显卡", L"顯示卡", L"Graphics"};
inline constexpr Text System{L"系统", L"系統", L"System"};
inline constexpr Text WindowsVersion{L"Windows 版本", L"Windows 版本", L"Windows version"};
inline constexpr Text BuildNumber{L"版本号", L"組建編號", L"OS build"};
inline constexpr Text InstalledVersion{L"已安装的版本", L"已安裝的版本", L"Installed version"};
inline constexpr Text LatestVersion{L"最新版本", L"最新版本", L"Latest version"};
inline constexpr Text CheckUpdates{L"检查更新", L"檢查更新", L"Check Now"};
inline constexpr Text Checking{L"检查中…", L"檢查中…", L"Checking…"};
inline constexpr Text UpdateNotify{L"有更新时通知我", L"有更新時通知我", L"Notify me about updates"};
inline constexpr Text UpdateReminder{L"发现新版本", L"發現新版本", L"Update available"};
inline constexpr Text NotifyDescription{
    L"每天首次打开设置时弹窗提醒，更新入口保留在左下角。", L"每天首次開啟設定時彈出提醒，更新入口保留在左下角。",
    L"Show a daily alert on first open. Updates stay in the sidebar."};
inline constexpr Text DownloadUpdate{L"下载更新", L"下載更新", L"Download Update"};
inline constexpr Text RetryUpdateDownload{L"重新下载", L"重新下載", L"Retry Download"};
inline constexpr Text CancelUpdate{L"取消下载", L"取消下載", L"Cancel Download"};
inline constexpr Text InstallUpdate{L"安装并重启", L"安裝並重新啟動", L"Install and Restart"};
inline constexpr Text UpdateReadyTitle{L"更新已就绪", L"更新已就緒", L"Update ready"};
inline constexpr Text UpdateDownloadingTitle{L"正在下载", L"正在下載", L"Downloading"};
inline constexpr Text UpdateInstallingTitle{L"正在安装", L"正在安裝", L"Installing"};
inline constexpr Text UpdateInstallHint{
    L"下载完成后，点击「安装并重启」。Lume 会自动退出，安装完成后重新打开。",
    L"下載完成後，按一下「安裝並重新啟動」。Lume 會自動結束，安裝完成後重新開啟。",
    L"After downloading, select Install and Restart. Lume will close and reopen when the update is installed."};
inline constexpr Text UpdateDownloading{L"正在下载更新", L"正在下載更新", L"Downloading update"};
inline constexpr Text UpdateCancelling{L"正在取消下载…", L"正在取消下載…", L"Cancelling download…"};
inline constexpr Text UpdateCancelled{L"已取消下载。", L"已取消下載。", L"Download cancelled."};
inline constexpr Text UpdateDownloadFailed{L"下载失败，请检查网络和可用空间后重试。", L"下載失敗，請檢查網路和可用空間後重試。", L"Download failed. Check your connection and free space, then retry."};
inline constexpr Text UpdateChecksumFailed{L"安装包校验失败，请重新下载。", L"安裝檔驗證失敗，請重新下載。", L"Update verification failed. Download it again."};
inline constexpr Text UpdateReady{L"更新已下载并通过校验，可以安装。", L"更新已下載並通過驗證，可以安裝。", L"Update verified and ready to install."};
inline constexpr Text UpdateInstalling{L"正在安装更新，完成后将自动重新打开。", L"正在安裝更新，完成後將自動重新開啟。", L"Installing update. Lume will reopen automatically."};
inline constexpr Text UpdateInstallFailed{L"无法启动安装程序，请重试。", L"無法啟動安裝程式，請重試。", L"Couldn’t start the installer. Try again."};
inline constexpr Text UpdateInstallTimeout{L"安装未完成，请重试。", L"安裝未完成，請重試。", L"Installation didn’t finish. Try again."};
inline constexpr Text NotChecked{L"尚未检查", L"尚未檢查", L"Not checked yet"};
inline constexpr Text CheckingStatus{L"正在检查更新。", L"正在檢查更新。", L"Checking for updates."};
inline constexpr Text Unavailable{L"无法获取", L"無法取得", L"Unavailable"};
inline constexpr Text UpdateCheckFailed{L"检查更新失败，请稍后重试。", L"檢查更新失敗，請稍後重試。", L"Couldn’t check for updates. Try again later."};
inline constexpr Text NoUpdates{L"暂无可用的在线更新。", L"目前沒有可用的線上更新。", L"No online updates are available."};
inline constexpr Text UpdateAvailable{L"有新的版本可用。", L"有新版本可用。", L"A new version is available."};
inline constexpr Text CurrentVersion{L"已是最新版本。", L"已是最新版本。", L"You’re up to date."};
inline constexpr Text UpdateSaveFailed{L"无法保存更新设置，请重试。", L"無法儲存更新設定，請重試。", L"Couldn’t save update settings. Try again."};
} // namespace lume::remake::labels
