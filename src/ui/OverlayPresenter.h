#pragma once
// What the translated overlay on the source text shows (live translation, "Overlay on
// source"). Portable C++ (no Qt), so the timing and the choice of blocks are testable.
//
// The text blocks come from the screen text reader (ScreenTextCapture, followed from read to
// read), each with a stable id and its box as fractions of the picture. A translation is shown
// for as long as its source block is on screen and for `holdMs` after it left; a block that
// is missed in one OCR read only is never hidden (the OCR blinks: the debounce is two missed
// reads). A translation that arrives after its block is gone is dropped, unlike the caption
// presenter's grace for subtitles at the bottom of the picture. A block that only moved keeps
// its translation. At most maxBlocks blocks (the largest and most central; 0 = no limit) are translated.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace veyra::ui {

template <class Text>
class OverlayPresenter {
public:
    static constexpr uint32_t debounceReads = 2; // a block missed in this many reads in a row is gone (after holdMs) when nothing else is seen
    // Small text on a busy picture drops out of the OCR for a few reads in a row while the rest of the screen is read
    // fine (a banner label missed for three reads in a row was measured). While other blocks are seen, a missing one is
    // given this many reads (about three seconds) before it is taken down; a page that is really gone takes all its blocks
    // with it and uses debounceReads.
    static constexpr uint32_t blinkReads = 5;
    static constexpr size_t defaultMaxBlocks = 32; // the user can choose 6, 16, 32 or no limit (0)
    static constexpr int maxFailures = 2;

    struct Box {
        float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
        bool operator==(const Box&) const = default;
    };
    struct Source {
        uint64_t id = 0;
        Text text;
        Box box;
        uint32_t lines = 1;
        float lineH = 0;
        bool hasColor = false; // the colour of the source letters (0xRRGGBB in rgb), estimated by the screen text reader
        uint32_t rgb = 0;
        uint32_t missedReads = 0;
        int64_t unseenMs = 0;
        // A block that was moving (followed frame by frame) and is not found any more: ms it has been missing, else -1.
        // It is taken down at once (movingHoldMs, 0 in the app) without waiting for the OCR to miss it (a bubble over a character who walked away
        // or left the picture), whereas a block that stood still (a dialogue box) keeps the OCR debounce and holdMs.
        int64_t movingLostMs = -1;
        // It moved a moment ago: the first OCR read that does not find it takes it down (no debounce, no hold, nothing waits for
        // other blocks to be seen). A block that stood still keeps the debounce and the hold.
        bool recentlyMoving = false;
        // Evidence that a block the OCR missed is really gone, not a read that blinked (small text drops out of the OCR for a few
        // reads while it is still there): the picture where it was changed a lot, or the follower no longer finds it.
        // One missed read with such evidence takes it down after holdMs, without the debounce.
        bool pictureChanged = false;
        int64_t followLostMs = -1;
        // The camera is turning (the follower sees blocks slide together): the picture changes and the text blurs for a moment, so a missed
        // read, a changed picture or a block the follower cannot match say nothing about the block being gone.
        bool panning = false;
    };
    struct Item {
        uint64_t id = 0;
        Text source, translation;
        Box box;
        uint32_t lines = 1;
        float lineH = 0;
        bool hasColor = false;
        uint32_t rgb = 0;
        bool operator==(const Item&) const = default;
    };

    // Set by the owner: true when `now` is the text `before` read a little differently (a word more, a letter off), not another text. The
    // translation then stays on screen until the one of the new reading is there, instead of leaving a gap.
    std::function<bool(const Text& before, const Text& now)> sameText;

    // The blocks the screen text reader follows now. True when what is visible changed.
    bool sync(const std::vector<Source>& sources, int64_t holdMs, size_t maxBlocks = defaultMaxBlocks, int64_t movingHoldMs = 0) {
        const auto before = visible();
        holdMs = std::clamp<int64_t>(holdMs, 0, 5000);
        movingHoldMs = std::clamp<int64_t>(movingHoldMs, 0, 5000);
        std::vector<Entry> next;
        size_t seenNow = 0;
        for (const auto& s : sources) if (s.missedReads == 0) ++seenNow;
        const uint32_t needMissed = seenNow > 0 ? blinkReads : debounceReads;
        for (const auto& s : sources) {
            auto at = std::ranges::find(entries_, s.id, &Entry::id);
            const bool wasGone = at != entries_.end() && at->gone;
            Entry e = at != entries_.end() ? std::move(*at) : Entry{};
            e.id = s.id;
            if (!(e.source == s.text)) {
                // (compared with the text the translation was made of: small steps must not add up to another text)
                const bool keep = hasTranslation(e) && sameText && sameText(e.translated, s.text);
                e.source = s.text;
                if (!keep) e.translation = Text{};
                e.stale = keep && !(e.translated == s.text);
                e.failures = 0;
            }
            e.box = s.box;
            e.lines = s.lines;
            e.lineH = s.lineH;
            e.hasColor = s.hasColor;
            e.rgb = s.rgb;
            // Once a block was taken down it stays down until it is seen again: new blocks appearing (a new scene after a
            // dialogue closed) must not lift the longer wait for blocks that are missing and bring the old translation back.
            const bool movingGone = !s.panning && ((s.movingLostMs >= 0 && s.movingLostMs >= movingHoldMs) || (s.recentlyMoving && s.missedReads >= 1));
            e.gone = movingGone || (s.missedReads != 0 && (wasGone || (!s.panning && (s.missedReads >= needMissed || s.pictureChanged || s.followLostMs >= 0) && s.unseenMs >= holdMs)));
            e.missed = s.missedReads;
            next.push_back(std::move(e));
        }
        // Two blocks on the same place (a paragraph the reader once saw as two, an old page's text still being kept):
        // only one is shown, the one seen in the latest read, else the larger. Otherwise they pile up and push each other away.
        for (size_t i = 0; i < next.size(); ++i) for (size_t j = i + 1; j < next.size(); ++j) {
            if (next[i].gone || next[j].gone || overlapOfSmaller(next[i].box, next[j].box) <= 0.25) continue;
            const bool iSeen = next[i].missed == 0, jSeen = next[j].missed == 0;
            const bool dropI = iSeen != jSeen ? !iSeen : area(next[i].box) < area(next[j].box);
            (dropI ? next[i] : next[j]).gone = true;
        }
        // Only the biggest, most central blocks that are still on screen are translated and shown.
        std::vector<size_t> alive;
        for (size_t i = 0; i < next.size(); ++i) if (!next[i].gone) alive.push_back(i);
        std::stable_sort(alive.begin(), alive.end(), [&](size_t a, size_t b) { return priority(next[a].box) > priority(next[b].box); });
        for (size_t i = 0; i < next.size(); ++i) next[i].eligible = false;
        for (size_t k = 0; k < alive.size() && (maxBlocks == 0 || k < maxBlocks); ++k) next[alive[k]].eligible = true;
        entries_ = std::move(next);
        return visible() != before;
    }
    // The translation of block `id` (read as `source`) is ready. False: dropped (the block is
    // gone, or its text changed in the meantime).
    bool ready(uint64_t id, const Text& source, Text translation) {
        const auto at = std::ranges::find(entries_, id, &Entry::id);
        if (at == entries_.end() || at->gone || !(at->source == source)) return false;
        at->translation = std::move(translation);
        at->translated = at->source;
        at->stale = false;
        at->failures = 0;
        return true;
    }
    // The translation of block `id` failed; it is tried again up to maxFailures times.
    void failed(uint64_t id, const Text& source) {
        const auto at = std::ranges::find(entries_, id, &Entry::id);
        if (at != entries_.end() && at->source == source) ++at->failures;
    }
    // Blocks whose translation failed are asked for again.
    void retryFailed() {
        for (auto& e : entries_) e.failures = 0;
    }
    // The blocks still to be translated, the most worth translating first.
    std::vector<Item> pending() const {
        std::vector<const Entry*> todo;
        for (const auto& e : entries_)
            if (e.eligible && !e.gone && e.failures < maxFailures && (!hasTranslation(e) || e.stale)) todo.push_back(&e);
        std::stable_sort(todo.begin(), todo.end(), [](const Entry* a, const Entry* b) { return priority(a->box) > priority(b->box); });
        std::vector<Item> out;
        for (const auto* e : todo) out.push_back({e->id, e->source, Text{}, e->box, e->lines, e->lineH, e->hasColor, e->rgb});
        return out;
    }
    // The block to translate next.
    std::optional<Item> next() const {
        auto todo = pending();
        if (todo.empty()) return std::nullopt;
        return std::move(todo.front());
    }
    // What is on screen now.
    std::vector<Item> visible() const {
        std::vector<Item> out;
        for (const auto& e : entries_)
            if (e.eligible && !e.gone && hasTranslation(e)) out.push_back({e.id, e.source, e.translation, e.box, e.lines, e.lineH, e.hasColor, e.rgb});
        return out;
    }
    void clear() { entries_.clear(); }
    bool empty() const { return entries_.empty(); }
    // Where the blocks are that wait for their translation (the ones pending() lists).
    std::vector<Box> pendingBoxes() const {
        std::vector<Box> out;
        for (const auto& e : entries_) if (e.eligible && !e.gone && e.failures < maxFailures && !hasTranslation(e)) out.push_back(e.box); // (nothing to wait for where one is shown)
        return out;
    }
    // Where the blocks that are still on screen are (translated or not).
    std::vector<Box> aliveBoxes() const {
        std::vector<Box> out;
        for (const auto& e : entries_) if (e.eligible && !e.gone) out.push_back(e.box);
        return out;
    }
    // Blocks that are still on screen (translated or not): what is left to show.
    size_t alive() const { return size_t(std::ranges::count_if(entries_, [](const Entry& e) { return e.eligible && !e.gone; })); }

    static double area(const Box& b) { return std::max(0.0, double(b.u1 - b.u0)) * std::max(0.0, double(b.v1 - b.v0)); }
    static double overlapOfSmaller(const Box& a, const Box& b) {
        const double ix = std::min(a.u1, b.u1) - std::max(a.u0, b.u0), iy = std::min(a.v1, b.v1) - std::max(a.v0, b.v0);
        if (ix <= 0 || iy <= 0) return 0;
        const double smaller = std::min(area(a), area(b));
        return smaller > 0 ? ix * iy / smaller : 0;
    }
    // Larger and nearer the middle of the picture first.
    static double priority(const Box& b) {
        const double area = std::max(0.0, double(b.u1 - b.u0)) * std::max(0.0, double(b.v1 - b.v0));
        const double cu = (double(b.u0) + b.u1) / 2 - 0.5, cv = (double(b.v0) + b.v1) / 2 - 0.5;
        return area * (1.5 - std::min(1.0, std::sqrt(cu * cu + cv * cv)));
    }

private:
    struct Entry {
        uint64_t id = 0;
        Text source, translation;
        Text translated;    // the text `translation` was made of
        bool stale = false; // the text was read a little differently since: a new translation is asked for, this one stays meanwhile
        Box box;
        uint32_t lines = 1;
        float lineH = 0;
        bool hasColor = false;
        uint32_t rgb = 0;
        int failures = 0;
        uint32_t missed = 0;
        bool gone = false, eligible = false;
    };
    static bool hasTranslation(const Entry& e) { return !(e.translation == Text{}); }
    std::vector<Entry> entries_;
};

} // namespace veyra::ui
