#pragma once

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace lume::platform::windows::artwork {

using Bytes = std::vector<BYTE>;

struct Bounds {
    int left = INT_MAX, top = INT_MAX, right = -1, bottom = -1;
    void Include(int x, int y) {
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x);
        bottom = std::max(bottom, y);
    }
    int Extent() const { return right < 0 ? 0 : std::max(right - left, bottom - top) + 1; }
};

// Equal lengths still make a heavy, square arrow look much larger than
// a slim one. Match ink coverage but bound the change for unusual shapes.
inline double OpticalScale(double area, int extent, bool arrow) {
    const double target = arrow ? 500. : 480.;
    const double shortest = arrow ? 30. : 34.;
    const double longest = arrow ? 41. : 40.;
    if (extent <= 0 || area <= 0) return 1.;
    return std::clamp(std::sqrt(target / area), shortest / extent, longest / extent);
}

// Read the timeline, not the embedded images. Windows decodes CUR, palette,
// monochrome masks and PNG frames; DrawIconEx addresses animation steps.
struct Timeline {
    DWORD frames = 1;
    DWORD steps = 1;
    DWORD delay = 0;
    std::vector<DWORD> rates;
    std::vector<DWORD> sequence;
};

inline DWORD WordAt(const Bytes& data, size_t offset) {
    DWORD result;
    std::memcpy(&result, data.data() + offset, sizeof(result));
    return result;
}

inline bool ReadTimeline(const std::filesystem::path& file, Timeline& timeline) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    const auto length = stream.tellg();
    if (length < 12 || length > 16 * 1024 * 1024) return false;
    Bytes bytes(static_cast<size_t>(length));
    if (!stream.seekg(0).read(reinterpret_cast<char*>(bytes.data()), length) ||
        std::memcmp(bytes.data(), "RIFF", 4) || std::memcmp(bytes.data() + 8, "ACON", 4))
        return false;
    bool hasHeader = false;
    for (size_t pos = 12; pos + 8 <= bytes.size();) {
        const auto* tag = bytes.data() + pos;
        const auto count = WordAt(bytes, pos + 4);
        pos += 8;
        if (count > bytes.size() - pos) return false;
        if (!std::memcmp(tag, "anih", 4)) {
            if (count < 36 || hasHeader) return false;
            hasHeader = true;
            timeline.frames = WordAt(bytes, pos + 4);
            timeline.steps = WordAt(bytes, pos + 8);
            timeline.delay = WordAt(bytes, pos + 28);
        } else if (!std::memcmp(tag, "rate", 4) || !std::memcmp(tag, "seq ", 4)) {
            if (count % 4 || count > 256 * 4) return false;
            auto& values = tag[0] == 'r' ? timeline.rates : timeline.sequence;
            values.resize(count / 4);
            if (count) std::memcpy(values.data(), bytes.data() + pos, count);
        }
        pos += count + (count & 1);
    }
    return hasHeader && timeline.frames && timeline.frames <= 64 &&
        timeline.steps && timeline.steps <= 256 &&
        (timeline.rates.empty() || timeline.rates.size() == timeline.steps) &&
        (timeline.sequence.empty() ? timeline.steps == timeline.frames :
            timeline.sequence.size() == timeline.steps &&
            std::all_of(timeline.sequence.begin(), timeline.sequence.end(),
                [&](DWORD id) { return id < timeline.frames; }));
}

// Two backgrounds recover opacity even for legacy ANI frames with no alpha
// channel. Keep a single scratch surface for the entire cursor.
class Surface {
public:
    explicit Surface(int side) : side_(side), black_(side * side) {
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), side, -side, 1, 32, BI_RGB};
        dc_ = CreateCompatibleDC(nullptr);
        if (!dc_) return;
        bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &pixels_, nullptr, 0);
        if (bitmap_) previous_ = SelectObject(dc_, bitmap_);
    }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    ~Surface() {
        if (previous_) SelectObject(dc_, previous_);
        if (bitmap_) DeleteObject(bitmap_);
        if (dc_) DeleteDC(dc_);
    }

    bool Draw(HCURSOR cursor, DWORD step) {
        if (!previous_ || !pixels_) return false;
        auto* pixels = static_cast<DWORD*>(pixels_);
        const auto draw = [&](DWORD color) {
            std::fill_n(pixels, black_.size(), color);
            const BOOL ok = DrawIconEx(dc_, 0, 0, cursor, side_, side_, step, nullptr, DI_NORMAL);
            GdiFlush();
            return ok != FALSE;
        };
        if (!draw(0)) return false;
        std::copy_n(pixels, black_.size(), black_.begin());
        if (!draw(0xffffff)) return false;
        for (size_t p = 0; p < black_.size(); ++p) {
            const auto alpha = std::clamp(255 + int(black_[p] & 255) - int(pixels[p] & 255), 0, 255);
            black_[p] = (black_[p] & 0xffffff) | (static_cast<DWORD>(alpha) << 24);
        }
        return true;
    }

    Bounds Measure(unsigned threshold, double* area = nullptr) const {
        Bounds bounds;
        unsigned coverage = 0;
        for (int y = 0; y < side_; ++y) {
            for (int x = 0; x < side_; ++x) {
                const auto alpha = black_[y * side_ + x] >> 24;
                coverage += alpha;
                if (alpha >= threshold) bounds.Include(x, y);
            }
        }
        if (area) *area = coverage / 255.;
        return bounds;
    }
    const std::vector<DWORD>& Pixels() const { return black_; }

private:
    int side_;
    std::vector<DWORD> black_;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ previous_ = nullptr;
    void* pixels_ = nullptr;
};

// A CUR resource stores its hotspot followed by a bottom-up straight-alpha
// DIB and the 1-bit AND mask. Translate the hotspot with the artwork.
inline Bytes PadFrame(const Surface& image, int inner, int side, WORD hotX, WORD hotY, int dx, int dy) {
    const int stride = ((side + 31) / 32) * 4;
    BITMAPINFOHEADER header{sizeof(BITMAPINFOHEADER), side, side * 2, 1, 32, BI_RGB};
    Bytes frame(4 + sizeof(header) + side * (side * 4 + stride));
    std::memcpy(frame.data(), &hotX, 2);
    std::memcpy(frame.data() + 2, &hotY, 2);
    std::memcpy(frame.data() + 4, &header, sizeof(header));
    auto* color = frame.data() + 4 + sizeof(header);
    auto* mask = color + side * side * 4;
    std::fill_n(mask, side * stride, BYTE{255});
    for (int y = 0; y < inner; ++y) {
        const int row = side - 1 - (y + dy);
        for (int x = 0; x < inner; ++x) {
            const auto pixel = image.Pixels()[y * inner + x];
            const auto alpha = pixel >> 24;
            if (!alpha) continue;
            const int column = x + dx;
            if (row < 0 || row >= side || column < 0 || column >= side) return {};
            mask[row * stride + column / 8] &= static_cast<BYTE>(~(0x80 >> (column % 8)));
            auto* dst = color + (row * side + column) * 4;
            for (int c = 0; c < 3; ++c) {
                const auto component = (pixel >> (c * 8)) & 255;
                dst[c] = static_cast<BYTE>(std::min(255UL, (component * 255 + alpha / 2) / alpha));
            }
            dst[3] = static_cast<BYTE>(alpha);
        }
    }
    return frame;
}

inline void Append(Bytes& bytes, const void* data, size_t length) {
    const auto* from = static_cast<const BYTE*>(data);
    bytes.insert(bytes.end(), from, from + length);
}

inline void AppendDword(Bytes& bytes, DWORD value) {
    Append(bytes, &value, sizeof(value));
}

inline void WriteChunkSize(Bytes& bytes, size_t offset) {
    const auto size = static_cast<DWORD>(bytes.size() - offset - sizeof(DWORD));
    std::memcpy(bytes.data() + offset, &size, sizeof(size));
}

inline Bytes BeginAnimation(const Timeline& timeline) {
    Bytes result;
    Append(result, "RIFF\0\0\0\0ACONanih", 16);
    const DWORD header[]{36, 36, timeline.frames, timeline.steps, 0, 0, 0, 0,
        timeline.delay, timeline.sequence.empty() ? 1UL : 3UL};
    Append(result, header, sizeof(header));
    const auto addTable = [&](const char* tag, const std::vector<DWORD>& values) {
        if (values.empty()) return;
        Append(result, tag, 4);
        AppendDword(result, static_cast<DWORD>(values.size() * 4));
        Append(result, values.data(), values.size() * 4);
    };
    addTable("rate", timeline.rates);
    addTable("seq ", timeline.sequence);
    Append(result, "LIST\0\0\0\0fram", 12);
    return result;
}

inline void AddFrame(Bytes& animation, int side, const Bytes& frame) {
    Append(animation, "icon", 4);
    const DWORD dibSize = static_cast<DWORD>(frame.size()) - 4;
    AppendDword(animation, dibSize + 22);
    Append(animation, "\0\0\2\0\1\0", 6);
    // A zero width/height byte denotes a 256 px image.
    AppendDword(animation, static_cast<BYTE>(side) * 0x101u);
    Append(animation, frame.data(), 4);
    AppendDword(animation, dibSize);
    AppendDword(animation, 22);
    Append(animation, frame.data() + 4, dibSize);
}

struct Cursor {
    HCURSOR handle;
    Cursor(const std::filesystem::path& file, int size)
        : handle(static_cast<HCURSOR>(LoadImageW(nullptr, file.c_str(), IMAGE_CURSOR,
              size, size, LR_LOADFROMFILE))) {}
    Cursor(const Cursor&) = delete;
    Cursor& operator=(const Cursor&) = delete;
    ~Cursor() { if (handle) DestroyCursor(handle); }
};

inline HCURSOR Fit(const std::filesystem::path& file, HCURSOR original, int side, bool arrow) {
    // Use one reference resolution for the whole slider so changing an
    // embedded CUR variant cannot abruptly change the scale factor. Ignore
    // faint glows and use the resting pose, not the extent of moving trails.
    constexpr int reference = 64;
    Cursor probe(file, side == reference ? 0 : reference);
    Surface sample(reference);
    if (!sample.Draw(side == reference ? original : probe.handle, 0)) return nullptr;
    double area = 0;
    const int extent = sample.Measure(64, &area).Extent();
    if (!extent) return nullptr;
    const int inner = std::clamp(static_cast<int>(std::lround(side * OpticalScale(area, extent, arrow))), 1, side);

    Timeline timeline;
    const bool animated = file.extension() == L".ani";
    if (animated && !ReadTimeline(file, timeline)) return nullptr;
    Cursor scaled(file, inner);
    ICONINFO icon{};
    if (!scaled.handle || !GetIconInfo(scaled.handle, &icon)) return nullptr;
    if (icon.hbmColor) DeleteObject(icon.hbmColor);
    if (icon.hbmMask) DeleteObject(icon.hbmMask);
    if (icon.xHotspot >= static_cast<UINT>(inner) || icon.yHotspot >= static_cast<UINT>(inner))
        return nullptr;

    Surface surface(inner);
    if (!surface.Draw(scaled.handle, 0)) return nullptr;
    const auto body = surface.Measure(64);
    if (!body.Extent()) return nullptr;
    int dx = (side - body.left - body.right - 1) / 2;
    int dy = (side - body.top - body.bottom - 1) / 2;
    // If centring needs some of the transparent padding, make sure no
    // later frame, glow or click point would be pushed out of the canvas.
    if (dx < 0 || dy < 0 || dx + inner > side || dy + inner > side) {
        Bounds needed = surface.Measure(1);
        needed.Include(static_cast<int>(icon.xHotspot), static_cast<int>(icon.yHotspot));
        for (DWORD step = 1; step < timeline.steps; ++step) {
            if (!surface.Draw(scaled.handle, step)) return nullptr;
            const auto bounds = surface.Measure(1);
            if (bounds.Extent()) {
                needed.Include(bounds.left, bounds.top);
                needed.Include(bounds.right, bounds.bottom);
            }
        }
        dx = std::clamp(dx, -needed.left, side - 1 - needed.right);
        dy = std::clamp(dy, -needed.top, side - 1 - needed.bottom);
    }
    auto bytes = animated ? BeginAnimation(timeline) : Bytes{};
    const auto listOffset = animated ? bytes.size() - 8 : 0;
    for (DWORD id = 0; id < timeline.frames; ++id) {
        DWORD step = id;
        if (!timeline.sequence.empty()) {
            const auto it = std::find(timeline.sequence.begin(), timeline.sequence.end(), id);
            if (it == timeline.sequence.end()) return nullptr;
            step = static_cast<DWORD>(it - timeline.sequence.begin());
        }
        if (!surface.Draw(scaled.handle, step)) return nullptr;
        auto frame = PadFrame(surface, inner, side, static_cast<WORD>(static_cast<int>(icon.xHotspot) + dx),
            static_cast<WORD>(static_cast<int>(icon.yHotspot) + dy), dx, dy);
        if (frame.empty()) return nullptr;
        if (animated) AddFrame(bytes, side, frame);
        else bytes = std::move(frame);
    }
    if (animated) {
        WriteChunkSize(bytes, listOffset);
        WriteChunkSize(bytes, 4);
    }
    return static_cast<HCURSOR>(CreateIconFromResourceEx(bytes.data(),
        static_cast<DWORD>(bytes.size()), FALSE, 0x00030000, side, side, 0));
}

} // namespace lume::platform::windows::artwork
