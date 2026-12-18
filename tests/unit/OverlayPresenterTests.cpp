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
    showAndHide();
    movingAndChanging();
    overlapping();
    limits();
    choosing();
    return failures ? 1 : 0;
}
