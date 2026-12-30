#include "apps/settings-shell/wallpaper/wallpaper_page.h"
#include "apps/settings-shell/ui/choice_menu.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace lume::remake {
namespace {
namespace w = labels::wall;
using D2D1::ColorF;
using D2D1::Point2F;
using D2D1::RectF;
using Microsoft::WRL::ComPtr;
using Rect = D2D1_RECT_F;
constexpr float Top = 66.f;
constexpr std::size_t PageSize = 36;
constexpr unsigned Paper = 0xFFFFFF;
constexpr float CardRadius = 17.f;
constexpr float TopicGap = 11.f;
using Topic = WallpaperTopic;
constexpr std::array MineFilters{w::All, w::Saved, w::Downloaded, w::Local};

// These are navigation thumbnails, not synthetic catalog entries. The gallery
// can show them before the corresponding metadata page has arrived.
const WallpaperItem& TopicArtwork(Topic topic) {
    static const auto covers = [] {
        std::array<WallpaperItem,static_cast<int>(Topic::Count)> result;
        const auto add = [&](Topic key, const char* id, bool image = false) {
            auto& item = result[static_cast<int>(key)];
            item.id = id;
            item.thumbnail = "https://static.lumedesktop.com/lume/wallpapers/";
            item.thumbnail += image ? "static/thumbnails/" : "official/thumbnails/";
            item.thumbnail += item.id + ".jpg";
        };
        add(Topic::All,"gargantua-bgm");
        add(Topic::Nature,"alps-mountains-windy-snowing");
        add(Topic::City,"rainy-night");
        add(Topic::Anime,"eb-sunflower-girl");
        add(Topic::Games,"ender-miles-morales-snow-time-wuhd-4k");
        add(Topic::Space,"floating-in-space-by-visualdon");
        add(Topic::Cars,"static-car-26944",true);
        add(Topic::People,"static-dark-aesthetic-13165",true);
        add(Topic::Animals,"pexels-landscape-0618",true);
        add(Topic::Abstract,"static-dark-aesthetic-12203",true);
        return result;
    }();
    return covers[static_cast<int>(topic)];
}

bool Contains(Rect r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

bool Active(const WallpaperDisplay& screen) {
    return !screen.wallpaperId.empty() && screen.state != "stopped";
}

ComPtr<ID2D1LinearGradientBrush> Gradient(SettingsCanvas& c, D2D1_POINT_2F from, D2D1_POINT_2F to,
    D2D1_COLOR_F first, D2D1_COLOR_F last) {
    const D2D1_GRADIENT_STOP stops[]{{0.f, first}, {1.f, last}};
    ComPtr<ID2D1GradientStopCollection> colors;
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (SUCCEEDED(c.target->CreateGradientStopCollection(stops, 2, &colors)))
        c.target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(from, to), colors.Get(), &brush);
    return brush;
}

labels::Text Failure(std::string_view code) {
    if (code.empty() || code == "WALLPAPER_CANCELLED" || code == "cancelled") return labels::Empty;
    if (code == "WALLPAPER_AUTH_REQUIRED" || code == "AUTH_REQUIRED") return w::LikeSignIn;
    if (code == "WALLPAPER_LIKE_FAILED") return w::LikeFailed;
    if (code == "WALLPAPER_DOWNLOAD_QUOTA") return w::Quota;
    if (code == "WALLPAPER_VIP_QUOTA") return w::VipQuota;
    if (code == "WALLPAPER_DOWNLOAD_AUTHORIZATION") return w::Auth;
    if (code == "WALLPAPER_PLAYER_MISSING" || code == "MPV_EXECUTABLE_NOT_FOUND") return w::Player;
    if (code == "WALLPAPER_CONFLICT_WALLPAPER_ENGINE" || code == "MPV_DESKTOP_CONFLICT") return w::WallpaperConflict;
    if (code == "WALLPAPER_MEDIA_IN_USE" || code == "WALLPAPER_FILE_BUSY") return w::InUse;
    if (code == "WALLPAPER_DISPLAY_MISSING") return w::DisplayMissing;
    if (code == "WALLPAPER_FILE_MISSING" || code == "WALLPAPER_IMPORT_MISSING") return w::Missing;
    if (code.find("WALLPAPER_IMPORT_") == 0) return w::InvalidImport;
    if (code.find("SAVE") != std::string_view::npos) return w::SaveFailed;
    if (code == "WALLPAPER_BUSY") return w::Processing;
    return w::DownloadFailure(code, w::Failed);
}
} // namespace

struct WallpaperPage::Layout {
    PageBounds bounds;
    float left, right, width, gap, rowGap, card, height, bar, grid, clip;
    float panel, tileSize, tileLeft, panelEnd, tabWidth, tabLeft, filterLeft;
    int columns, slots;
    Layout(PageBounds b, const WallpaperPage& page) : bounds(b) {
        const bool narrow = b.right < 600.f;
        left = std::clamp(b.right * .021f, 13.f, 25.f);
        right = b.right - left;
        width = right - left;
        columns = narrow ? 2 : 3;
        gap = std::clamp(b.right * .019f, 12.f, 22.f);
        rowGap = std::clamp(b.right * .0175f, 12.f, 20.f);
        card = (width - (columns-1) * gap) / columns;
        height = card * 9.f / 16.f;
        bar = b.scroll;
        panel = Top;
        const bool en = page.language_ == "en";
        const float filterWidth = narrow ? (en ? 94.f : 68.f) : (en ? 110.f : 94.f);
        filterLeft = right - 41.f - filterWidth;
        tabWidth = narrow ? (en ? 81.f : 69.f) : (en ? 106.f : 91.f);
        tabLeft = std::clamp(b.right*.5f - tabWidth, left + 134.f, std::max(left+134.f,filterLeft-2*tabWidth-12.f));
        tileLeft = left + (narrow ? 10.f : 14.f);
        const float available = b.right - 2*tileLeft;
        const int capacity = std::clamp(static_cast<int>((available+TopicGap)/((en ? 79.f : 63.f)+TopicGap)), 1, 10);
        slots = std::clamp(static_cast<int>(page.tiles_.size()),1,capacity);
        tileSize = std::min(82.f,(available-(slots-1)*TopicGap)/slots);
        panelEnd = panel + 35.f + tileSize + 12.f;
        grid = page.mine_ ? panel + 5.f : panelEnd + rowGap;
        // The header and topics stay in window space. Only cards scroll.
        clip = bar + (page.mine_ ? panel : grid - 4.f);
    }
    Rect Card(int i) const {
        const float x = left + (i % columns) * (card + gap);
        const float y = grid + (i / columns) * (height + rowGap);
        return RectF(x, y, x + card, y + height);
    }
    float GridEnd(std::size_t count) const {
        return count ? Card(static_cast<int>(count)-1).bottom : grid;
    }
    int FirstCard() const {
        return std::max(0,static_cast<int>(std::floor((clip-grid+rowGap)/(height+rowGap))))*columns;
    }
};

Rect WallpaperPage::SearchRect(PageBounds b) const {
    const Layout l(b,*this);
    const float end = std::min(l.left + 262.f, l.tabLeft - 10.f);
    return RectF(l.left, 17.f, end, 50.f);
}

void WallpaperPage::GuideTab(bool mine) {
    picking_ = false;
    if (mine != mine_) Activate({mine ? Action::Mine : Action::Library, {}, {}});
}

void WallpaperPage::PickForPlaylist() {
    OpenCollection(true);
    picking_ = visible_ && mine_ && !detail_;
    controls_.clear();
}

void WallpaperPage::OpenCollection(bool downloads) {
    picking_ = false;
    if (!visible_ || detail_) return;
    if (mine_ != downloads) Activate({downloads ? Action::Mine : Action::Library, {}, {}});
    if (downloads) {
        mineFilter_ = MineFilter::Downloaded;
        query_[1].clear();
        ResetGrid();
    }
}

Rect WallpaperPage::GuideTarget(PageBounds b, GuideAnchor a) const {
    const Layout l(b,*this);
    if (a.group == 0) {
        if (a.row == 0) return RectF(l.left,l.panel,l.right,l.panelEnd);
        if (a.row == 1) return SearchRect(b);
        if (!grid_.empty()) {
            auto r = l.Card(0);
            r.bottom = std::min(r.bottom, b.height - 12.f);
            return r;
        }
        return RectF(l.left,l.grid,l.right,std::min(l.grid+80,b.height-12));
    }
    if (a.row == 0) return RectF(l.tabLeft+l.tabWidth,15,l.tabLeft+2*l.tabWidth,52);
    if (a.row == 1) return RectF(l.filterLeft,17,l.right-41,50);
    return RectF(l.right-33,17,l.right,50);
}

void WallpaperPage::SetQuery(std::wstring text) {
    if (text == Query()) return;
    FinishSlide();
    query_[mine_] = std::move(text);
    ResetGrid(/*searchChanged=*/true);
}

void WallpaperPage::FinishSlide() {
    outgoingGrid_.Reset();
    gridSlide_.Snap(0.f);
    gridOffset_ = 0.f;
}

void WallpaperPage::SlideTo(Topic topic) {
    if (topic == topic_) return;
    FinishSlide();
    if (!animate_ || expanding_ || gridTop_ <= 0.f) return;
    // Capture the last presented grid, including a partially completed slide.
    // A quick reversal therefore starts at exactly the current composition.
    outgoingGrid_ = capture_(gridTop_);
    if (!outgoingGrid_) return;
    gridSlide_.Snap(topic > topic_ ? 1.f : -1.f);
    gridSlide_.Retarget(0.f, MotionValue::Clock::now(), MotionValue::Duration(300));
}

void WallpaperPage::SnapAnimations() {
    FinishSlide();
    for (auto& entry : cardReveals_) entry.second.Snap(entry.second.Target());
    picker_.Snap();
    videoOpacity_.Snap(videoOpacity_.Target());
    tab_.Snap(mine_ ? 1.f : 0.f);
    topicSlide_.Snap(static_cast<float>(firstTopic_));
    topicHighlight_.Snap(topicHighlight_.Target());
}

bool WallpaperPage::HasAnimations(MotionValue::TimePoint now) const {
    return videoOpacity_.Active(now) || picker_.Moving(now) || tab_.Active(now) ||
        gridSlide_.Active(now) || topicSlide_.Active(now) || topicHighlight_.Active(now) ||
        std::any_of(cardReveals_.begin(),cardReveals_.end(),[now](const auto& entry) {
            return entry.second.Active(now);
        });
}

void WallpaperPage::Show(HWND owner, UINT imageReady, bool detail) {
    owner_ = owner;
    imageReady_ = imageReady;
    if (visible_ && detail_ == detail) return;
    FinishSlide();
    const bool switching = visible_ || parked_;
    // A restore can send WM_SIZE immediately after Show. Let the first
    // visible downloads start even if the resize timer is armed again.
    openingDownloads_ = !switching && !detail && mine_ && mineFilter_ == MineFilter::Downloaded;
    if (parked_) {
        parked_=warming_=false;
        visible_=true;
        scroll_=detail?0.f:savedScroll_;
    } else if (!visible_) {
        visible_ = true;
        loadingMoreImages_.reset();
        // Start locally. A quick visit to My Wallpapers never needs to
        // start the network request for the default Library tab.
        controller_.Open(true);
        if (topic_ != Topic::All) controller_.SelectTopic(static_cast<unsigned>(topic_));
    } else if (!detail && detail_) {
        scroll_ = savedScroll_;
        focusedId_ = restoreFocus_ ? previewId_ : std::string{};
        focus_ = restoreFocus_ ? Action::Preview : Action::None;
    }
    detail_ = detail;
    // The initial gallery needs only the small featured feed to draw its
    // first cards. Do not wait for the resize timer to begin that request.
    if (!mine_ && !detail_ && !Filtered()) controller_.EnsureFeatured();
    picker_.Reset();
    hoverAction_ = Action::None;
    info_ = false;
    if (!detail) {
        video_.reset();
        videoBitmap_.Reset();
        previewFallback_.reset();
        glass_={};
        icons_={};
    }
    if (detail) { focus_ = Action::None; focusedId_.clear(); }
    pointer_.reset();
    cardReveals_.clear();
    controls_.clear();
    Build();
    if (switching) {
        Settled();
        lastScroll_ = scroll_;
    } else ViewportChanged();
}

// While the settings window is open, keep a single gallery working set across
// sidebar visits. Never leave a preview player or a stats request running.
void WallpaperPage::Park() {
    if (!visible_) return;
    picking_ = playlistSaveFailed_ = false;
    if (!detail_) {
        RECT client{};
        GetClientRect(owner_,&client);
        const auto unit=96.f/GetDpiForWindow(owner_);
        warmBounds_={0,client.right*unit-origin_,client.bottom*unit,0};
        savedScroll_=scroll_;
    }
    visible_=false;
    parked_=true;
    detail_=false;
    controller_.SetVisibleLikes({});
    video_.reset();
    previewFallback_.reset();
    images_.BeginFrame(owner_,imageReady_,decltype(images_)::View::Preview);
    images_.EndFrame();
    ReleaseGraphics();
    focus_=Action::None;
    focusedId_.clear();
}

void WallpaperPage::Warm(HWND owner,UINT message,PageBounds bounds,std::string_view language) {
    if (visible_ || parked_ || !controller_.Open(true)) return;
    owner_=owner;
    imageReady_=message;
    language_=language;
    parked_=warming_=true;
    detail_=false;
    savedScroll_=0.f;
    warmBounds_=bounds;
    if (topic_ != Topic::All) controller_.SelectTopic(static_cast<unsigned>(topic_));
    if (!mine_) {
        controller_.EnsureFeatured();
        controller_.EnsureCatalog(false);
        controller_.EnsureCatalog(true);
    }
    Build();
    PrepareCards(Layout(warmBounds_,*this));
}

std::size_t WallpaperPage::CardBudget(const Layout& l) const {
    // Reserve the current viewport at physical resolution. The loader accounts
    // for retained tabs and preloads using their actual decoded pixel counts.
    const auto rows=static_cast<std::size_t>(std::ceil((l.bounds.height-l.panel)/(l.height+l.rowGap)))+1;
    const auto cards=rows*l.columns;
    const float dpi=GetDpiForWindow(owner_)/96.f;
    const auto pixels=[dpi](float w,float h) {
        return static_cast<std::size_t>(std::ceil(w*dpi))*static_cast<std::size_t>(std::ceil(h*dpi));
    };
    return cards*pixels(l.card,l.height)+11*pixels(82.f,82.f);
}

void WallpaperPage::PrepareCards(const Layout& l) {
    using View=decltype(images_)::View;
    images_.BeginFrame(owner_,imageReady_,mine_?View::Mine:View::Library);
    const auto& items=controller_.State().items;
    const float dpi=GetDpiForWindow(owner_)/96.f;
    const auto need=[&](std::size_t index,float w,float h) {
        if (index<items.size())
            images_.Get(items[index].thumbnail,int(std::round(w*dpi)),int(std::round(h*dpi)));
    };
    const int end=static_cast<int>(std::min(shown_,grid_.size()));
    for (int i=0;i<end && l.Card(i).top<l.bounds.height;++i) need(grid_[i],l.card,l.height);
    if (!mine_) for (int i=firstTopic_;i<firstTopic_+l.slots && i<int(tiles_.size());++i) {
        const auto& source=TileCover(tiles_[i]).thumbnail;
        const int size=int(std::round(l.tileSize*dpi));
        if (!source.empty()) images_.Get(source,size,size);
    }
    images_.EndFrame(CardBudget(l), !controller_.State().downloading.empty());
}

void WallpaperPage::Hide() {
    if (!visible_ && !parked_) return;
    picking_ = playlistSaveFailed_ = false;
    visible_=parked_=warming_=false;
    otherTab_ = {};
    video_.reset();
    ReleaseGraphics();
    std::vector<std::size_t>().swap(grid_);
    std::vector<WallpaperTopic>().swap(itemTopics_);
    tiles_.clear();
    controller_.Close();
}

void WallpaperPage::ReleaseGraphics() {
    picker_.Reset();
    if (moving_) KillTimer(owner_, SettleTimer);
    moving_ = false;
    controls_.clear();
    videoBitmap_.Reset();
    glass_ = {};
    icons_ = {};
    measuredTitle_.clear();
    measuredResolution_.clear();
    if (!parked_) images_.Clear();
    pointer_.reset();
    cardReveals_.clear();
    if (!visible_ || detail_) previewFallback_.reset();
    SnapAnimations();
}

void WallpaperPage::ViewportChanged(bool scrolling) {
    if (!visible_) return;
    returningToTab_=false;
    picker_.Reset();
    scrolling_ = scrolling;
    if (scrolling) down_ = scroll_ > lastScroll_;
    lastScroll_ = scroll_;
    if (!scrolling) {
        pointer_.reset();
        cardReveals_.clear();
    }
    // Scrolling can use the prepared rows immediately. Wait for resize,
    // search and filter changes to settle before reading new sources.
    moving_ = SetTimer(owner_, SettleTimer, 165, nullptr) != 0;
}

void WallpaperPage::Wheel(float delta, float maximum) {
    if (picker_.Open()) { picker_.Close(animate_); return; }
    if (!visible_ || detail_ || !delta) return;
    // Never hold the viewport behind a slow cover. Retain overlapping cards
    // and let the thumbnail workers fill only the newly exposed area.
    const auto next = std::clamp(scroll_+delta,0.f,maximum);
    if (next == scroll_) return;
    scroll_ = next;
    ViewportChanged(true);
}

void WallpaperPage::Settled() {
    openingDownloads_ = false;
    if (!moving_) return;
    KillTimer(owner_, SettleTimer);
    moving_ = false;
    scrolling_ = false;
    if (visible_) InvalidateRect(owner_, nullptr, FALSE);
}

void WallpaperPage::DataChanged() {
    if (!visible_ && !warming_) return;
    if (picker_.Open() && !Find(picker_.Item())) picker_.Reset();
    const auto& state = controller_.State();
    if (version_ != state.itemsVersion || catalogFailed_ != !state.catalogError.empty()) {
        if (version_ != state.itemsVersion) loadingMoreImages_.reset();
        Build();
        if (warming_) PrepareCards(Layout(warmBounds_,*this));
    }
}

const WallpaperItem* WallpaperPage::Find(const std::string& id) const {
    const auto& items = controller_.State().items;
    const auto it = std::find_if(items.begin(), items.end(), [&](const auto& item) { return item.id == id; });
    return it == items.end() ? nullptr : &*it;
}

void WallpaperPage::ResetGrid(bool searchChanged) {
    controller_.DismissDownloadError();
    openingDownloads_ = !searchChanged && mine_ && mineFilter_ == MineFilter::Downloaded;
    scroll_ = 0;
    down_ = true;
    shown_ = PageSize;
    topicPagesLeft_ = 24;
    loadingMoreImages_.reset();
    ViewportChanged();
    focus_ = Action::None;
    focusedId_.clear();
    Build();
}

void WallpaperPage::Build() {
    const auto& state = controller_.State();
    const auto& items = state.items;
    catalogFailed_ = !state.catalogError.empty();
    shown_ = std::max(shown_, PageSize);
    grid_.clear();
    tiles_.clear();
    if ((!visible_ && !warming_) || detail_) return;
    if (version_ != state.itemsVersion || itemTopics_.size() != items.size()) {
        itemTopics_.clear();
        itemTopics_.reserve(items.size());
        for (const auto& item : items) itemTopics_.push_back(TopicOf(item));
    }
    version_ = state.itemsVersion;
    std::vector<std::size_t> streams[2];
    std::array<std::size_t,static_cast<int>(Topic::Count)> samples;
    samples.fill(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        const auto topic = itemTopics_[i];
        if (mine_) {
            // The session checks the managed file for both downloads and imports.
            if (mineFilter_ == MineFilter::Downloaded) {
                if (!item.downloaded) continue;
            } else if (mineFilter_ == MineFilter::Local) {
                if (item.official || !item.inLibrary) continue;
            } else {
                const bool liked = item.official ? controller_.ConfirmedLike(item.id) : item.favorite;
                if (!liked && (mineFilter_ == MineFilter::Saved || (!item.inLibrary && !item.favorite))) continue;
            }
        } else {
            if (!item.featuredRank&&(!item.inCatalog || (item.video ? !state.hasVideos : !state.hasImages))) continue;
            if (item.topicOnly && topic_ == Topic::All&&!item.featuredRank) continue;
            // Prefer the catalog's actual URL (including local cached covers).
            if (!item.thumbnail.empty()) {
                if (item.id == TopicArtwork(topic).id) samples[static_cast<int>(topic)] = i;
                if (item.id == TopicArtwork(Topic::All).id) samples[0] = i;
            }
            if (topic_ != Topic::All && topic != topic_) continue;
            if(topic_==Topic::All&&Query().empty()&&!item.featuredRank)continue;
        }
        if (!Query().empty() && !WallpaperMatches(item,topic,Query())) continue;
        if (mine_) grid_.push_back(i);
        else streams[!item.video].push_back(i);
    }
    if (mine_) {
        if (mineFilter_ == MineFilter::Downloaded) {
            // Imports are appended to the library. Show the newest first even
            // when the loaded online catalog would put them past the first page.
            const auto official = std::stable_partition(grid_.begin(), grid_.end(),
                [&](std::size_t i) { return !items[i].official; });
            std::reverse(grid_.begin(), official);
        }
        return;
    }
    if(topic_==Topic::All&&Query().empty()) {
        for(const auto& stream:streams)grid_.insert(grid_.end(),stream.begin(),stream.end());
        std::stable_sort(grid_.begin(),grid_.end(),[&](auto a,auto b){return items[a].featuredRank<items[b].featuredRank;});
        for(std::size_t i=0;i<samples.size();++i)tiles_.push_back({static_cast<Topic>(i),samples[i]});
        return;
    }
    // The two independent manifests are paged at different offsets. Keep a
    // deterministic prefix across page boundaries, never insert new records
    // above a row the user has already seen. The first row can paint while
    // the second manifest is in flight. Filtered views use all local hits.
    std::size_t pos[2]{};
    const bool more[] = {state.moreVideos, state.moreImages};
    nextImages_ = state.moreImages && (!state.moreVideos || streams[1].size()*2 < streams[0].size());
    // The first portrait collection starts well inside the static catalog.
    if (topic_ == Topic::People && state.moreImages) nextImages_ = true;
    while (pos[0]<streams[0].size() || pos[1]<streams[1].size()) {
        const auto n = grid_.size();
        const auto cell = (n+6)%9;
        bool image = n>=3 && (cell==0 || cell==4 || cell==8);
        if (pos[image] == streams[image].size()) {
            // The first manifest can publish ready before the second starts.
            // Don't send requests for cards that would immediately move.
            const bool awaiting = !(image ? state.hasImages : state.hasVideos);
            if (!Filtered() && (more[image] || awaiting) && !catalogFailed_) {
                nextImages_ = image;
                break;
            }
            image = !image;
        }
        grid_.push_back(streams[image][pos[image]++]);
    }
    // Keep the category order and selection stable while catalog pages arrive.
    for (std::size_t i = 0; i < samples.size(); ++i)
        tiles_.push_back({static_cast<Topic>(i),samples[i]});
}

const WallpaperItem& WallpaperPage::TileCover(const Tile& tile) const {
    const auto& items = controller_.State().items;
    if (tile.sample < items.size()) return items[tile.sample];
    return TopicArtwork(tile.topic);
}

void WallpaperPage::ExtendGrid(PageBounds b) {
    if (moving_ && !scrolling_) return;
    if (!mine_) {
        if (detail_) controller_.EnsureCatalog(previewImage_);
        else {
            controller_.EnsureFeatured();
            controller_.EnsureCatalog(false);
            controller_.EnsureCatalog(true);
        }
    }
    if (detail_) return;
    const auto& state = controller_.State();
    const Layout l(b, *this);
    // Keep metadata ahead of the viewport. Covers have a separate, shorter lead.
    const float ahead = b.scroll + 3*b.height;
    while (shown_ < grid_.size() && l.Card(static_cast<int>(shown_)).top <= ahead)
        shown_ += PageSize;
    if (!CanLoadMore() || state.loading || loadingMoreImages_.has_value() ||
        (!state.hasImages && state.catalogError.empty())) return;
    if (!Query().empty() || catalogFailed_) return;
    if (!grid_.empty() && l.Card(static_cast<int>(grid_.size()) - 1).top > ahead) {
        topicPagesLeft_ = 24;
        return;
    }
    // A different manifest can still be browsed without the bundled index.
    // Bound sparse lookups until the user asks for another batch.
    if (topic_ == Topic::All) RequestMore();
    else if (topicPagesLeft_ && RequestMore()) --topicPagesLeft_;
}

bool WallpaperPage::CanLoadMore() const {
    if (mine_ || detail_) return false;
    if(topic_==Topic::All&&Query().empty())return false;
    const auto& state = controller_.State();
    if (state.selectedTopic != static_cast<unsigned>(topic_) || state.indexedTopic) return false;
    return state.moreVideos || state.moreImages;
}

bool WallpaperPage::RequestMore() {
    const bool images = nextImages_;
    if (!controller_.LoadMore(images)) return false;
    loadingMoreImages_ = images;
    return true;
}

labels::Text WallpaperPage::Error() const {
    if (playlistSaveFailed_) return w::PlaylistSaveFailed;
    const auto& state = controller_.State();
    if(!mine_&&!detail_&&topic_==Topic::All&&!state.featuredError.empty())
        return state.hasFeatured?w::Offline:w::CatalogFailed;
    if (!state.error.empty()) return Failure(state.error);
    for (const auto& screen : state.displays)
        if (!screen.error.empty()) return Failure(screen.error);
    if (!mine_ && !detail_ && !state.catalogError.empty())
        return state.catalogError == "WALLPAPER_CATALOG_OFFLINE" ? w::Offline : w::CatalogFailed;
    return labels::Empty;
}

float WallpaperPage::Bottom(PageBounds b) const {
    if (detail_ || grid_.empty()) return 0.f;
    const auto bottom = Layout(b, *this).GridEnd(std::min(shown_, grid_.size()));
    return bottom + (Filtered() && CanLoadMore() && shown_ >= grid_.size() ? 54.f : 0.f);
}

void WallpaperPage::Button(SettingsCanvas& c, Action action, Rect r, labels::Text label,
    const std::string& id, bool primary, bool overlay) {
    const Palette p;
    const auto fill = overlay ? ColorF(primary ? 0x307BE6 : 0x344B68, .92f) :
        primary ? p.selected : ColorF(0xEFF1F4);
    c.FillRoundRect(r.left, r.top, r.right, r.bottom, 7.f, fill);
    c.Text(Tr(label), overlay ? c.noteCentered.Get() : c.button.Get(),
        r.left + 1, r.top, r.right - 1, r.bottom, overlay || primary ? p.white : p.text);
    controls_.push_back({action, r, id});
}

void WallpaperPage::PaintHeader(SettingsCanvas& c, const Layout& l) {
    const float y = l.bar, width = l.bounds.right;
    const Palette p;
    if (!detail_) {
        const auto field = SearchRect(l.bounds);
        const auto surface = [&](Rect r, float radius, bool focused = false) {
            c.FillRoundRect(r.left,r.top,r.right,r.bottom,radius,p.white);
            c.DrawRoundRect(r.left,r.top,r.right,r.bottom,radius,
                focused ? p.selected : ColorF(0x6C8B8A,.17f), focused ? 1.6f : 1.f);
        };
        surface(RectF(field.left,y+field.top,field.right,y+field.bottom),10,searchFocused_);
        c.Text(L"\uE721",c.accountGlyph.Get(),field.left+4,y+field.top,field.left+29,y+field.bottom,p.secondary);
        if (picking_) {
            const auto done = RectF(l.right - 76.f,y+17,l.right,y+50);
            if (done.left - field.right > 220.f)
                c.Text(Tr(w::SelectForPlaylist),c.centered.Get(),field.right+8,y+16,done.left-48,y+51,p.text);
            const auto tool = RectF(done.left-41,y+17,done.left-8,y+50);
            surface(tool,16.5f);
            c.Text(L"\uE710",c.accountGlyph.Get(),tool.left,tool.top,tool.right,tool.bottom,p.text);
            controls_.push_back({Action::Import,tool,{}});
            c.FillRoundRect(done.left,done.top,done.right,done.bottom,16.5f,p.selected);
            c.Text(Tr(w::PlaylistDone),c.centered.Get(),done.left,done.top,done.right,done.bottom,p.white);
            controls_.push_back({Action::Back,done,{}});
        } else {
            const float left = l.tabLeft, tab = l.tabWidth;
            const auto now = MotionValue::Clock::now();
            tab_.Retarget(mine_ ? 1.f : 0.f,now,MotionValue::Duration(animate_ ? 210 : 0));
            const float x = left + tab_.Value(now)*tab;
            c.FillRoundRect(left,y+15,left+2*tab,y+52,18.5f,ColorF(0xDBE9EC,.84f));
            c.FillRoundRect(x+3,y+18,x+tab-3,y+49,15.5f,p.white);
            const auto mineLabel = tab < 90.f ? w::MineShort : w::Mine;
            for (int i=0; i<2; ++i) {
                const auto r = RectF(left+i*tab,y+15,left+(i+1)*tab,y+52);
                c.Text(Tr(i ? mineLabel : w::Library),c.centered.Get(),r.left+2,r.top,r.right-2,r.bottom,
                    mine_ == (i!=0) ? ColorF(0x135CC2) : p.text);
                controls_.push_back({i ? Action::Mine : Action::Library,r,{}});
            }
            if (mine_) {
                const auto filter = RectF(l.filterLeft,y+17,l.right-41,y+50);
                surface(filter,16.5f);
                c.Text(Tr(MineFilters[static_cast<int>(mineFilter_)]),c.centered.Get(),filter.left+3,y+17,filter.right-17,y+50,p.text);
                c.Text(L"\uE70D",c.accountGlyph.Get(),filter.right-22,y+17,filter.right-4,y+50,p.text);
                controls_.push_back({Action::Filter,filter,{}});
                const auto tool = RectF(l.right-33,y+17,l.right,y+50);
                surface(tool,16.5f);
                c.Text(L"\uE710",c.accountGlyph.Get(),tool.left,tool.top,tool.right,tool.bottom,p.text);
                controls_.push_back({Action::Import,tool,{}});
            }
        }
    }
    const auto error = Error();
    if (*error.simplified) {
        const float center=width*.5f, top=detail_ ? y+Top : l.clip;
        c.FillRoundRect(center-182,top,center+182,top+29,14,ColorF(0xFFF2F1,.98f));
        c.Text(Tr(error),c.noteCentered.Get(),center-175,top,center+175,top+29,ColorF(0xA02A23));
    }
}

void WallpaperPage::PaintTopics(SettingsCanvas& c, const Layout& l) {
    if (tiles_.empty()) return;
    const float y = l.bar + l.panel, end = l.bar + l.panelEnd;
    const auto panel = D2D1::RoundedRect(RectF(l.left,y,l.right,end),17,17);
    auto mist = Gradient(c,Point2F(l.left,y),Point2F(l.right,end),ColorF(0xF4FCF3),ColorF(0xEBF7FD));
    if (mist) c.target->FillRoundedRectangle(panel,mist.Get());
    c.DrawRoundRect(l.left,y,l.right,end,17,ColorF(Paper,.96f),2.f);
    const float x = l.tileLeft;
    auto leaf = Gradient(c,Point2F(x,y),Point2F(x+92,y+22),ColorF(0xD8EDBD,.67f),ColorF(0xD8EDBD,0));
    if (leaf) c.target->FillRoundedRectangle(D2D1::RoundedRect(RectF(x-6,y+7,x+92,y+29),10,10),leaf.Get());
    c.Text(Tr(w::Categories),c.title.Get(),x,y+2,x+130,y+33,ColorF(0x20302E));
    const int count = static_cast<int>(tiles_.size()), last = count-l.slots;
    firstTopic_ = std::clamp(firstTopic_,0,last);
    if (last > 0) for (int i=0;i<2;++i) {
        const auto r = RectF(l.right-69+i*30,y+1,l.right-39+i*30,y+32);
        const bool enabled = i ? firstTopic_ < last : firstTopic_ > 0;
        c.Text(i ? L"\uE76C" : L"\uE76B",c.accountGlyph.Get(),r.left,r.top,r.right,r.bottom,
            ColorF(0x334647,enabled ? .95f : .34f));
        if (enabled) controls_.push_back({i ? Action::Next : Action::Previous,r,{}});
    }
    const auto now = MotionValue::Clock::now();
    const auto duration = MotionValue::Duration(animate_ ? 210 : 0);
    topicSlide_.Retarget(static_cast<float>(firstTopic_),now,duration);
    const float stride = l.tileSize+TopicGap, left = x-topicSlide_.Value(now)*stride;
    const float top = y+35, bottom = top+l.tileSize;
    const float edge = x+l.slots*stride-TopicGap;
    c.target->PushAxisAlignedClip(RectF(x-4,y,edge+4,end),D2D1_ANTIALIAS_MODE_ALIASED);
    auto shade = Gradient(c,Point2F(x,bottom-40),Point2F(x,bottom),ColorF(0x091624,0.f),ColorF(0x071423,.84f));
    for (int i=0;i<count;++i) {
        const auto& tile = tiles_[i];
        if (tile.topic == topic_) topicHighlight_.Retarget(static_cast<float>(i),now,duration);
        const float a = left+i*stride, b = a+l.tileSize;
        if (b <= x || a >= edge) continue;
        const auto r = RectF(a,top,b,bottom);
        PaintImage(c,TileCover(tile),r,false,8.f);
        if (shade) c.target->FillRoundedRectangle(D2D1::RoundedRect(r,8,8),shade.Get());
        c.Text(Tr(TopicLabel(tile.topic)),c.wallpaperLabel.Get(),a+2,bottom-26,b-2,bottom-1,ColorF(Paper));
        if (a >= x-.5f && b <= edge+.5f)
            controls_.push_back({Action::Topic,r,std::to_string(static_cast<int>(tile.topic))});
    }
    const float frame = left+topicHighlight_.Value(now)*stride;
    c.DrawRoundRect(frame-1,top-1,frame+l.tileSize+1,bottom+1,9,ColorF(0x3288FF),3.f);
    c.target->PopAxisAlignedClip();
}

WallpaperPage::Image WallpaperPage::PaintImage(SettingsCanvas& c, const WallpaperItem& item, Rect r, bool preview, float radius) {
    const float width = r.right - r.left, height = r.bottom - r.top;
    const float scale = GetDpiForWindow(owner_) / 96.f;
    const int px = static_cast<int>(std::round(width * scale));
    const int py = static_cast<int>(std::round(height * scale));
    const std::string* source = preview && !item.heroThumbnail.empty() ? &item.heroThumbnail : &item.thumbnail;
    // Register all visible jobs together. The loader bounds concurrency and
    // prioritizes them over speculatively queued rows.
    const bool start = (!moving_ || scrolling_ || openingDownloads_) &&
        (!expanding_ || (!detail_ && warmBounds_.right>0));
    // Keep one poster until the player supplies its first frame. A separate
    // hero between the card and the video may depict a different moment.
    const bool waitingForVideo = preview && previewFallback_ && video_ && !previewFailed_ && !video_->Failed();
    Image image;
    if (preview && !item.video && item.downloaded && !item.missing && item.openOriginal) {
        image = images_.GetOriginal(item.originalKey, px, py, item.openOriginal, start);
        if (!image && !images_.Failed(item.originalKey, px, py, true)) {
            // A download can complete while the poster is already on screen.
            // Keep that frame until the local decode arrives, without another
            // network request or competing with it for the preview budget.
            if (!previewFallback_) previewFallback_ = images_.Peek(item.originalKey,true);
            if (!previewFallback_) previewFallback_ = images_.Peek(*source,true);
            if (!previewFallback_) previewFallback_ = images_.Peek(item.thumbnail,true);
            source = &item.originalKey;
        }
    }
    if (!image && source != &item.originalKey)
        image = waitingForVideo ? previewFallback_ : images_.Get(*source, px, py, preview, start);
    if (!image && source != &item.thumbnail && images_.Failed(*source, px, py, preview)) {
        source = &item.thumbnail;
        image = images_.Get(*source, px, py, preview, start);
    }
    if (!waitingForVideo && preview && previewFallback_) {
        if (image) previewFallback_.reset();
        else image = previewFallback_;
    }
    const auto rounded = D2D1::RoundedRect(r, radius, radius);
    c.SetBrush(ColorF(preview ? 0x121923 : 0xE6EBF0));
    c.target->FillRoundedRectangle(rounded, c.brush.Get());
    if (!image) {
        if (images_.Failed(*source, px, py, preview)) {
            c.Text(Tr(w::NoCover), c.noteCentered.Get(), r.left, r.top, r.right, r.bottom-(preview ? 44.f : 0.f),
                ColorF(0x566667));
            if (preview) {
                const auto x = (r.left+r.right)*.5f, y = (r.top+r.bottom)*.5f;
                Button(c,Action::RetryCover,RectF(x-74,y,x+74,y+33),w::RetryCover,item.id,true);
            }
        }
        return {};
    }
    ComPtr<ID2D1Bitmap> bitmap;
    const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (FAILED(c.target->CreateBitmap(D2D1::SizeU(image->width, image->height), image->pixels.data(),
        image->width * 4, props, &bitmap))) return {};
    // Use the original aspect ratio for the first and final frame. The two
    // decode sizes can round to slightly different ratios on high-DPI screens.
    const auto sw = image->sourceWidth ? image->sourceWidth : image->width;
    const auto sh = image->sourceHeight ? image->sourceHeight : image->height;
    const float factor = std::max(width / sw, height / sh);
    const float x = r.left + (width - sw * factor) * .5f;
    const float y = r.top + (height - sh * factor) * .5f;
    ComPtr<ID2D1BitmapBrush> cover;
    if (FAILED(c.target->CreateBitmapBrush(bitmap.Get(), &cover))) return {};
    cover->SetTransform(D2D1::Matrix3x2F::Scale(sw*factor/image->width, sh*factor/image->height) *
        D2D1::Matrix3x2F::Translation(x, y));
    c.target->FillRoundedRectangle(rounded, cover.Get());
    return image;
}

void WallpaperPage::PaintGrid(SettingsCanvas& c, const Layout& l, bool focused) {
    const auto& state = controller_.State();
    const auto bottom = l.bounds.height+l.bar;
    const Palette p;
    const int end = static_cast<int>(std::min(shown_,grid_.size()));
    const float middle = l.bounds.right*.5f;
    float moreY = l.GridEnd(end)+14.f;
    if (!end) {
        const float top = std::max(l.clip,l.grid);
        const float y = top + (bottom-top)*.41f;
        const bool emptyMine = mine_ && mineFilter_ == MineFilter::All && Query().empty();
        const bool emptyDownloads = mine_ && mineFilter_ == MineFilter::Downloaded && Query().empty();
        const bool featured=!mine_&&topic_==Topic::All&&Query().empty();
        const bool loading = featured?state.featuredLoading:!mine_ && (state.loading ||
            (state.selectedTopic != static_cast<unsigned>(topic_) && state.error.empty() && !catalogFailed_) ||
            (state.status == "idle" && !state.hasVideos && !state.hasImages && state.error.empty()));
        const auto hint = loading ? w::Loading : state.busy ? w::Processing : emptyMine ? w::EmptyMine :
            emptyDownloads ? w::EmptyDownloads :
            (featured?!state.featuredError.empty():!mine_&&!state.catalogError.empty()) ? w::CatalogFailed : w::NoMatches;
        c.Text(Tr(hint),c.centered.Get(),l.left,y-22,l.right,y+6,p.text);
        if ((emptyMine || emptyDownloads) && !state.busy)
            c.Text(Tr(emptyDownloads ? w::EmptyDownloadsHint : w::EmptyHint),c.noteCentered.Get(),l.left,y+4,l.right,y+36,p.secondary);
        moreY = y+14.f;
    }
    const int first = std::min(end,l.FirstCard());
    int past = first;
    // The cursor can stay still while the row beneath it changes.
    const std::string* revealed = nullptr;
    for (;past<end;++past) {
        const auto r = l.Card(past);
        if (r.top >= bottom) break;
        const auto index = grid_[past];
        if (index >= state.items.size() || index >= itemTopics_.size()) continue;
        const auto& id = state.items[index].id;
        if (pointer_ ? Contains(r,pointer_->x-gridOffset_,pointer_->y+l.bar) :
            focused && (focus_ == Action::Preview || focus_ == Action::Heart ||
                focus_ == Action::Playlist) && focusedId_ == id)
            revealed = &id;
    }
    // Only the current card and cards still fading out own animation state.
    const auto now = MotionValue::Clock::now();
    if (revealed) cardReveals_.try_emplace(*revealed,0.f);
    for (auto it=cardReveals_.begin();it!=cardReveals_.end();) {
        const bool show = revealed && *revealed == it->first;
        it->second.Retarget(show ? 1.f : 0.f, now, MotionValue::Duration(animate_ ? (show ? 200 : 145) : 0));
        if (!show && !it->second.Active(now)) it=cardReveals_.erase(it);
        else ++it;
    }
    for (int i=first;i<past;++i) {
        const auto index = grid_[i];
        if (index >= state.items.size() || index >= itemTopics_.size()) continue;
        const auto& item = state.items[index];
        const auto reveal = cardReveals_.find(item.id);
        PaintCard(c,item,l.Card(i),reveal==cardReveals_.end() ? 0.f : reveal->second.Value(now));
    }
    if (past > first && (!expanding_ || warmBounds_.right > 0)) openingDownloads_ = false;
    if (revealed) {
        // The only count shown in the grid is the hovered or focused one.
        // Let an outstanding read finish, then fetch this card first.
        const auto it = std::find(visibleLikes_.begin(),visibleLikes_.end(),*revealed);
        if (it != visibleLikes_.end()) std::rotate(visibleLikes_.begin(),it,it+1);
    }
    if (Filtered() && CanLoadMore() && shown_ >= grid_.size() && moreY < bottom && moreY+34 > l.clip && !state.loading) {
        Button(c,Action::More,RectF(middle-94,moreY,middle+94,moreY+34),Query().empty() ? w::More : w::MoreMatches);
    }
    // A warm tab has all its on-screen cards. Wait for actual scrolling
    // before filling its look-ahead again, so toggling tabs needs no I/O.
    if (!returningToTab_ && state.downloading.empty()) Preload(l,first,past,end);
}

void WallpaperPage::Preload(const Layout& l, int first, int past, int end) {
    if (past <= first) return;
    if (!first) down_ = true;
    else if (past == end && !CanLoadMore()) down_ = false;
    const auto& items = controller_.State().items;
    const float scale = GetDpiForWindow(owner_)/96.f;
    const int width = static_cast<int>(std::round(l.card*scale));
    const int height = static_cast<int>(std::round(l.height*scale));
    // Keep the nearest row behind the viewport. Only fill spare worker
    // slots in the direction of travel, after the visible cards and tiles.
    for (int i=0;i<l.columns;++i) {
        const int j = down_ ? first-1-i : past+i;
        if (j>=0 && j<end && grid_[j]<items.size())
            images_.Preload(items[grid_[j]].thumbnail,width,height,false);
    }
    for (int i=0;i<2*l.columns;++i) {
        const int j = down_ ? past+i : first-1-i;
        if (j<0 || j>=end || grid_[j]>=items.size()) break;
        const auto& thumb = items[grid_[j]].thumbnail;
        const bool start = !expanding_ && (!moving_ || scrolling_);
        images_.Preload(thumb,width,height,start);
    }
}

namespace {
std::wstring LikeCount(std::uint64_t count) {
    if (count < 1000) return std::to_wstring(count);
    const auto divisor = count >= 999950000 ? 1000000000ull : count >= 999950 ? 1000000ull : 1000ull;
    const auto tenths = (count + divisor/20)/(divisor/10);
    auto text = std::to_wstring(tenths/10);
    if (tenths%10) text += L"." + std::to_wstring(tenths%10);
    return text + (divisor == 1000 ? L"k" : divisor == 1000000 ? L"M" : L"B");
}
}

void WallpaperPage::PaintCard(SettingsCanvas& c, const WallpaperItem& item, Rect r, float opacity) {
    PaintImage(c,item,r,false,CardRadius);
    controls_.push_back({Action::Preview,r,item.id});
    const bool available = item.downloaded && !item.missing;
    if (picking_) {
        const bool checked = playlist_.Contains(item.id);
        const float x = r.right-18.f, y = r.top+18.f;
        if (checked)
            c.DrawRoundRect(r.left+1.5f,r.top+1.5f,r.right-1.5f,r.bottom-1.5f,CardRadius-1.5f,Palette{}.selected,3.f);
        c.FillEllipse(x,y,10,10,checked ? Palette{}.selected : ColorF(0x14151B,.40f));
        c.SetBrush(Palette{}.white);
        if (checked) {
            c.target->DrawLine({x-4.6f,y},{x-1.4f,y+3.3f},c.brush.Get(),1.7f);
            c.target->DrawLine({x-1.4f,y+3.3f},{x+4.5f,y-3.4f},c.brush.Get(),1.7f);
        } else c.target->DrawEllipse(D2D1::Ellipse({x,y},9.5f,9.5f),c.brush.Get(),1.3f);
        return;
    }
    if (item.official) visibleLikes_.push_back(item.id);
    // Keep hit testing stable, even for a click before the first animation frame.
    controls_.push_back({Action::Heart,RectF(r.right-38,r.top,r.right,r.top+42),item.id});
    if (opacity <= 0.f) return;

    const auto shape = D2D1::RoundedRect(r,CardRadius,CardRadius);
    const auto bottom = Gradient(c,Point2F(r.left,std::max(r.top,r.bottom-76.f)),Point2F(r.left,r.bottom),
        ColorF(0x050911,0.f),ColorF(0x050911,.81f*opacity));
    const auto corner = Gradient(c,Point2F(r.right,r.top),Point2F(r.right-48,r.top+48),
        ColorF(0x050911,.58f*opacity),ColorF(0x050911,0.f));
    if (bottom) c.target->FillRoundedRectangle(shape,bottom.Get());
    if (corner) c.target->FillRoundedRectangle(shape,corner.Get());

    const float offset = 1.f-opacity;
    const float left = r.left+13.f, right = r.right-13.f, base = r.bottom-10.f+6.f*offset;
    float titleRight = right;
    if (mine_ && available) {
        const auto label = playlist_.Contains(item.id) ? w::RemoveFromPlaylist : w::AddToPlaylist;
        const float width = c.TextWidth(Tr(label), c.noteCentered.Get()) + 20.f;
        const auto action = RectF(right-width,r.bottom-34.f,right,r.bottom-9.f);
        c.FillRoundRect(action.left,action.top,action.right,action.bottom,12.5f,ColorF(0x101720,.76f*opacity));
        c.Text(Tr(label),c.noteCentered.Get(),action.left,action.top,action.right,action.bottom,ColorF(Paper,opacity));
        controls_.push_back({Action::Playlist,action,item.id});
        titleRight = action.left-6.f;
    }
    if (titleRight>left+12.f)
        c.Text(item.title.c_str(),c.semibold.Get(),left,base-19,titleRight,base+1,ColorF(Paper,opacity));

    const auto likes = item.official ? controller_.Likes(item.id) : WallpaperLikes{};
    const bool liked = item.official ? likes.liked : item.favorite;
    const float x = r.right-19.f, y = r.top+18.f-4.f*offset;
    const auto tint = ColorF(liked ? 0xFF657A : Paper,opacity*(likes.busy ? .82f : .96f));
    PreviewIcon(c,preview::Icon::Heart,x,y,14.f,tint,!liked);
    if (likes.count) {
        const auto count = LikeCount(*likes.count);
        c.Text(count.c_str(),c.previewAction.Get(),x-19,y+9,x+19,y+23,ColorF(Paper,.94f*opacity));
    }
}

void WallpaperPage::StartVideo(const WallpaperItem& item, const Layout& l) {
    if (video_ || previewFailed_ || !item.video || item.missing || moving_ || expanding_) return;
    videoOpacity_.Snap(0.f);
    using Player = platform::windows::MomentsPlayer;
    const auto scale = std::min({GetDpiForWindow(owner_)/96.f, 1440.f/l.bounds.right, 900.f/l.bounds.height});
    const auto width = static_cast<unsigned>(std::ceil(l.bounds.right*scale));
    const auto height = static_cast<unsigned>(std::ceil(l.bounds.height*scale));
    video_ = std::make_shared<Player>([owner=owner_,message=imageReady_] { PostMessageW(owner,message,0,0); });
    if (!controller_.PreviewVideo(item.id,[player=std::weak_ptr<Player>(video_),width,height]
            (std::wstring path,shell::WallpaperSession::PreviewStream stream) {
        if (auto target=player.lock()) target->Preview(std::move(path),width,height,std::move(stream));
    })) previewFailed_=true;
}

void WallpaperPage::PreviewIcon(SettingsCanvas& c, preview::Icon icon, float x, float y, float size,
    D2D1_COLOR_F color, bool outline) {
    using preview::Icon;
    auto& path = icons_[static_cast<size_t>(icon)];
    if (!path) {
        ComPtr<ID2D1Factory> factory;
        c.target->GetFactory(&factory);
        path = preview::Shape(factory.Get(),icon);
        if (!path) return;
    }
    const float half = icon==Icon::Download || icon==Icon::Size || icon==Icon::Trash ? 224.f : 256.f;
    const float scale = size/512.f;
    D2D1_MATRIX_3X2_F before;
    c.target->GetTransform(&before);
    c.target->SetTransform(D2D1::Matrix3x2F::Scale(scale,scale) *
        D2D1::Matrix3x2F::Translation(x-half*scale,y-size*.5f) * before);
    c.SetBrush(color);
    if (outline) c.target->DrawGeometry(path.Get(),c.brush.Get(),42.f);
    else c.target->FillGeometry(path.Get(),c.brush.Get());
    c.target->SetTransform(before);
}

void WallpaperPage::PaintDetail(SettingsCanvas& c, const Layout& l) {
    const auto* item = Find(previewId_);
    const float width=l.bounds.right, height=l.bounds.height;
    const auto bounds=RectF(0,0,width,height);
    const auto white=ColorF(Paper);
    Image poster;
    std::shared_ptr<const platform::windows::WidgetBitmap> frame;
    c.FillRect(0,0,width,height,ColorF(0x111721));
    if (item) {
        StartVideo(*item,l);
        if (video_) frame=video_->Frame();
        if (frame) {
            const auto size=D2D1::SizeU(frame->width,frame->height);
            const auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE));
            if (!videoBitmap_) c.target->CreateBitmap(size,nullptr,0,props,&videoBitmap_);
            if (videoBitmap_ && SUCCEEDED(videoBitmap_->CopyFromMemory(nullptr,frame->pixels.data(),size.width*4))) {
                const float scale=std::max(width/size.width,height/size.height);
                const float dx=(width-size.width*scale)*.5f, dy=(height-size.height*scale)*.5f;
                const auto now=MotionValue::Clock::now();
                videoOpacity_.Retarget(1.f,now,MotionValue::Duration(animate_ && previewFallback_ ? 130 : 0));
                const float opacity=videoOpacity_.Value(now);
                if (opacity<1.f) poster=PaintImage(c,*item,bounds,true,0.f);
                else previewFallback_.reset();
                c.target->DrawBitmap(videoBitmap_.Get(),RectF(dx,dy,width-dx,height-dy),opacity);
            }
        } else poster=PaintImage(c,*item,bounds,true,0.f);
        if (item->official) visibleLikes_.push_back(item->id);
    } else {
        c.Text(Tr(moving_||controller_.State().loading?w::Loading:w::Unavailable),c.centered.Get(),
            20,height*.4f,width-20,height*.6f,white);
    }
    auto shade=Gradient(c,Point2F(0,height*.48f),Point2F(0,height),ColorF(0x03060A,0.f),ColorF(0x03060A,.26f));
    if (shade) c.target->FillRectangle(bounds,shade.Get());
    auto top=Gradient(c,Point2F(0,0),Point2F(0,height*.30f),ColorF(0x03060A,.18f),ColorF(0x03060A,0.f));
    if (top) c.target->FillRectangle(RectF(0,0,width,height*.30f),top.Get());

    using preview::Icon;
    if (item && measuredTitle_ != item->title) {
        measuredTitle_=item->title;
        titleWidth_=c.TextWidth(measuredTitle_,c.previewTitle.Get());
    }
    const bool compact=width<490.f;
    const float step=compact?31.f:36.f;
    const float buttonWidth=language_=="en" && item && !item->downloaded ? 114.f : compact?82.f:98.f;
    const float ideal=std::clamp(4*step+buttonWidth+97.f+std::ceil(titleWidth_),446.f,554.f);
    const float barWidth=std::min(item?ideal:48.f,width-20.f);
    const float left=(width-barWidth)*.5f,right=left+barWidth;
    const float y=height-std::clamp(height*.047f,16.f,38.f)-24.f;
    preview::Frame source;
    if (frame) source={frame->pixels.data(),frame->width,frame->height,frame};
    else if (poster) source={poster->pixels.data(),poster->width,poster->height,poster};
    glass_.Paint(c,source,bounds,RectF(left,y-24,right,y+24),materials_.Values());
    const auto icon=[&](Action action,float x,bool enabled,bool selected=false){
        const auto r=RectF(x-15,y-15,x+15,y+15);
        if (enabled) {
            controls_.push_back({action,r,action==Action::Back?std::string{}:previewId_});
            if (hoverAction_==action || (action==Action::Info&&info_))
                c.FillEllipse(x,y,14,14,ColorF(Paper,.14f));
        }
        const auto color = ColorF(selected ? 0xFF465B : Paper,
            enabled ? .94f : action == Action::Heart ? .82f : .36f);
        switch(action) {
        case Action::Back: PreviewIcon(c,Icon::Back,x,y,11.5f,color); break;
        case Action::Download: PreviewIcon(c,Icon::Download,x,y,13.f,color); break;
        case Action::Remove: PreviewIcon(c,Icon::Trash,x,y,12.5f,color); break;
        case Action::Heart: PreviewIcon(c,Icon::Heart,x,y,13.f,color,!selected); break;
        case Action::Cancel: c.Text(L"\uE711",c.accountGlyph.Get(),r.left,r.top,r.right,r.bottom,color); break;
        case Action::Info:
            c.SetBrush(color);
            for (float sign : {-1.f,1.f}) {
                const float cy=y+sign*4, cx=x+sign*4;
                c.target->DrawLine(Point2F(x-sign*5.5f,cy),Point2F(cx-sign*2.4f,cy),c.brush.Get(),1.25f);
                c.target->DrawEllipse(D2D1::Ellipse(Point2F(cx,cy),2.25f,2.25f),c.brush.Get(),1.2f);
            }
            break;
        default: break;
        }
    };
    icon(Action::Back,left+23,true);
    if (!item) return;
    const auto& state=controller_.State();
    const auto likes=controller_.Likes(item->id);
    const bool liked=item->official ? likes.liked : item->favorite;
    const bool downloading=state.downloading==item->id;
    const bool queued=std::find(state.queued.begin(),state.queued.end(),item->id)!=state.queued.end();
    const bool active=std::any_of(state.displays.begin(),state.displays.end(),[&](const auto& d){
        return ScreenPicker::Applied(d,item->id);
    });
    const float applyLeft=right-10-buttonWidth;
    const float heart=applyLeft-21.f, textLeft=left+43.f, textRight=heart-3*step-16.f;
    const auto resolution=item->width&&item->height?std::to_wstring(item->width)+L"×"+std::to_wstring(item->height):L"";
    const auto tenths=item->bytes*10/(1024*1024);
    const auto size=tenths?std::to_wstring(tenths/10)+L"."+std::to_wstring(tenths%10)+L" MB":
        item->bytes?std::to_wstring(item->bytes/1024)+L" KB":L"";
    const auto muted=ColorF(Paper,.81f);
    if (measuredResolution_!=resolution) {
        measuredResolution_=resolution;
        resolutionWidth_=c.TextWidth(resolution,c.previewMeta.Get());
    }
    float next=textLeft;
    if (!resolution.empty() && textRight-next>resolutionWidth_+13) {
        PreviewIcon(c,Icon::Resolution,next+4,y+8,8.5f,muted);
        c.Text(resolution.c_str(),c.previewMeta.Get(),next+12,y+1,textRight,y+15,muted);
        next+=resolutionWidth_+22;
    }
    if (!size.empty() && textRight-next>62.f) {
        PreviewIcon(c,Icon::Size,next+4,y+8,8.5f,muted);
        c.Text(size.c_str(),c.previewMeta.Get(),next+12,y+1,textRight,y+15,muted);
        next+=62.f;
    }
    const float titleY=next==textLeft?y:y-7;
    c.Text(item->title.c_str(),c.previewTitle.Get(),textLeft,titleY-9,textRight,titleY+9,white);
    icon(downloading||queued?Action::Cancel:Action::Download,heart-3*step,item->official&&!item->downloaded);
    icon(Action::Remove,heart-2*step,item->inLibrary&&!active);
    icon(Action::Info,heart-step,true);
    icon(Action::Heart,heart,!likes.busy,liked);
    const auto button=RectF(applyLeft,y-13,right-10,y+13);
    const bool canApply=!downloading&&!queued&&!state.displays.empty()&&(!item->missing||item->official);
    c.FillRoundRect(button.left,button.top,button.right,button.bottom,13,
        active?ColorF(0xFF3B30,.2f):ColorF(Paper,hoverAction_==Action::Apply?1.f:.95f));
    std::wstring label=Tr(active?w::Unapply:item->downloaded?w::ApplyNow:w::DownloadApply);
    if (queued) label = Tr(w::Processing);
    if (downloading) {
        if (!state.received || !state.total) label = Tr(w::DownloadStarting);
        else if (state.received < state.total / 100) label = L"<1%";
        else label = std::to_wstring(state.received * 100 / state.total) + L"%";
    }
    c.Text(label.c_str(),c.previewAction.Get(),button.left,button.top,button.right,button.bottom,
        active?ColorF(0xFF817C):ColorF(0x17191C));
    if(canApply)controls_.push_back({Action::Apply,button,item->id});
    if (!info_ && !picker_.Open() && (previewFailed_ || (video_ && video_->Failed())))
        Button(c,Action::RetryPreview,RectF(width*.5f-74,y-66,width*.5f+74,y-36),w::RetryPreview,item->id,false,true);
    if(info_) {
        const bool canToggle = item->downloaded && !item->missing;
        const float x=std::clamp(heart-step-129,12.f,width-270),t=y-208.f-(canToggle?34.f:0.f);
        c.FillRoundRect(x,t,x+258,y-36,18,ColorF(0x101720,.94f));
        PaintImage(c,*item,RectF(x+8,t+8,x+250,t+99),false,12);
        c.Text(item->title.c_str(),c.semibold.Get(),x+14,t+100,x+244,t+124,white);
        const auto meta=resolution.empty()?size:resolution+L"    "+size;
        c.Text(meta.c_str(),c.note.Get(),x+14,t+125,x+244,t+145,muted);
        if(item->official){
            const auto totals=std::wstring(Tr(w::TotalLikes))+L" "+(likes.count?LikeCount(*likes.count):L"—")+
                L"     "+Tr(w::TotalDownloads)+L" "+(likes.downloads?LikeCount(*likes.downloads):L"—");
            c.Text(totals.c_str(),c.note.Get(),x+14,t+145,x+244,t+167,muted);
        }
        if (canToggle)
            Button(c,Action::Playlist,RectF(x+10,y-72,x+248,y-44),
                playlist_.Contains(item->id) ? w::RemoveFromPlaylist : w::AddToPlaylist,item->id,true,true);
    }
    if (!canApply) picker_.Reset();
    picker_.Paint(c,source,bounds,state,language_);
}

void WallpaperPage::Paint(SettingsCanvas& c, PageBounds b, bool focused) {
    if (!visible_) return;
    controls_.clear();
    visibleLikes_.clear();
    using View = decltype(images_)::View;
    images_.BeginFrame(owner_,imageReady_,detail_ ? View::Preview : mine_ ? View::Mine : View::Library);
    c.target->SetTransform(D2D1::Matrix3x2F::Translation(origin_,-b.scroll));
    // Reveal the final grid as the window expands. Changing from two to
    // three columns mid-flight would request different images and crop twice.
    auto gridBounds=b;
    if (expanding_ && !detail_ && warmBounds_.right>0) {
        gridBounds.right=warmBounds_.right;
        gridBounds.height=warmBounds_.height;
    }
    const Layout layout(gridBounds,*this);
    const float bottom = b.scroll+b.height;
    c.FillRect(0,b.scroll,b.right,bottom,ColorF(Paper));
    if (detail_) PaintDetail(c,layout);
    else {
        auto wash = Gradient(c,Point2F(0,b.scroll),Point2F(b.right*.13f,b.scroll+b.height*.88f),
            ColorF(0xEFF9F6),ColorF(Paper));
        if (wash) c.target->FillRectangle(RectF(0,b.scroll,b.right,bottom),wash.Get());
        gridTop_ = layout.clip - b.scroll;
        c.target->PushAxisAlignedClip(RectF(0,layout.clip,b.right,bottom),D2D1_ANTIALIAS_MODE_ALIASED);
        const auto now = MotionValue::Clock::now();
        if (outgoingGrid_ && !gridSlide_.Active(now)) FinishSlide();
        if (outgoingGrid_) {
            const float remaining = gridSlide_.Value(now);
            gridOffset_ = remaining * b.right;
            const float x = gridOffset_ - std::copysign(b.right,remaining);
            const auto size = outgoingGrid_->GetSize();
            c.target->DrawBitmap(outgoingGrid_.Get(),
                RectF(x,layout.clip,x+size.width,layout.clip+size.height));
            c.target->SetTransform(D2D1::Matrix3x2F::Translation(origin_+gridOffset_,-b.scroll));
        }
        PaintGrid(c,layout,focused);
        c.target->SetTransform(D2D1::Matrix3x2F::Translation(origin_,-b.scroll));
        c.target->PopAxisAlignedClip();
        if (!mine_) PaintTopics(c,layout);
    }
    PaintHeader(c,Layout(b,*this));
    images_.EndFrame(detail_ ? 0 : CardBudget(layout), !controller_.State().downloading.empty());
    // The featured grid already uses its final card layout while expanding.
    // Keep the scroll and search debounce for unpredictable viewports.
    if (detail_ || (!moving_ && !expanding_) || (!scrolling_ && !mine_ && !Filtered()))
        controller_.SetVisibleLikes(visibleLikes_);
    ExtendGrid(b);
    if (focused && focus_ != Action::None && !picker_.Open()) {
        for (const auto& control : controls_) {
            if (control.action != focus_ || control.id != focusedId_) continue;
            auto r = control.rect;
            if (!detail_ && control.InGrid()) {
                if (r.top < layout.clip) break;
                r.left += gridOffset_;
                r.right += gridOffset_;
            }
            const float radius = focus_ == Action::Preview ? CardRadius+1.5f : 9.f;
            c.DrawRoundRect(r.left - 1.5f, r.top - 1.5f, r.right + 1.5f, r.bottom + 1.5f, radius,
                Palette{}.selected, 1.5f);
            break;
        }
    }
}

int WallpaperPage::At(PageBounds b, float x, float y) const {
    if (x < 0 || x >= b.right || y < 0 || y >= b.height || !visible_) return -1;
    y += b.scroll;
    for (int i = static_cast<int>(controls_.size()) - 1; i >= 0; --i) {
        const auto& target = controls_[i];
        const bool grid = !detail_ && target.InGrid();
        if (!Contains(target.rect, grid ? x-gridOffset_ : x, y)) continue;
        if (!detail_ && (target.action == Action::Heart || target.action == Action::Playlist) && !pointer_) continue;
        if (grid && y < Layout(b,*this).clip) continue;
        return i;
    }
    return -1;
}

bool WallpaperPage::Hit(PageBounds b, float x, float y) const { return picker_.Open() || At(b, x, y) >= 0; }

bool WallpaperPage::Hover(PageBounds b, float x, float y) {
    if (picker_.Open()) return picker_.Hover(x,y);
    const int index = At(b, x, y);
    if (detail_) {
        const auto action=index<0?Action::None:controls_[index].action;
        if (action==hoverAction_)return false;
        hoverAction_=action;
        return true;
    }
    if (x < 0 || x >= b.right || y + b.scroll < Layout(b,*this).clip || y >= b.height) {
        const bool hadPointer = pointer_.has_value();
        pointer_.reset();
        return hadPointer;
    }
    const bool changed = !pointer_ || At(b,pointer_->x,pointer_->y) != index;
    pointer_ = Point2F(x,y);
    if (focus_ == Action::Preview || focus_ == Action::Heart || focus_ == Action::Playlist) {
        focus_ = Action::None;
        focusedId_.clear();
        return true;
    }
    return changed;
}

bool WallpaperPage::Click(HWND, PageBounds b, float x, float y) {
    focus_ = Action::None;
    focusedId_.clear();
    if (picker_.Open()) {
        if (!Find(picker_.Item())) picker_.Reset();
        else picker_.Click(x,y,controller_,animate_);
        if (!picker_.Open()) Hover(b,x,y);
        return true;
    }
    const int index = At(b, x, y);
    if (info_ && (index<0 || (controls_[index].action!=Action::Info && controls_[index].action!=Action::Playlist))) info_=false;
    return index >= 0 && Activate(controls_[index]);
}

int WallpaperPage::Choose(Rect r, const std::vector<std::wstring>& options, int selected) const {
    const float scale = GetDpiForWindow(owner_) / 96.f;
    RECT anchor{std::lround((r.left + origin_) * scale), std::lround((r.top - scroll_) * scale),
        std::lround((r.right + origin_) * scale), std::lround((r.bottom - scroll_) * scale)};
    MapWindowPoints(owner_, nullptr, reinterpret_cast<POINT*>(&anchor), 2);
    return TrackChoiceMenu(owner_, anchor, options, selected, language_);
}

bool WallpaperPage::DismissOverlay() {
    if (picker_.Open()) picker_.Close(animate_);
    else if (info_) info_=false;
    else return false;
    return true;
}

void WallpaperPage::Cancel(HWND hwnd) {
    FinishSlide();
    SettingsPage::Cancel(hwnd);
    pointer_.reset();
    cardReveals_.clear();
    picker_.Reset();
    info_=false;
}

bool WallpaperPage::Activate(Control control) {
    const auto& id = control.id;
    playlistSaveFailed_ = false;
    if (control.action == Action::Back) {
        preview_(false);
        return true;
    }
    if (control.action == Action::Previous || control.action == Action::Next) {
        firstTopic_ = std::max(0,firstTopic_+(control.action == Action::Next ? 1 : -1));
        ViewportChanged();
        return true;
    }
    if (control.action == Action::Topic) {
        for (const auto& tile : tiles_) {
            if (id != std::to_string(static_cast<int>(tile.topic))) continue;
            SlideTo(tile.topic);
            topic_ = tile.topic;
            controller_.SelectTopic(static_cast<unsigned>(topic_));
            ResetGrid();
            Settled();
            return true;
        }
        return false;
    }
    if (!id.empty() && !Find(id)) return false;
    if (control.action == Action::Playlist || (picking_ && control.action == Action::Preview)) {
        const auto* item = Find(id);
        if (!item || !item->downloaded || item->missing) return false;
        playlistSaveFailed_ = !playlist_.Toggle(id);
        return true;
    }
    switch (control.action) {
    case Action::Heart:
        if (Find(id)->official) return controller_.ToggleLike(id);
        if (controller_.ToggleFavorite(id)) Build();
        return true;
    case Action::Info: info_=!info_; return true;
    case Action::RetryPreview:
        video_.reset();
        videoBitmap_.Reset();
        previewFailed_=false;
        return true;
    case Action::More:
        topicPagesLeft_ = 23;
        return CanLoadMore() && RequestMore();
    case Action::RetryCover: {
        const auto& item = *Find(id);
        if (!item.originalKey.empty()) images_.RetryFailed(item.originalKey);
        if (!item.thumbnail.empty()) images_.RetryFailed(item.thumbnail);
        if (!item.heroThumbnail.empty()) images_.RetryFailed(item.heroThumbnail);
        return true;
    }
    case Action::Library:
    case Action::Mine: {
        const bool mine = control.action == Action::Mine;
        if (mine_ == mine) return true;
        FinishSlide();
        controller_.DismissDownloadError();
        std::swap(scroll_,otherTab_.scroll);
        std::swap(shown_,otherTab_.shown);
        std::swap(down_,otherTab_.down);
        returningToTab_=shown_!=0;
        mine_ = mine;
        Settled();
        lastScroll_=scroll_;
        pointer_.reset();
        cardReveals_.clear();
        focus_=Action::None;
        focusedId_.clear();
        controls_.clear();
        Build();
        return true;
    }
    case Action::Filter: {
        std::vector<std::wstring> options;
        for (auto text : MineFilters) options.emplace_back(Tr(text));
        const int choice = Choose(control.rect, options, static_cast<int>(mineFilter_));
        if (choice >= 0 && choice != static_cast<int>(mineFilter_)) {
            mineFilter_ = static_cast<MineFilter>(choice);
            ResetGrid();
        }
        return true;
    }
    case Action::Refresh: {
        controller_.EnsureFeatured(true);
        images_.RetryFailed();
        const auto& state = controller_.State();
        if (mine_ || state.loading) return true;
        if (loadingMoreImages_) return controller_.LoadMore(*loadingMoreImages_);
        const bool videos = controller_.Refresh(false);
        const bool images = controller_.Refresh(true);
        return videos && images;
    }
    case Action::Import:
        if (controller_.Import()) {
            mineFilter_ = MineFilter::Downloaded;
            query_[1].clear();
            ResetGrid();
        }
        return true;
    case Action::Preview:
        previewFailed_=false;
        restoreFocus_ = focus_ == Action::Preview;
        previewId_ = id;
        previewFallback_ = images_.Peek(Find(id)->thumbnail);
        previewImage_ = !Find(id)->video;
        savedScroll_ = scroll_;
        preview_(true);
        return true;
    case Action::Download: return controller_.Download(id);
    case Action::Cancel: return controller_.Cancel(id);
    case Action::Apply: {
        const auto& displays = controller_.State().displays;
        if (displays.empty()) return false;
        info_=false;
        if (displays.size()==1 && ScreenPicker::Applied(displays.front(),id))
            return controller_.Stop(displays.front().id);
        auto anchor=control.rect;
        anchor.top-=scroll_;
        anchor.bottom-=scroll_;
        picker_.Show(id,anchor,focus_==Action::Apply,animate_);
        return true;
    }
    case Action::Remove: {
        if (!confirmRemove_ || !confirmRemove_()) return true;
        // The library or the applied wallpaper can change while the dialog is open.
        const auto* item = Find(id);
        const auto& displays = controller_.State().displays;
        if (!visible_ || !detail_ || previewId_ != id || !item || !item->inLibrary ||
            std::any_of(displays.begin(), displays.end(), [&](const auto& d) {
                return ScreenPicker::Applied(d,id);
            })) return true;
        video_.reset();
        if (controller_.Remove(id)) preview_(false);
        return true;
    }
    default: return false;
    }
}

bool WallpaperPage::Key(HWND, PageBounds b, WPARAM key, float& scroll) {
    if (!visible_) return false;
    if (picker_.Open()) {
        if (!Find(picker_.Item())) picker_.Reset();
        else picker_.Key(key,controller_,animate_);
        return true;
    }
    pointer_.reset();
    if (key == VK_ESCAPE) {
        FinishSlide();
        focus_ = Action::None;
        focusedId_.clear();
        return true;
    }
    if (key == VK_F5 && !detail_) return Activate({Action::Refresh, {}, {}});
    if (key == VK_RETURN || key == VK_SPACE) {
        for (const auto& control : controls_)
            if (control.action == focus_ && control.id == focusedId_) return Activate(control);
        return false;
    }
    const bool arrow = key == VK_LEFT || key == VK_RIGHT || key == VK_DOWN || key == VK_UP;
    const bool paging = key == VK_NEXT || key == VK_PRIOR || key == VK_END || key == VK_HOME;
    if (!(arrow || paging || key == VK_TAB)) return false;
    const Layout l(b, *this);
    const bool backwards = key == VK_LEFT || key == VK_UP || (key == VK_TAB && GetKeyState(VK_SHIFT) < 0);
    if (!detail_ && (key == VK_NEXT || key == VK_PRIOR)) {
        const auto distance = std::max(90.f, b.height - (l.clip - l.bar) - 45.f);
        scroll = std::max(0.f, scroll + (backwards || key == VK_PRIOR ? -distance : distance));
        focus_ = Action::None;
        focusedId_.clear();
        ViewportChanged(true);
        return true;
    }
    if (!detail_ && !grid_.empty() && (paging || (arrow && focus_ == Action::Preview) ||
        (key == VK_DOWN && (focus_ == Action::None || focus_ == Action::Filter)))) {
        const auto& items = controller_.State().items;
        const auto found = std::find_if(grid_.begin(), grid_.end(), [&](std::size_t i) {
            return i < items.size() && items[i].id == focusedId_;
        });
        const int last = static_cast<int>(grid_.size()) - 1;
        int index = found == grid_.end() ? 0 : static_cast<int>(found - grid_.begin());
        if (key == VK_HOME) index = 0;
        else if (key == VK_END) index = last;
        else if (found != grid_.end())
            index += (backwards ? -1 : 1) * ((key == VK_DOWN || key == VK_UP) ? l.columns : 1);
        if ((index >= 0 && index <= last) || paging || (arrow && index > last)) {
            index = std::clamp(index, 0, last);
            shown_ = std::max(shown_, (index / PageSize + 1) * PageSize);
            if (grid_[index] >= items.size()) return false;
            focus_ = Action::Preview;
            focusedId_ = items[grid_[index]].id;
            const auto r = l.Card(index);
            const auto previous = scroll;
            if (key == VK_HOME || (mine_ && index < l.columns)) {
                scroll = 0;
            }
            else if (r.top < l.clip) scroll = r.top - (l.clip - scroll);
            else if (r.bottom > b.height + scroll) scroll = r.bottom - b.height + 7;
            if (previous != scroll) ViewportChanged(true);
            return true;
        }
    }
    std::vector<Control> choices;
    for (const auto& control : controls_) {
        const auto& r = control.rect;
        if (r.left < 0 || r.right > b.right || r.bottom > scroll + b.height) continue;
        if (!detail_ && control.InGrid() && r.top < l.clip) continue;
        choices.push_back(control);
    }
    if (choices.empty()) return false;
    const int count = static_cast<int>(choices.size());
    int current = backwards ? 0 : -1;
    for (int i = 0; i < count; ++i)
        if (choices[i].action == focus_ && choices[i].id == focusedId_) current = i;
    const auto& next = choices[(current + (backwards ? count - 1 : 1)) % count];
    focus_ = next.action;
    focusedId_ = next.id;
    return true;
}
} // namespace lume::remake
