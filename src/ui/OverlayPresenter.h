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
        // Another text is read where it was: it has left the screen. (Its translation used to come back over the new text until that settled.)
        bool replaced = false;
        // Goes up when another text with much the same words took its place (the player looks at the next item of a list). Nothing of the old one
        // is still to be read then, and its translation is not one of a slightly different reading: it goes at once.
        uint32_t swaps = 0;
        std::vector<Text> passed; // lines that were at this place just before `text`, for one read only (never reported as `text`)
        uint64_t passedCount = 0; // how many there were so far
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
    // Set by the owner to have every line of a dialogue shown, also when the next one comes before its translation did or could be read:
    // how long the translation of `source` must have been up, in ms; 0: this text is not a line of a dialogue (a label, a page) and simply
    // goes with its source. Lines that left too early are shown in turn where they were, then the one on screen. Needs `now` in sync().
    std::function<int64_t(const Text& source, const Text& translation)> readMs;
    static constexpr size_t maxLines = 8;
    static constexpr int64_t lateMs = 8000; // a line that is not translated this long after it left is given up

    // The blocks the screen text reader follows now. True when what is visible changed.
    bool sync(const std::vector<Source>& sources, int64_t holdMs, size_t maxBlocks = defaultMaxBlocks, int64_t movingHoldMs = 0, int64_t now = -1) {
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
            // Its source left while it stood still, and it is only up for its time: it stays where it was. (The follower has nothing to hold on
            // to any more and may settle on something else: that is neither the text's place nor a movement of it.)
            if (s.swaps != e.swaps) { e.swaps = s.swaps; e.swapped = e.handed = true; e.before.clear(); }
            const bool left = e.leaving && e.source == s.text && (s.missedReads != 0 || s.replaced);
            if (!(e.source == s.text)) {
                // (compared with the text the translation was made of: small steps must not add up to another text)
                const bool keep = hasTranslation(e) && !e.swapped && sameText && sameText(e.translated, s.text);
                const bool grew = sameText && sameText(e.source, s.text); // (the beginning of a line that was typed out is no line)
                if (!keep && !grew && !wasGone && owed(e, now)) {
                    if (e.leftAt < 0) e.leftAt = now;
                    e.before.push_back({e.source, e.translation, e.box, e.lines, e.lineH, e.hasColor, e.rgb, e.shownAt, e.leftAt, 0});
                    if (e.before.size() > maxLines) e.before.erase(e.before.begin());
                }
                addPassed(e, s, now);
                e.changedAt = now;
                if (!keep) { e.shownAt = -1; e.handed = false; }
                e.leftAt = -1;
                e.source = s.text;
                if (!keep) e.translation = Text{};
                e.stale = keep && !(e.translated == s.text);
                e.failures = 0;
            }
            if (now >= 0 && readMs && s.passedCount > e.passedCount) {
                // the last lines of a dialogue, after the one reported as the text here: that one first, if it is still owed
                if (!wasGone && owed(e, now)) {
                    if (e.leftAt < 0) e.leftAt = now;
                    e.before.push_back({e.source, e.translation, e.box, e.lines, e.lineH, e.hasColor, e.rgb, e.shownAt, e.leftAt, 0});
                }
                e.handed = true; // (the text itself is over)
                addPassed(e, s, now);
            }
            if (!s.replaced) e.swapped = false;
            if (!left) e.box = s.box;
            e.lines = s.lines;
            e.lineH = s.lineH;
            e.hasColor = s.hasColor;
            e.rgb = s.rgb;
            // Once a block was taken down it stays down until it is seen again: new blocks appearing (a new scene after a
            // dialogue closed) must not lift the longer wait for blocks that are missing and bring the old translation back.
            // (a text that just changed is not found by its old look: that is no movement)
            const bool justChanged = now >= 0 && e.changedAt >= 0 && now - e.changedAt < 1000 && s.missedReads == 0;
            const bool movingGone = !left && !s.panning && !s.replaced && !justChanged && ((s.movingLostMs >= 0 && s.movingLostMs >= movingHoldMs) || (s.recentlyMoving && s.missedReads >= 1));
            e.gone = movingGone || (s.missedReads != 0 && (wasGone || (!s.panning && (s.missedReads >= needMissed || s.pictureChanged || s.followLostMs >= 0) && s.unseenMs >= holdMs)));
            e.missed = s.missedReads;
            e.leaving = e.gone || s.replaced;
            if (!e.leaving) { e.leftAt = -1; e.handed = false; }
            else if (e.leftAt < 0) e.leftAt = now;
            // it left, but its translation has not had its time yet (never for something that was moving: it would hang in the air)
            const bool still = (!e.handed || !e.before.empty()) && !(wasGone && e.before.empty()) && (!movingGone || !e.before.empty());
            e.gone = e.leaving && !(still && (!e.before.empty() || owed(e, now)));
            next.push_back(std::move(e));
        }
        // Two blocks on the same place (a paragraph the reader once saw as two, an old page's text still being kept):
        // only one is shown, the one seen in the latest read, else the larger. Otherwise they pile up and push each other away.
        for (size_t i = 0; i < next.size(); ++i) for (size_t j = i + 1; j < next.size(); ++j) {
            if (next[i].gone || next[j].gone || overlapOfSmaller(next[i].box, next[j].box) <= 0.25) continue;
            const bool iSeen = next[i].missed == 0 && !next[i].leaving, jSeen = next[j].missed == 0 && !next[j].leaving;
            const bool dropI = iSeen != jSeen ? !iSeen : area(next[i].box) < area(next[j].box);
            // the one that left is a line still owed: it is shown first, then the one that took its place
            Entry& out = dropI ? next[i] : next[j];
            Entry& in = dropI ? next[j] : next[i];
            if (out.leaving && !in.leaving && now >= 0) {
                auto lines = std::move(out.before);
                if (owed(out, now)) lines.push_back({out.source, out.translation, out.box, out.lines, out.lineH, out.hasColor, out.rgb, out.shownAt, out.leftAt, 0});
                out.before.clear();
                out.handed = true;
                // (what the new one shows already is not taken down again for an older line)
                if (in.shownAt < 0) in.before.insert(in.before.begin(), std::make_move_iterator(lines.begin()), std::make_move_iterator(lines.end()));
                while (in.before.size() > maxLines) in.before.erase(in.before.begin());
            }
            (dropI ? next[i] : next[j]).gone = true;
        }
        // Only the biggest, most central blocks that are still on screen are translated and shown.
        std::vector<size_t> alive;
        for (size_t i = 0; i < next.size(); ++i) if (!next[i].gone) alive.push_back(i);
        std::stable_sort(alive.begin(), alive.end(), [&](size_t a, size_t b) { return priority(next[a].box) > priority(next[b].box); });
        for (size_t i = 0; i < next.size(); ++i) next[i].eligible = false;
        for (size_t k = 0; k < alive.size() && (maxBlocks == 0 || k < maxBlocks); ++k) next[alive[k]].eligible = true;
        entries_ = std::move(next);
        advance(now);
        return visible() != before;
    }
    // Time passes: a line that was up long enough gives way to the next one, or goes when its source has. True when what is visible changed.
    bool tick(int64_t now) {
        const auto before = visible();
        advance(now);
        return visible() != before;
    }
    // The translation of block `id` (read as `source`) is ready. False: dropped (the block is
    // gone, or its text changed in the meantime).
    bool ready(uint64_t id, const Text& source, Text translation) {
        const auto at = std::ranges::find(entries_, id, &Entry::id);
        if (at == entries_.end() || at->gone) return false;
        bool earlier = false;
        for (auto& l : at->before) if (l.source == source && l.translation == Text{}) { l.translation = translation; earlier = true; }
        if (!(at->source == source)) return earlier;
        at->translation = std::move(translation);
        at->translated = at->source;
        at->stale = false;
        at->failures = 0;
        return true;
    }
    // The translation of block `id` failed; it is tried again up to maxFailures times.
    void failed(uint64_t id, const Text& source) {
        const auto at = std::ranges::find(entries_, id, &Entry::id);
        if (at == entries_.end()) return;
        if (at->source == source) ++at->failures;
        for (auto& l : at->before) if (l.source == source) ++l.failures;
    }
    // Blocks whose translation failed are asked for again.
    void retryFailed() {
        for (auto& e : entries_) e.failures = 0;
    }
    // The blocks still to be translated, the most worth translating first.
    std::vector<Item> pending() const {
        std::vector<const Entry*> todo;
        std::vector<Item> out;
        // lines that left before they were translated come first: the ones after them wait for them
        for (const auto& e : entries_)
            if (e.eligible && !e.gone) for (const auto& l : e.before)
                if (l.failures < maxFailures && l.translation == Text{}) out.push_back({e.id, l.source, Text{}, l.box, l.lines, l.lineH, l.hasColor, l.rgb});
        for (const auto& e : entries_)
            if (e.eligible && !e.gone && e.failures < maxFailures && (!hasTranslation(e) || e.stale)) todo.push_back(&e);
        std::stable_sort(todo.begin(), todo.end(), [](const Entry* a, const Entry* b) { return priority(a->box) > priority(b->box); });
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
        for (const auto& e : entries_) {
            if (!e.eligible || e.gone) continue;
            if (!e.before.empty()) {
                const auto& l = e.before.front();
                if (!(l.translation == Text{})) out.push_back({e.id, l.source, l.translation, l.box, l.lines, l.lineH, l.hasColor, l.rgb});
            } else if (hasTranslation(e)) out.push_back({e.id, e.source, e.translation, e.box, e.lines, e.lineH, e.hasColor, e.rgb});
        }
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
    // A line of this place that left before its translation had its time.
    struct Line {
        Text source, translation;
        Box box;
        uint32_t lines = 1;
        float lineH = 0;
        bool hasColor = false;
        uint32_t rgb = 0;
        int64_t shownAt = -1, leftAt = -1;
        int failures = 0;
    };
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
        uint64_t passedCount = 0;
        uint32_t swaps = 0;
        bool swapped = false; // another text has its place, and is not known yet
        std::vector<Line> before; // earlier lines of this place still to be shown, the oldest first
        int64_t shownAt = -1, leftAt = -1, changedAt = -1;
        bool leaving = false;     // its source left (it may still be up for its time)
        bool handed = false;      // what it still owed is shown by the block that took its place
    };
    void addPassed(Entry& e, const Source& s, int64_t now) const {
        if (now >= 0 && readMs && s.passedCount > e.passedCount) {
            const size_t fresh = std::min<size_t>(s.passed.size(), size_t(s.passedCount - e.passedCount));
            for (size_t k = s.passed.size() - fresh; k < s.passed.size(); ++k)
                if (readMs(s.passed[k], Text{}) > 0) e.before.push_back({s.passed[k], Text{}, e.leaving ? e.box : s.box, s.lines, s.lineH, s.hasColor, s.rgb, -1, now, 0});
            while (e.before.size() > maxLines) e.before.erase(e.before.begin());
        }
        e.passedCount = s.passedCount;
    }
    // The translation of this text was not up as long as it takes to read it (or not at all yet).
    bool owed(const Entry& e, int64_t now) const {
        if (now < 0 || !readMs || e.handed || e.source == Text{} || e.failures >= maxFailures) return false;
        const int64_t need = readMs(e.source, e.translation);
        if (need <= 0) return false;
        if (e.shownAt >= 0) return now - e.shownAt < need * 7 / 10; // (the next one waits: a little shorter)
        return e.leftAt < 0 || now - e.leftAt < lateMs;
    }
    void advance(int64_t now) {
        if (now < 0) return;
        for (auto& e : entries_) {
            if (e.gone || !e.eligible) continue;
            while (!e.before.empty()) {
                auto& l = e.before.front();
                if (l.translation == Text{}) {
                    if (l.failures < maxFailures && now - l.leftAt < lateMs) break; // still on its way
                } else {
                    if (l.shownAt < 0) l.shownAt = now;
                    const int64_t need = readMs ? readMs(l.source, l.translation) : 0;
                    if (now - l.shownAt < need * (e.before.size() >= 3 ? 45 : 70) / 100) break;
                }
                e.before.erase(e.before.begin());
            }
            if (!e.before.empty()) continue;
            if (hasTranslation(e) && e.shownAt < 0) e.shownAt = now;
            if (e.leaving && !owed(e, now)) e.gone = true;
        }
    }
    static bool hasTranslation(const Entry& e) { return !(e.translation == Text{}); }
    std::vector<Entry> entries_;
};

} // namespace veyra::ui
