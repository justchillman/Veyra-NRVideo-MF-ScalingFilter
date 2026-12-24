// Overlay on source: which translations are shown, for how long, and which blocks are translated.
#include "../../src/ui/OverlayPresenter.h"

#include <cstdio>
#include <string>

using Presenter = veyra::ui::OverlayPresenter<std::string>;
using Source = Presenter::Source;

namespace {
int failures = 0;
void check(bool passed, const char* name) {
    std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
    if (!passed) ++failures;
}
Source src(uint64_t id, const char* text, float u0 = .2f, float v0 = .2f, float u1 = .5f, float v1 = .25f,
           uint32_t missed = 0, int64_t unseen = 0) {
    Source s;
    s.id = id; s.text = text; s.box = {u0, v0, u1, v1}; s.missedReads = missed; s.unseenMs = unseen;
    return s;
}

// alive(): the blocks still on screen, translated or not (the capture translation ends when none is left).
void aliveBlocks() {
    Presenter p;
    check(p.alive() == 0, "alive: nothing at first");
    p.sync({src(1, "Hello"), src(2, "World", .6f, .6f, .9f, .65f)}, 800, 0);
    check(p.alive() == 2, "alive: counts blocks that are not translated yet (no limit with 0)");
    p.sync({src(1, "Hello", .2f, .2f, .5f, .25f, 2, 300), src(2, "World", .6f, .6f, .9f, .65f)}, 800, 0);
    check(p.alive() == 2, "alive: a block missing for less than the hold time is still alive");
    p.sync({src(1, "Hello", .2f, .2f, .5f, .25f, 2, 900), src(2, "World", .6f, .6f, .9f, .65f, 2, 900)}, 800, 0);
    check(p.alive() == 0, "alive: none left once the hold time has passed");
}

// A bubble that was moving and is no longer found goes after its own short time; a dialogue box that stood still does not.
void movingBlocksGoAtOnce() {
    auto lost = [](uint64_t id, int64_t movingLost, uint32_t missed = 0) {
        Source s = src(id, "Hello", .2f + .4f * float(id - 1), .2f, .5f + .4f * float(id - 1), .25f, missed, missed ? 600 : 0); // blocks side by side
        s.movingLostMs = movingLost;
        return s;
    };
    Presenter p;
    p.sync({lost(1, -1), lost(2, -1)}, 2000, 32, 200);
    p.ready(1, "Hello", "Bonjour");
    p.ready(2, "Hello", "Salut");
    check(p.visible().size() == 2, "two translations shown");
    check(!p.sync({lost(1, 100), lost(2, -1)}, 2000, 32, 200) && p.visible().size() == 2, "a moving block missing for less than its time stays");
    check(p.sync({lost(1, 250), lost(2, -1)}, 2000, 32, 200) && p.visible().size() == 1, "a moving block missing for its time goes, with no OCR miss and a 2 s hold");
    check(p.visible()[0].id == 2, "the block that did not move stays");
    check(!p.ready(1, "Hello", "Bonjour2"), "its late translation is dropped");
    check(!p.sync({lost(1, 400, 1), lost(2, -1)}, 2000, 32, 200) && p.visible().size() == 1, "still gone while it is missing");
    check(p.sync({lost(1, -1), lost(2, -1)}, 2000, 32, 200) && p.visible().size() == 2, "it comes back when it is found again");
    Presenter q;
    q.sync({lost(1, -1)}, 800, 32, 0);
    q.ready(1, "Hello", "Bonjour");
    check(q.sync({lost(1, 1)}, 800, 32, 0) && q.visible().empty(), "a moving time of 0 takes it down as soon as it is missing");
    // the case from a real test: a bubble that ran and vanished while another block is still seen. It must not wait for five OCR misses.
    auto ran = [](uint64_t id, uint32_t missed, bool moved) {
        Source s = src(id, "Hello", .2f + .4f * float(id - 1), .2f, .5f + .4f * float(id - 1), .25f, missed, missed ? 600 : 0);
        s.recentlyMoving = moved;
        return s;
    };
    Presenter m;
    m.sync({ran(1, 0, true), ran(2, 0, false)}, 200, 32, 0);
    m.ready(1, "Hello", "Bonjour");
    m.ready(2, "Hello", "Salut");
    check(m.sync({ran(1, 1, true), ran(2, 0, false)}, 200, 32, 0) && m.visible().size() == 1 && m.visible()[0].id == 2,
          "a moving block is taken down by the first OCR read that misses it, though another block is seen");
    Presenter n;
    n.sync({ran(1, 0, false), ran(2, 0, false)}, 200, 32, 0);
    n.ready(1, "Hello", "Bonjour");
    n.ready(2, "Hello", "Salut");
    check(!n.sync({ran(1, 1, false), ran(2, 0, false)}, 200, 32, 0) && n.visible().size() == 2, "a block that stood still still waits (other blocks are seen)");
    Presenter r; // a standing dialogue box: only the OCR debounce and the hold apply
    r.sync({lost(1, -1)}, 800, 32, 200);
    r.ready(1, "Hello", "Bonjour");
    check(!r.sync({lost(1, -1, 1)}, 800, 32, 200) && r.visible().size() == 1, "a standing block is kept by the debounce");
}

// A window that closed (a menu panel) while other blocks stay: the OCR misses its blocks once and the picture under them changed.
// With a hold of 0 they go at that read, not after five misses (about three seconds); small text that merely blinks stays.
void closedWindowGoesAtOnce() {
    auto blk = [](uint64_t id, uint32_t missed, bool changed, int64_t lostMs = -1) {
        Source s = src(id, "Details", .1f, .1f + .1f * float(id), .2f, .15f + .1f * float(id), missed, missed ? 600 : 0);
        s.pictureChanged = changed;
        s.followLostMs = lostMs;
        return s;
    };
    auto setup = [&](Presenter& p) {
        p.sync({blk(1, 0, false), blk(2, 0, false), blk(3, 0, false)}, 0);
        for (uint64_t id = 1; id <= 3; ++id) p.ready(id, "Details", "Translated");
    };
    Presenter p;
    setup(p);
    check(p.visible().size() == 3, "three translations shown");
    check(p.sync({blk(1, 0, false), blk(2, 1, true), blk(3, 1, true)}, 0) && p.visible().size() == 1, "missed once and the picture changed: gone at once with a hold of 0");
    Presenter q;
    setup(q);
    check(!q.sync({blk(1, 0, false), blk(2, 1, false), blk(3, 1, false)}, 0) && q.visible().size() == 3, "missed once with nothing else to show it: an OCR blink, kept");
    Presenter r;
    setup(r);
    check(r.sync({blk(1, 0, false), blk(2, 1, false, 300), blk(3, 1, false)}, 0) && r.visible().size() == 2, "missed once and the follower lost it: gone");
    Presenter h;
    setup(h);
    check(!h.sync({blk(1, 0, false), blk(2, 1, true), blk(3, 1, true)}, 5000) && h.visible().size() == 3, "the hold time still applies to a block that stood still");
    check(h.sync({blk(1, 0, false), blk(2, 3, true), blk(3, 3, true)}, 5000) == false && h.visible().size() == 3, "...until it has passed");
    Presenter b;
    setup(b);
    check(!b.sync({blk(1, 0, true), blk(2, 0, false), blk(3, 0, false)}, 0) && b.visible().size() == 3, "a changed picture alone (block still read) hides nothing");
}

// The camera turns (the follower sees blocks slide together): the picture under the text changes, the text blurs and the follower cannot
// match it for a moment. None of that says a block is gone; the usual rules apply again when the camera stops.
void cameraTurns() {
    auto blk = [](uint64_t id, uint32_t missed, bool panning) {
        Source s = src(id, "Hello", .1f + .3f * float(id - 1), .2f, .3f + .3f * float(id - 1), .25f, missed, missed ? 600 : 0);
        s.pictureChanged = missed > 0; s.followLostMs = missed ? 80 : -1; s.recentlyMoving = true; s.movingLostMs = missed ? 80 : -1; s.panning = panning;
        return s;
    };
    Presenter p;
    p.sync({blk(1, 0, false), blk(2, 0, false)}, 0, 32, 0);
    p.ready(1, "Hello", "A"); p.ready(2, "Hello", "B");
    check(!p.sync({blk(1, 1, true), blk(2, 1, true)}, 0, 32, 0) && p.visible().size() == 2, "while the camera turns, a miss with a changed picture and a lost follower hides nothing");
    check(p.sync({blk(1, 1, false), blk(2, 1, false)}, 0, 32, 0) && p.visible().empty(), "the camera stopped and they are still missing: gone");
    Presenter q;
    q.sync({blk(1, 0, false)}, 0, 32, 0);
    q.ready(1, "Hello", "A");
    for (int i = 1; i <= 4; ++i) q.sync({blk(1, uint32_t(i), true)}, 0, 32, 0);
    check(q.visible().size() == 1, "...even over several missed reads");
}

void sourceColour() {
    Source s = src(1, "Hello");
    s.hasColor = true; s.rgb = 0x2D2417;
    Presenter p;
    p.sync({s}, 800);
    p.ready(1, "Hello", "Bonjour");
    check(p.visible().size() == 1 && p.visible()[0].hasColor && p.visible()[0].rgb == 0x2D2417, "the colour of the source text reaches the shown block");
    s.rgb = 0xF0F0F0;
    check(p.sync({s}, 800) && p.visible()[0].rgb == 0xF0F0F0, "and follows it when the reader reports another");
    Source n = src(2, "Other");
    Presenter q;
    q.sync({n}, 800);
    q.ready(2, "Other", "Autre");
    check(!q.visible()[0].hasColor, "no colour is made up when the reader has none");
}

void showAndHide() {
    Presenter p;
    check(!p.sync({src(1, "Hello")}, 800) && p.visible().empty(), "nothing is shown before its translation is there");
    check(p.next() && p.next()->id == 1 && p.next()->source == "Hello", "the block waits to be translated");
    check(p.ready(1, "Hello", "Bonjour") && p.visible().size() == 1 && p.visible()[0].translation == "Bonjour", "translation shown");
    check(!p.next(), "nothing left to translate");
    // one missed read, then two: the debounce
    check(!p.sync({src(1, "Hello", .2f, .2f, .5f, .25f, 1, 600)}, 0), "one missed read never hides it, even with no hold");
    check(p.sync({src(1, "Hello", .2f, .2f, .5f, .25f, 2, 1200)}, 0) && p.visible().empty(), "two missed reads and no hold: gone");
    // hold time
    Presenter q;
    q.sync({src(1, "Hello")}, 2000);
    q.ready(1, "Hello", "Bonjour");
    check(!q.sync({src(1, "Hello", .2f, .2f, .5f, .25f, 2, 1200)}, 2000) && q.visible().size() == 1, "kept while the hold has not passed");
    check(q.sync({src(1, "Hello", .2f, .2f, .5f, .25f, 3, 2000)}, 2000) && q.visible().empty(), "hidden once the hold has passed");
    check(!q.ready(1, "Hello", "Salut") && q.visible().empty(), "a translation that arrives after the block is gone is dropped");
    check(q.sync({src(1, "Hello")}, 2000) && q.visible().size() == 1 && q.visible()[0].translation == "Bonjour", "the block comes back with its translation");
    // hold is bounded
    Presenter r;
    r.sync({src(1, "Hello")}, 99999);
    r.ready(1, "Hello", "Bonjour");
    check(r.sync({src(1, "Hello", .2f, .2f, .5f, .25f, 9, 5000)}, 99999) && r.visible().empty(), "the hold is at most five seconds");
    check(!Presenter{}.sync({}, 800), "no blocks, no change");
}

void blinks() {
    // a label the OCR drops for a few reads while the rest of the screen is read is not taken down
    Presenter p;
    p.sync({src(1, "Flower Fan"), src(2, "Azuria Castle", .8f, .9f, .95f, .95f)}, 800);
    p.ready(1, "Flower Fan", "Label");
    for (uint32_t missed = 1; missed <= 4; ++missed)
        check(!p.sync({src(1, "Flower Fan", .2f, .2f, .5f, .25f, missed, 600 * missed), src(2, "Azuria Castle", .8f, .9f, .95f, .95f)}, 800) &&
              p.visible().size() == 1, "a label missed for a few reads while others are seen stays");
    check(p.sync({src(1, "Flower Fan", .2f, .2f, .5f, .25f, 5, 3000), src(2, "Azuria Castle", .8f, .9f, .95f, .95f)}, 800) && p.visible().empty(),
          "missed for five reads in a row it is taken down");
    // a whole page gone takes everything down at once (the quick debounce)
    Presenter q;
    q.sync({src(1, "Flower Fan"), src(2, "Azuria Castle", .8f, .9f, .95f, .95f)}, 800);
    q.ready(1, "Flower Fan", "Label");
    check(q.sync({src(1, "Flower Fan", .2f, .2f, .5f, .25f, 2, 1200), src(2, "Azuria Castle", .8f, .9f, .95f, .95f, 2, 1200)}, 800) && q.visible().empty(),
          "when nothing is seen any more the translation goes after two reads");
}

void staysGone() {
    // a dialogue closes (nothing is read for a moment, so its blocks go), then a new scene is read: the old translations must not come back
    Presenter p;
    p.sync({src(1, "Smithy"), src(2, "Your patronage is always appreciated!", .2f, .86f, .5f, .89f)}, 200);
    p.ready(1, "Smithy", "Name");
    p.ready(2, "Your patronage is always appreciated!", "Dialogue");
    check(p.visible().size() == 2, "the dialogue is shown");
    check(p.sync({src(1, "Smithy", .2f, .2f, .5f, .25f, 2, 600), src(2, "Your patronage is always appreciated!", .2f, .86f, .5f, .89f, 2, 600)}, 200) && p.visible().empty(),
          "nothing is read any more: the translations go");
    for (uint32_t missed = 2; missed <= 7; ++missed)
        check(!p.sync({src(1, "Smithy", .2f, .2f, .5f, .25f, missed, 600 * missed), src(2, "Your patronage is always appreciated!", .2f, .86f, .5f, .89f, missed, 600 * missed),
                       src(3, "What to choose, what to choose", .02f, .5f, .3f, .53f)}, 200),
              "(a new scene is read)");
    check(p.visible().empty(), "the old translations do not come back while the new blocks are seen");
    check(p.sync({src(1, "Smithy", .2f, .2f, .5f, .25f), src(2, "Your patronage is always appreciated!", .2f, .86f, .5f, .89f)}, 200) && p.visible().size() == 2,
          "they come back when their blocks are seen again");
}

void movingAndChanging() {
    Presenter p;
    p.sync({src(1, "Hello")}, 800);
    p.ready(1, "Hello", "Bonjour");
    check(p.sync({src(1, "Hello", .25f, .3f, .55f, .35f)}, 800) && p.visible().size() == 1 && p.visible()[0].box.u0 == .25f && !p.next(),
          "a block that moved keeps its translation and is not translated again");
    check(p.sync({src(1, "Goodbye")}, 800) && p.visible().empty() && p.next() && p.next()->source == "Goodbye", "new text needs a new translation");
    check(!p.ready(1, "Hello", "Bonjour") && p.visible().empty(), "a translation of the old text is dropped");
    p.ready(1, "Goodbye", "Au revoir");
    check(p.visible().size() == 1 && p.visible()[0].translation == "Au revoir", "the new translation is shown");
    check(p.sync({}, 800) && p.visible().empty() && p.empty(), "a block the reader dropped is forgotten");
}

void overlapping() {
    Presenter p;
    p.sync({src(1, "Prince Leo. How do you fare? Goodness, you resemble him.", .2f, .83f, .6f, .92f)}, 800);
    p.ready(1, "Prince Leo. How do you fare? Goodness, you resemble him.", "old translation");
    // the reader now sees the same paragraph as another block (a different id) while the first was missed
    p.sync({src(1, "Prince Leo. How do you fare? Goodness, you resemble him.", .2f, .83f, .6f, .92f, 1, 600),
            src(2, "Goodness, you resemble him.", .22f, .88f, .6f, .92f)}, 800);
    p.ready(2, "Goodness, you resemble him.", "new translation");
    check(p.visible().size() == 1 && p.visible()[0].id == 2, "a block seen now replaces an older one on the same place");
    p.sync({src(1, "Prince Leo. How do you fare? Goodness, you resemble him.", .2f, .83f, .6f, .92f),
            src(2, "Goodness, you resemble him.", .22f, .88f, .6f, .92f)}, 800);
    check(p.visible().size() <= 1, "two blocks seen now on the same place are never both shown");
    p.sync({src(3, "A different place", .1f, .1f, .3f, .15f), src(1, "Prince Leo. How do you fare? Goodness, you resemble him.", .2f, .83f, .6f, .92f)}, 800);
    check(p.pending().size() >= 1, "blocks elsewhere are unaffected");
}

void partlyOverlapping() {
    // a block that took the name tag with it and the paragraph itself overlap a third of the smaller: shown once
    Presenter p;
    p.sync({src(1, "Accessory Lover Who made this", .201f, .769f, .676f, .862f), src(2, "Who made this tableware? It's all so enchanting", .217f, .838f, .676f, .909f)}, 800);
    p.ready(1, "Accessory Lover Who made this", "A");
    p.ready(2, "Who made this tableware? It's all so enchanting", "B");
    check(p.visible().size() == 1, "two blocks that overlap a third of the smaller one are shown once");
    p.sync({src(1, "Name tag", .1f, .1f, .3f, .15f), src(2, "Next line of text", .1f, .16f, .3f, .21f)}, 800);
    p.ready(1, "Name tag", "A");
    p.ready(2, "Next line of text", "B");
    check(p.visible().size() == 2, "blocks one above the other are both shown");
}

void limits() {
    std::vector<Source> many;
    for (uint64_t i = 1; i <= 40; ++i) many.push_back(src(i, "Some text", .1f, .02f * float(i), .2f, .02f * float(i) + .015f));
    for (const auto& [limit, expected] : {std::pair<size_t, size_t>{6, 6}, {16, 16}, {32, 32}, {0, 40}}) {
        Presenter p;
        p.sync(many, 800, limit);
        size_t translated = 0;
        while (auto n = p.next()) { p.ready(n->id, n->source, "T"); ++translated; }
        check(translated == expected && p.visible().size() == expected, "the limit follows the setting (6, 16, 32, none)");
    }
}

void choosing() {
    Presenter p;
    std::vector<Source> many;
    for (uint64_t i = 1; i <= 9; ++i) many.push_back(src(i, "Some text", .1f, .1f * float(i) - .05f, .1f + .05f * float(i), .1f * float(i)));
    p.sync(many, 800, 6);
    int translated = 0;
    while (auto n = p.next()) {
        check(n->id != 0, "a block is chosen");
        p.ready(n->id, n->source, "T");
        ++translated;
    }
    check(translated == 6 && p.visible().size() == 6, "at most six blocks are translated");
    Presenter q;
    q.sync({src(1, "Small corner text", .0f, .0f, .1f, .03f), src(2, "Big central text", .3f, .4f, .7f, .6f)}, 800);
    check(q.next() && q.next()->id == 2, "the big central block goes first");
    // a failed translation is retried, then left alone until the text changes
    Presenter f;
    f.sync({src(1, "Hello")}, 800);
    f.failed(1, "Hello");
    check(f.next().has_value(), "one failure: tried again");
    f.failed(1, "Hello");
    check(!f.next(), "two failures: left alone");
    f.retryFailed();
    check(f.next().has_value(), "failed blocks are asked for again after a while");
    f.failed(1, "Hello");
    f.failed(1, "Hello");
    f.sync({src(1, "Hello again")}, 800);
    check(f.next().has_value(), "new text: tried again");
}
} // namespace

int main() {
    {
        // seen in a recording: a line is gone, the next one comes at the same place, and until it settles the reader still reports the old text
        // there: the old translation must not come back
        Presenter q;
        q.readMs = [](const std::string& s, const std::string&) { return s.size() > 6 ? int64_t(1000) : int64_t(0); };
        q.sync({src(1, "First line here")}, 800, 32, 0, 0);
        q.ready(1, "First line here", "T1");
        q.tick(100);
        check(q.visible().size() == 1, "dialogue: the first line is shown");
        q.sync({src(1, "First line here", .2f, .2f, .5f, .25f, 5, 1500)}, 800, 32, 0, 5000);
        check(q.visible().empty(), "dialogue: it goes with its source");
        auto old = src(1, "First line here"); old.replaced = true;
        check(!q.sync({old}, 800, 32, 0, 6000) && q.visible().empty(), "dialogue: the next line at its place does not bring it back");
        q.sync({src(1, "Second line here")}, 800, 32, 0, 6500);
        check(q.visible().empty() && q.next() && q.next()->source == "Second line here", "dialogue: nothing is shown until the new one is translated");
        q.ready(1, "Second line here", "T2");
        check(q.visible().size() == 1 && q.visible()[0].translation == "T2", "dialogue: then the new one");
        // it had its time: a direct change takes it down at once
        auto second = src(1, "Second line here"); second.replaced = true;
        q.tick(6600);
        q.sync({second}, 800, 32, 0, 9000);
        check(q.visible().empty(), "dialogue: replaced on screen: the old translation does not stay over the new text");
    }
    {
        // lines that change faster than they are translated: all are shown, in order
        Presenter q;
        q.readMs = [](const std::string& s, const std::string&) { return s.size() > 6 ? int64_t(1000) : int64_t(0); };
        q.sync({src(1, "Line number 1")}, 800, 32, 0, 0);
        q.sync({src(1, "Line number 2")}, 800, 32, 0, 400);
        q.sync({src(1, "Line number 3")}, 800, 32, 0, 800);
        check(q.next() && q.next()->source == "Line number 1", "fast dialogue: the oldest line is translated first");
        q.ready(1, "Line number 1", "T1");
        q.tick(1000);
        std::string seen = q.visible().empty() ? "" : q.visible()[0].translation;
        q.ready(1, "Line number 2", "T2");
        q.ready(1, "Line number 3", "T3");
        for (int64_t t = 1100; t < 5000; t += 100) { q.tick(t); const auto v = q.visible(); if (v.size() == 1 && !seen.ends_with(v[0].translation)) seen += v[0].translation; }
        check(seen == "T1T2T3", "fast dialogue: every line is shown, in order");
        // the last one's source goes before it was read: it still has its time, then goes
        q.sync({src(1, "Line number 4")}, 800, 32, 0, 6000);
        q.sync({src(1, "Line number 4", .2f, .2f, .5f, .25f, 5, 900)}, 800, 32, 0, 6900);
        q.ready(1, "Line number 4", "T4");
        q.tick(7000);
        check(q.visible().size() == 1 && q.visible()[0].translation == "T4", "fast dialogue: a line that left before its translation came is still shown");
        q.tick(8000);
        check(q.visible().empty(), "fast dialogue: for its time only");
        // the next line is a block of its own that overlaps the first
        q.clear();
        q.sync({src(1, "Line number 5")}, 800, 32, 0, 10000);
        q.sync({src(1, "Line number 5", .2f, .2f, .5f, .25f, 1, 200), src(2, "Line number 6", .2f, .2f, .7f, .25f)}, 800, 32, 0, 10400);
        q.ready(2, "Line number 5", "T5"); q.ready(1, "Line number 5", "T5"); q.ready(2, "Line number 6", "T6");
        q.sync({src(1, "Line number 5", .2f, .2f, .5f, .25f, 5, 900), src(2, "Line number 6", .2f, .2f, .7f, .25f)}, 800, 32, 0, 10500);
        q.tick(12500);
        check(q.visible().size() == 1 && q.visible()[0].translation == "T6", "fast dialogue: two blocks at one place never pile up and end with the newest");
        // a line that was there for one read, and the text changed under a block the follower lost for a moment
        q.clear();
        q.sync({src(1, "Line number 7")}, 800, 32, 0, 15000);
        q.ready(1, "Line number 7", "T7"); q.tick(15000);
        auto nine = src(1, "Line number 9"); nine.passed = {"Line number 8"}; nine.passedCount = 1; nine.movingLostMs = 40; nine.recentlyMoving = true;
        q.sync({nine}, 800, 32, 0, 15300);
        check(q.visible().size() == 1 && q.visible()[0].translation == "T7", "fast dialogue: no gap when the text changes");
        q.ready(1, "Line number 8", "T8"); q.ready(1, "Line number 9", "T9");
        seen.clear();
        for (int64_t t = 15300; t < 18000; t += 100) { if (t > 15700) { nine.movingLostMs = -1; nine.recentlyMoving = false; } /* (read again: found again) */ q.sync({nine}, 800, 32, 0, t); const auto v = q.visible(); if (v.size() != 1) seen += "-"; else if (!seen.ends_with(v[0].translation)) seen += v[0].translation; }
        check(seen == "T7T8T9", "fast dialogue: the line in between has its turn, once");
        // the last line of a dialogue, read once: after the one before it, and that one does not come back
        q.clear();
        q.sync({src(1, "Line number 1")}, 800, 32, 0, 30000);
        q.ready(1, "Line number 1", "T1"); q.tick(30000);
        auto over = src(1, "Line number 1", .2f, .2f, .5f, .25f, 2, 500); over.replaced = true; over.passed = {"Line number 2"}; over.passedCount = 1;
        seen.clear();
        for (int64_t t = 33000; t < 36000; t += 100) {
            q.sync({over}, 800, 32, 0, t);
            if (t == 33200) q.ready(1, "Line number 2", "T2");
            const auto v = q.visible();
            if (!v.empty() && !seen.ends_with(v[0].translation)) seen += v[0].translation;
        }
        check(seen == "T2" && q.visible().empty(), "fast dialogue: the last line, read once, is shown and nothing after it");
        // a line whose source left while it stood still stays where it was for its time, whatever the follower takes for it by then
        q.clear();
        q.sync({src(1, "Line number 3")}, 0, 32, 0, 40000);
        q.ready(1, "Line number 3", "T3");
        q.sync({src(1, "Line number 3", .2f, .2f, .5f, .25f, 2, 500)}, 0, 32, 0, 40100);
        auto astray = src(1, "Line number 3", .4f, .1f, .7f, .15f, 3, 600);
        astray.recentlyMoving = true;
        q.sync({astray}, 0, 32, 0, 40200);
        check(q.visible().size() == 1 && q.visible()[0].box.u0 == .2f && q.visible()[0].box.v0 == .2f, "dialogue: a line that is only up for its time does not wander off or go early");
        // the next item of a list, described in much the same words: nothing of the old one is kept or queued
        q.clear();
        q.sameText = [](const std::string& a, const std::string& b) { return a.substr(0, 4) == b.substr(0, 4); };
        auto item = src(1, "Line number 1");
        q.sync({item}, 800, 32, 0, 50000);
        q.ready(1, "Line number 1", "T1");
        item.replaced = true; item.swaps = 1;
        q.sync({item}, 800, 32, 0, 50100);
        check(q.visible().empty(), "items: the old translation goes as soon as another text is seen");
        item.text = "Line number 2"; item.replaced = false;
        q.sync({item}, 800, 32, 0, 50500);
        check(q.visible().empty() && q.next() && q.next()->source == "Line number 2" && q.ready(1, "Line number 2", "T2") && q.visible().size() == 1 && q.visible()[0].translation == "T2", "items: and does not come back while the new one is translated");
        item.replaced = true; item.swaps = 2;
        q.sync({item}, 800, 32, 0, 50600);
        item.replaced = false;
        q.sync({item}, 800, 32, 0, 50700);
        check(q.visible().size() == 1 && q.visible()[0].translation == "T2", "items: a false alarm brings the same translation back");
        q.sameText = nullptr;
        // a menu's label goes with its source
        q.clear();
        q.sync({src(1, "Menu")}, 800, 32, 0, 20000);
        q.ready(1, "Menu", "M");
        auto label = src(1, "Menu"); label.replaced = true;
        q.sync({label}, 800, 32, 0, 20100);
        check(q.visible().empty(), "a label is not kept after its source");
    }
    {
        // a text read a little differently keeps its translation until the new one is there; another text does not
        Presenter q;
        q.sameText = [](const std::string& a, const std::string& b) { return a.substr(0, 4) == b.substr(0, 4); };
        q.sync({src(1, "Good day")}, 800);
        q.ready(1, "Good day", "G1");
        q.sync({src(1, "Good days")}, 800);
        check(q.visible().size() == 1 && q.visible()[0].translation == "G1" && q.next() && q.next()->source == "Good days" && q.pendingBoxes().empty(), "steady: the translation stays while a new one is asked for");
        check(q.ready(1, "Good days", "G2") && q.visible()[0].translation == "G2" && !q.next(), "steady: then the new one takes its place");
        q.sync({src(1, "Bye")}, 800);
        check(q.visible().empty() && q.next().has_value(), "steady: another text takes the old translation down at once");
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    showAndHide();
    aliveBlocks();
    movingBlocksGoAtOnce();
    cameraTurns();
    sourceColour();
    closedWindowGoesAtOnce();
    blinks();
    staysGone();
    movingAndChanging();
    overlapping();
    partlyOverlapping();
    limits();
    choosing();
    return failures ? 1 : 0;
}
