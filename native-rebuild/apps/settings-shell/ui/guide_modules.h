#pragma once
#include "apps/settings-shell/ui/navigation.h"
#include "apps/settings-shell/ui/settings_rows.h"

namespace lume::remake::guide {
using labels::Text;
struct Step { GuideAnchor anchor; Text title, hint; };
struct Module {
    Page page;
    unsigned color;
    const wchar_t* glyph;
    Text summary;
    const Step* steps;
    std::size_t count;
};

inline constexpr Step Wallpaper[] = {
    {{0,0}, {L"从分类开始挑壁纸",L"從分類開始挑桌布",L"Browse by category"},
        {L"点一个分类，下方就会换成这一类壁纸。找不到想看的分类时，点右上角的箭头翻页。",L"點選分類，下方就會換成這類桌布。找不到想看的分類時，按右上角的箭頭翻頁。",L"Choose a category to see its wallpapers below. Use the arrows at the top right to find more categories."}},
    {{0,1}, {L"用关键词找壁纸",L"用關鍵字找桌布",L"Search by name"},
        {L"点搜索框，输入壁纸名称中的几个字。清空关键词就能回到当前分类。壁纸库和我的壁纸可以分别搜索。",L"點搜尋框，輸入桌布名稱中的幾個字。清空關鍵字就能回到目前分類。桌布庫和我的桌布可以分別搜尋。",L"Enter part of a title. Clear the search to return to the category. The library and your collection have separate searches."}},
    {{0,2}, {L"预览与应用",L"預覽與套用",L"Preview and apply"},
        {L"点封面打开预览，喜欢就点爱心。要换到桌面上，点「应用」再选屏幕。没有结果时，先清空搜索或换个分类。",L"點封面開啟預覽，喜歡就點愛心。要換到桌面上，按「套用」再選螢幕。沒有結果時，先清空搜尋或換個分類。",L"Open a cover, then use the heart to save it or Apply to choose a display. No results? Try a different search or category."}},
    {{1,0}, {L"回到我的壁纸",L"回到我的桌布",L"Your collection"},
        {L"这里集中显示你喜欢、下载和导入的壁纸。点左边的「壁纸库」就能继续浏览在线内容。",L"這裡集中顯示你喜歡、下載和匯入的桌布。點左邊的「桌布庫」就能繼續瀏覽線上內容。",L"Find your likes, downloads and imports here. Switch back to Library whenever you want to browse online."}},
    {{1,1}, {L"筛选收藏和下载",L"篩選收藏與下載",L"Filter your collection"},
        {L"打开筛选菜单，选「已喜欢」找点过爱心的壁纸，或选「已下载」查看下载内容。选「全部」恢复完整列表。",L"開啟篩選選單，選「已喜歡」找點過愛心的桌布，或選「已下載」查看下載內容。選「全部」恢復完整清單。",L"Choose Liked for wallpapers you marked with a heart, or Downloaded for saved files. Select All to clear the filter."}},
    {{1,2}, {L"导入自己的壁纸",L"匯入自己的桌布",L"Import a local file"},
        {L"点右上角的加号，从电脑选择图片或视频。导入后在「我的壁纸」中点开预览，再决定是否应用。",L"點右上角的加號，從電腦選擇圖片或影片。匯入後在「我的桌布」中點開預覽，再決定是否套用。",L"Use the plus button to choose an image or video on your PC. Open it in your collection to preview it before applying it."}},
};
inline constexpr Step Island[] = {
    {{0}, {L"让灵动岛出现在屏幕顶部",L"讓動態島出現在螢幕頂部",L"Show Dynamic Island"},
        {L"点右侧开关，屏幕顶部就会出现灵动岛。暂时不想打开也可以点下一步，先看看能设置什么。",L"點右側開關，螢幕頂部就會出現動態島。暫時不想開啟也能按下一步，先看看能設定什麼。",L"Use the switch to show the island at the top of the screen. You can also leave it off and preview the options with Next."}},
    {{1}, {L"挑选岛内组件",L"挑選島內元件",L"Choose island widgets"},
        {L"打开组件页，分别安排收缩和展开时显示的内容。试试把时间放在收缩态，展开后再看音乐控制。",L"開啟元件頁，分別安排收合和展開時顯示的內容。試試把時間放在收合狀態，展開後再看音樂控制。",L"Open the widget editor to set up both views. Try a clock in the compact view and music controls in the expanded view."}},
    {{1,1}, {L"管理提醒和工具",L"管理提醒與工具",L"Alerts and tools"},
        {L"点「灵动岛功能」，设置收缩时的音频播放、日常提醒和消息通知，或调整剪贴板历史和文件暂存。",L"點「動態島功能」，設定收合時的音訊播放、日常提醒與訊息通知，或調整剪貼簿歷史與檔案暫存。",L"Open Island Features to set up compact playback, daily reminders, alerts, clipboard history and the file stash."}},
    {{2,0,2}, {L"搭配形状和材质",L"搭配形狀與材質",L"Shape and material"},
        {L"用「样式」切换胶囊或刘海，再试试液态和磨砂。想让背景更简洁，可以把材质设成普通。",L"用「樣式」切換膠囊或瀏海，再試試液態和磨砂。想讓背景更簡潔，可以把材質設為一般。",L"Choose Capsule or Notch, then compare liquid and frosted glass. Choose Standard for a simpler background."}},
    {{2,2}, {L"调整灵动岛大小",L"調整動態島大小",L"Resize the island"},
        {L"向右拖动滑块可以放大灵动岛。如果遮住了窗口顶部的标签，就往左调小一点。",L"向右拖動滑桿可以放大動態島。如果遮住了視窗頂端的標籤，就往左調小一點。",L"Drag right to make the island larger. If it covers tabs near the top of a window, drag left to shrink it."}},
    {{3,0,2}, {L"点击还是悬停展开",L"點按或懸停展開",L"Click or hover"},
        {L"选悬停展开，鼠标停在岛上就能打开。经常路过时误触，可以增加悬停延迟，或改用点击展开。",L"選懸停展開，滑鼠停在島上就能開啟。經常路過時誤觸，可以增加懸停延遲，或改用點按展開。",L"Choose hover to expand without a click. If it opens as you pass by, increase the delay or switch to click."}},
    {{3,2,2}, {L"调整展开动效",L"調整展開動畫",L"Tune the motion"},
        {L"速度决定展开和收起需要多久，弹动幅度决定停下时的回弹。想更干脆，可以选快速和轻微。",L"速度決定展開和收合需要多久，彈動幅度決定停下時的回彈。想更俐落，可以選快速和輕微。",L"Speed controls how long the transition takes. Bounce controls the spring at the end. Try a fast speed with subtle bounce."}},
    {{4,0}, {L"选择显示器",L"選擇顯示器",L"Choose a display"},
        {L"多屏时可以指定一块屏幕，或选「所有显示器」。只想跟随 Windows 的主屏设置，就选主显示器。",L"多螢幕時可以指定一個螢幕，或選「所有顯示器」。只想跟隨 Windows 的主螢幕設定，就選主顯示器。",L"Choose a specific monitor or all displays. Main display follows the primary screen you set in Windows."}},
    {{4,1}, {L"决定什么时候弹出",L"決定何時彈出",L"Choose when to pop up"},
        {L"更新通知和播放弹出可以分别控制。关掉播放弹出后，切歌或复制内容就不会主动唤出灵动岛。",L"更新通知和播放彈出可以分別控制。關掉播放彈出後，切歌或複製內容就不會主動喚出動態島。",L"Control update notices separately from playback. Turn off playback pop-ups to avoid interruptions when changing tracks or copying."}},
    {{4,2,2}, {L"空闲和全屏时隐藏",L"閒置與全螢幕時隱藏",L"Hide when idle or full screen"},
        {L"不常看时可以让灵动岛空闲后自动隐藏。看电影或玩游戏不想被遮挡，就打开全屏时隐藏。",L"不常看時可以讓動態島閒置後自動隱藏。看電影或玩遊戲不想被遮擋，就開啟全螢幕時隱藏。",L"Let the island hide when idle. Turn on full-screen hiding to keep movies and games unobstructed."}},
    {{4,4}, {L"放在桌面还是应用上方",L"放在桌面或應用程式上方",L"Set the display layer"},
        {L"选桌面层，普通窗口会盖住灵动岛。想在其他应用里也能看到它，就选应用上方。",L"選桌面層，一般視窗會蓋住動態島。想在其他應用程式裡也能看到它，就選應用程式上方。",L"Use the desktop layer to let windows cover the island, or keep it above applications for quick access."}},
};
inline constexpr Step Dock[] = {
    {{0}, {L"把常用应用放到手边", L"讓常用程式隨手可用", L"Show the Dock"},
        {L"打开开关，桌面上就会出现 Dock。关闭设置窗口后它仍可使用。也可以先点下一步预览各项设置。", L"開啟開關，桌面上就會出現 Dock。關閉設定視窗後仍可使用。也可以先按下一步預覽各項設定。", L"Turn on the Dock to keep apps handy after you close Settings. Or leave it off and choose Next to preview the options."}},
    {{1,0,2}, {L"搭配材质和圆角", L"搭配材質與圓角", L"Material and corners"},
        {L"试试液态、磨砂或亚克力。想只保留图标就把材质选为「无」。拖动圆角滑块可以改变底板的弧度。", L"試試液態、磨砂或壓克力。想只保留圖示就把材質選為「無」。拖曳圓角滑桿可以改變底板的弧度。", L"Try liquid, frosted or acrylic. Choose None to remove the backdrop. Drag the slider to round the corners."}},
    {{1,2,2}, {L"调整图标的疏密", L"調整圖示的疏密", L"Size and spacing"},
        {L"图标大小控制单个图标的尺寸，间距控制相邻图标之间的空隙。如果 Dock 太长，先试着缩小间距。", L"圖示大小控制單一圖示的尺寸，間距控制相鄰圖示之間的空隙。如果 Dock 太長，先試著縮小間距。", L"Size changes each icon. Spacing adjusts the gap between icons. If the Dock is too long, try reducing spacing first."}},
    {{1,4}, {L"给图标添加倒影", L"為圖示加入倒影", L"Icon reflections"},
        {L"打开后，下方会出现倒影比例和透明度。比例调小，倒影就更短；想淡一点，可以增加透明度。", L"開啟後，下方會出現倒影比例和透明度。比例調小，倒影就更短；想淡一點，可以增加透明度。", L"Enable reflections to reveal ratio and transparency. Reduce the ratio for shorter reflections or raise transparency to soften them."}},
    {{2,0,2}, {L"选择停靠位置", L"選擇停靠位置", L"Position and alignment"},
        {L"先选屏幕的上、下、左或右边，再决定沿这条边居中还是靠向一端。下方还可以选择显示器。", L"先選螢幕的上、下、左或右邊，再決定沿這條邊置中或靠向一端。下方還可以選擇顯示器。", L"Pick a screen edge, then center the Dock or move it to one end. You can also choose a monitor below."}},
    {{3,0}, {L"设置神灯动画", L"設定神燈動畫", L"Genie animation"},
        {L"开启后可调整动画时长。还可以分别选择还原、最大化、打开应用和关闭窗口时是否播放动画。", L"開啟後可調整動畫時間。還可以分別選擇還原、最大化、開啟程式和關閉視窗時是否播放動畫。", L"Enable Genie to adjust duration, then choose when to animate: restore and maximize, app opening, or window closing."}},
    {{4,0}, {L"从启动台找应用", L"從啟動台找程式", L"Launchpad"},
        {L"打开启动台后，可以从 Dock 进入应用列表。启动台大小和里面的图标大小可以分开调整。", L"開啟啟動台後，可以從 Dock 進入程式清單。啟動台大小和裡面的圖示大小可以分開調整。", L"Enable Launchpad to browse apps from the Dock. Resize the panel and its icons independently."}},
    {{5,0,2}, {L"显示正在运行的窗口", L"顯示執行中的視窗", L"Running apps"},
        {L"打开运行区后，可以选择用图标还是窗口预览来切换应用。开始菜单是否显示也可以单独设置。", L"開啟執行區後，可以選擇用圖示或視窗預覽來切換程式。開始功能表是否顯示也可以單獨設定。", L"Enable Running apps to switch windows using icons or previews. The Start menu has its own switch."}},
    {{6,0}, {L"需要时再唤出 Dock", L"需要時再喚出 Dock", L"Summon the Dock"},
        {L"启用唤出后，选择「触碰屏幕边缘」，把鼠标移到 Dock 所在的那条边就能叫出它。", L"啟用喚出後，選擇「移至螢幕邊緣」，把滑鼠移到 Dock 所在的那條邊就能叫出它。", L"Enable summon and choose Touch the screen edge. Move the pointer to the edge where the Dock sits to bring it back."}},
};
inline constexpr Step Taskbar[] = {
    {{0}, {L"让壁纸透过任务栏", L"讓桌布透過工作列", L"Taskbar transparency"},
        {L"打开透明化后，任务栏背景会透出壁纸。只想改变外观时，保持下面的自动隐藏关闭即可。", L"開啟透明化後，工作列背景會透出桌布。只想改變外觀時，保持下方的自動隱藏關閉即可。", L"Turn on transparency to see the wallpaper through the taskbar. Leave auto-hide off if you only want to change the background."}},
    {{1,0}, {L"给桌面腾出空间", L"為桌面騰出空間", L"Hide the taskbar"},
        {L"开启后可以选择隐藏行为。「自动隐藏」适合偶尔还要用任务栏的情况；想一直收起，可以选择完全隐藏。", L"開啟後可以選擇隱藏行為。「自動隱藏」適合偶爾還要用工作列的情況；想一直收起，可以選擇完全隱藏。", L"Turn this on to choose a hiding mode. Use Auto-hide for occasional access or Completely hidden to keep the taskbar out of sight."}},
};
inline constexpr Step DesktopIcons[] = {
    {{0}, {L"保留文件，隐藏图标", L"保留檔案，隱藏圖示", L"Hide desktop icons"},
        {L"打开开关后，按下方的方式隐藏桌面图标。隐藏只改变显示状态，桌面上的文件和快捷方式仍然保留。", L"開啟開關後，依下方的方式隱藏桌面圖示。隱藏只改變顯示狀態，桌面上的檔案和捷徑仍然保留。", L"Enable hiding to control visibility. Your desktop files and shortcuts stay in place even when the icons are hidden."}},
    {{0,1}, {L"选择怎么恢复图标", L"選擇如何還原圖示", L"Show icons again"},
        {L"选「双击隐藏」，双击桌面空白处即可来回切换。选「完全隐藏」后，要回到这里切换模式或关闭图标隐藏。", L"選「按兩下隱藏」，按兩下桌面空白處即可切換。選「完全隱藏」後，要回到這裡切換模式或關閉圖示隱藏。", L"With double-click mode, double-click an empty desktop area to toggle icons. In Always hidden mode, come back here to show them again."}},
    {{0,1,2}, {L"空闲后自动收起", L"閒置後自動收起", L"Hide after inactivity"},
        {L"选择双击隐藏后，打开「空闲时隐藏图标」并设定延迟。任意输入可以恢复自动隐藏的图标，手动隐藏仍需双击。", L"選擇按兩下隱藏後，開啟「閒置時隱藏圖示」並設定延遲。任意輸入可以還原自動隱藏的圖示，手動隱藏仍需按兩下。", L"In double-click mode, turn on idle hiding and set a delay. Input can restore auto-hidden icons. Manually hidden ones still need a double-click."}},
};
inline constexpr Step DesktopWidgets[] = {
    {{0,0}, {L"添加桌面时钟", L"加入桌面時鐘", L"Add a clock"},
        {L"点卡片右下角的开关把时钟放上桌面。点卡片标题进入详情，可以挑选样式和字体。", L"點卡片右下角的開關把時鐘放上桌面。點卡片標題進入詳細設定，可以挑選樣式和字型。", L"Use the bottom-right switch to add a clock to your desktop. Open the card title to choose a style and font."}},
    {{0,1}, {L"调整日历配色", L"調整日曆配色", L"Style a calendar"},
        {L"打开日历卡片选择样式。基础色决定常规文字的颜色，强调色用来突出今天的日期。", L"開啟日曆卡片選擇樣式。基礎色決定一般文字顏色，強調色用來突顯今天的日期。", L"Open the calendar card to choose a style. The base color controls text and the accent highlights today."}},
    {{0,2}, {L"查看当地天气", L"查看當地天氣", L"Check local weather"},
        {L"开启天气组件即可查看当前天气和预报。城市不对时，到「通用」里的位置设置选择城市。", L"開啟天氣元件即可查看目前天氣和預報。城市不對時，到「一般」的位置設定選擇城市。", L"Enable Weather for current conditions and forecasts. To change the city, open Location in General."}},
    {{0,5}, {L"查看电脑负载", L"查看電腦負載", L"Monitor your PC"},
        {L"打开性能组件，在桌面查看处理器、显卡和内存用量。点卡片可以更换样式和配色。", L"開啟效能元件，在桌面查看處理器、顯示卡和記憶體用量。點卡片可以更換樣式與配色。", L"Enable the performance widget to see CPU, GPU and memory use. Open its card to change its style and colors."}},
    {{0,6}, {L"在桌面控制音乐", L"在桌面控制音樂", L"Control music"},
        {L"先让播放器播放一首歌，再打开音乐组件，就能直接在桌面查看曲目和控制播放。", L"先讓播放器播放一首歌，再開啟音樂元件，就能直接在桌面查看曲目和控制播放。", L"Play a song in your music app and enable this widget to see the track and control playback from your desktop."}},
    {{0,7}, {L"让频谱跟随声音变化", L"讓頻譜跟著聲音變化", L"Visualize audio"},
        {L"播放声音时打开频谱，观察线条随节奏变化。右键桌面上的频谱可以调节样式、线条宽度和间距。", L"播放聲音時開啟頻譜，觀察線條隨節奏變化。右鍵點選桌面上的頻譜可調節樣式、線條寬度和間距。", L"Play audio to see the spectrum react. Right-click it on your desktop to change style, line width and spacing."}},
    {{0,8}, {L"安排专注和休息", L"安排專注和休息", L"Focus with a timer"},
        {L"把番茄钟放到桌面，按工作节奏安排专注和休息时长。开始一轮计时后，可以随时查看剩余时间。", L"把番茄鐘放到桌面，依工作節奏安排專注和休息時間。開始計時後，可隨時查看剩餘時間。", L"Add a Pomodoro timer and set focus and break lengths. Start a session to see the remaining time on your desktop."}},
    {{0,9}, {L"轮播照片和视频", L"輪播照片與影片", L"Play personal media"},
        {L"打开时光组件的设置，选择想展示的照片或视频。开启组件后就能在桌面查看轮播。", L"開啟時光元件的設定，選擇想展示的照片或影片。開啟元件後就能在桌面查看輪播。", L"Open Moments and choose the photos or videos to show. Enable the widget to play them on your desktop."}},
    {{0,10}, {L"记录重要日子", L"記錄重要日子", L"Count the days"},
        {L"打开倒数日，设置日期和名称。未来的日期可以看还有几天，过去的日子可以看已经过了多久。", L"開啟倒數日，設定日期和名稱。未來的日期可以看還有幾天，過去的日子可以看已經過了多久。", L"Name an event and set its date. Count down to a future event or track the days since a past one."}},
    {{0,11}, {L"把文件归到收纳组", L"把檔案歸到收納群組", L"Organize files"},
        {L"用收纳组整理文件和快捷方式。双击组标题改名，右键菜单可以在图标和列表之间切换。", L"用收納群組整理檔案與捷徑。按兩下標題改名，在右鍵選單切換圖示或清單。", L"Group files and shortcuts, double-click the group title to rename it, or right-click to switch between icons and a list."}},
};
inline constexpr Step MenuBar[] = {
    {{0,0}, {L"显示顶部菜单栏", L"顯示頂部選單列", L"Show the menu bar"},
        {L"打开开关，菜单栏就会出现在屏幕顶部。也可以先选好材质和快捷入口，再开启菜单栏。", L"開啟開關，選單列就會出現在螢幕頂部。也可以先選好材質和快速入口，再開啟選單列。", L"Turn on the bar at the top of your screen, or set up its look and shortcuts before turning it on."}},
    {{1,0}, {L"选择菜单栏材质", L"選擇選單列材質", L"Choose a material"},
        {L"想让壁纸透出来，可以选「透明」。如果背景太花，看不清文字，试试「磨砂」或「液态玻璃」。", L"想讓桌布透出來，可以選「透明」。如果背景太花，看不清文字，試試「磨砂」或「液態玻璃」。", L"Choose Transparent to see the wallpaper through the bar. Try Frosted or Liquid glass if the text is hard to read."}},
    {{2,0,2}, {L"添加快捷入口", L"新增快速入口", L"Add shortcuts"},
        {L"分别打开「壁纸」和「组件」，就能从菜单栏直接换壁纸、添加桌面组件。只保留常用的入口也可以。", L"分別開啟「桌布」和「元件」，就能從選單列直接換桌布、新增桌面元件。也可以只保留常用的入口。", L"Turn on Wallpapers or Widgets to change your wallpaper or add a desktop widget right from the menu bar."}},
    {{3,0}, {L"查看应用菜单", L"查看應用程式選單", L"Show app menus"},
        {L"开启后，切换到支持的应用时，就能在顶部菜单栏找到它的「文件」「编辑」等菜单。", L"開啟後，切換到支援的應用程式時，就能在頂部選單列找到它的「檔案」「編輯」等選單。", L"Turn this on to see menus such as File and Edit in the bar when you switch to a supported app."}},
    {{4,0}, {L"选择显示范围", L"選擇顯示範圍", L"Choose displays"},
        {L"使用多块屏幕时，可以只在主显示器上显示菜单栏，也可以选择「所有显示器」。", L"使用多個螢幕時，可以只在主要顯示器上顯示選單列，也可以選擇「所有顯示器」。", L"If you have more than one screen, show the bar on your main display or on all displays."}},
    {{5,0,3}, {L"避免挡住窗口", L"避免擋住視窗", L"Keep windows clear"},
        {L"可以开启自动隐藏在鼠标移至屏幕顶部时再滑出，或保留顶部空间让最大化窗口排在下方，并在全屏时自动隐藏。", L"可以開啟自動隱藏在滑鼠移至螢幕頂部時再滑出，或保留頂部空間讓最大化視窗排在下方，並在全螢幕時自動隱藏。", L"Auto-hide the bar until you move the pointer to the top edge, or reserve top space and hide during full screen."}},
};
inline constexpr Step Materials[] = {
    {{0,0}, {L"选要调整的玻璃材质", L"選要調整的玻璃材質", L"Choose a glass profile"},
        {L"这里选择要编辑的参数。想让某个组件使用这种材质，还要到该组件的外观设置里选择液态或磨砂。", L"這裡選擇要編輯的參數。想讓某個元件使用這種材質，還要到該元件的外觀設定選擇液態或磨砂。", L"Choose which profile to edit here. To use it on a widget, select liquid or frosted glass in that widget’s appearance settings."}},
    {{1,0}, {L"控制背景的质感", L"控制背景的質感", L"Adjust the background"},
        {L"液态玻璃可以用折射厚度改变背景的扭曲感。磨砂玻璃则用取色强度决定壁纸颜色透进来的程度。", L"液態玻璃可用折射厚度改變背景的扭曲感。磨砂玻璃則用取色強度決定桌布顏色透進來的程度。", L"For liquid glass, thickness changes how the background bends. For frosted glass, color pickup adjusts how much wallpaper color comes through."}},
    {{1,4}, {L"调节模糊程度", L"調節模糊程度", L"Soften the backdrop"},
        {L"背景花纹影响阅读时，向右拖动增加模糊。想看清更多壁纸细节，就往左调低。", L"背景花紋影響閱讀時，向右拖曳增加模糊。想看清更多桌布細節，就往左調低。", L"Drag right for more blur if the background makes text hard to read. Drag left to show more wallpaper detail."}},
};
inline constexpr Step General[] = {
    {{0,0}, {L"查看版本和新功能", L"查看版本與新功能", L"Versions and updates"},
        {L"「关于本机」显示电脑信息。「软件更新」可检查版本，也可以在这里重看本版的新功能介绍。", L"「關於本機」顯示電腦資訊。「軟體更新」可檢查版本，也能在這裡重看本版的新功能介紹。", L"See device details in About, check for software updates, or revisit the features introduced in this version."}},
    {{0,1}, {L"切换界面语言", L"切換介面語言", L"Change language"},
        {L"打开语言菜单，选择简体中文、繁體中文或 English。切换后，设置界面和菜单会跟着更新。", L"開啟語言選單，選擇简体中文、繁體中文或 English。切換後，設定介面和選單都會更新。", L"Choose Simplified Chinese, Traditional Chinese or English. Settings and menus update when you switch languages."}},
    {{0,2}, {L"登录 Windows 后自动启动", L"登入 Windows 後自動啟動", L"Launch at sign-in"},
        {L"开启后，登录 Windows 时软件会在后台启动。想打开设置时，点系统托盘中的 Lume 图标。", L"開啟後，登入 Windows 時軟體會在背景啟動。想開啟設定時，點系統匣中的 Lume 圖示。", L"Start Lume in the background when you sign in to Windows. Open Settings from the system tray when needed."}},
    {{0,3}, {L"指定天气位置", L"指定天氣位置", L"Set your location"},
        {L"进入位置设置，选择想查看天气的城市。天气组件和灵动岛都会使用这里的位置。", L"進入位置設定，選擇想查看天氣的城市。天氣元件和動態島都會使用這裡的位置。", L"Open Location and choose a city. The weather widget and Dynamic Island use this location for forecasts."}},
    {{0,4}, {L"打开全局材质设置", L"開啟全域材質設定", L"Open material settings"},
        {L"点击这里，继续学习如何调整液态和磨砂玻璃的折射、取色和模糊程度。", L"點這裡，繼續學習如何調整液態與磨砂玻璃的折射、取色和模糊程度。", L"Select this row to continue with the material guide and learn how to adjust refraction, color pickup and blur."}},
};
inline constexpr Step MouseAppearance[] = {
    {{0,2}, {L"换一套鼠标指针", L"換一套滑鼠游標", L"Try a cursor theme"},
        {L"点「闪电」试试这套免费指针。想换回原来的系统指针，退出引导后点「鼠标样式」右侧的重置。", L"點「閃電」試試這套免費游標。想換回原來的系統游標，退出導覽後點「滑鼠樣式」右側的重設。", L"Select Lightning to try a free cursor theme. To restore your original pointer, exit the tour and use Reset beside Mouse styles."}},
    {{0,0}, {L"让小猫跟随鼠标", L"讓小貓跟隨滑鼠", L"Meet Midnight"},
        {L"会员可以选择「午夜黑猫」，让小猫跟着鼠标跑。选中后，在下方换皮肤、挑玩具，或让它在空闲时打盹。", L"會員可以選擇「午夜黑貓」，讓小貓跟著滑鼠跑。選取後，在下方換外觀、挑玩具，或讓牠在閒置時打盹。", L"Members can choose Midnight to have a cat follow the pointer. Pick a skin or toy below, or let the cat nap when idle."}},
    {{0,1}, {L"认识键鼠搭子", L"認識鍵鼠夥伴", L"Meet Desk Buddy"},
        {L"会员可以开启「键鼠搭子」。你打字或点击鼠标时，它会跟着敲键盘、按鼠标。两只猫也可以一起用。", L"會員可以開啟「鍵鼠夥伴」。你打字或點按滑鼠時，牠會跟著敲鍵盤、按滑鼠。兩隻貓也可以一起用。", L"Desk Buddy taps along as you type and click. Members can use it on its own or alongside Midnight."}},
    {{1,0}, {L"调整大小", L"調整大小", L"Adjust the size"},
        {L"向右拖动滑块可以放大当前指针或小猫，向左拖动可以缩小。两只猫的大小可以分别调整。", L"向右拖曳滑桿可以放大目前的游標或小貓，向左拖曳可以縮小。兩隻貓的大小可以分別調整。", L"Drag right to enlarge the selected pointer or cat, or left to shrink it. Each cat has its own size setting."}},
};

template<std::size_t N>
constexpr Module Topic(Page page, unsigned color, const wchar_t* glyph, Text summary, const Step (&steps)[N]) {
    return {page, color, glyph, summary, steps, N};
}
inline constexpr Module Modules[] = {
    Topic(Page::Wallpaper,0x139D8E,L"\uEB9F",{L"分类、预览与本地导入",L"分類、預覽與本機匯入",L"Browse and import"},Wallpaper),
    Topic(Page::Island,0x347CDB,L"\uE7F4",{L"组件、外观与展开方式",L"元件、外觀與展開方式",L"Widgets and motion"},Island),
    Topic(Page::Dock,0x8962D5,L"\uECAA",{L"图标、停靠位置与动效",L"圖示、停靠位置與動畫",L"Icons and position"},Dock),
    Topic(Page::DesktopWidgets,0x487AD3,L"\uE80A",{L"时钟、天气与桌面收纳",L"時鐘、天氣與桌面收納",L"Clocks and more"},DesktopWidgets),
    Topic(Page::Taskbar,0x377BC4,L"\uE7F8",{L"透明背景与自动隐藏",L"透明背景與自動隱藏",L"Opacity and hiding"},Taskbar),
    Topic(Page::DesktopIcons,0x22A37D,L"\uE7F4",{L"图标隐藏与双击恢复",L"圖示隱藏與按兩下還原",L"Hide and restore"},DesktopIcons),
    Topic(Page::Materials,0x488DC7,L"\uE790",{L"液态与磨砂玻璃",L"液態與磨砂玻璃",L"Glass and blur"},Materials),
    Topic(Page::MenuBar,0x5688A4,L"",{L"材质、快捷入口与显示范围",L"材質、快速入口與顯示範圍",L"Looks and shortcuts"},MenuBar),
    Topic(Page::General,0x7989A6,L"\uE713",{L"语言、开机启动与位置",L"語言、開機啟動與位置",L"Language and startup"},General),
    Topic(Page::MouseAppearance,0x7866D8,L"",{L"指针样式与猫咪搭子",L"游標樣式與貓咪夥伴",L"Cursors and cats"},MouseAppearance),
};
}
