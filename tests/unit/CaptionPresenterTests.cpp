// When each on-screen line's translation is shown (CaptionPresenter.h): VI Translator's
// presenter tests (main.rs, presenter_tests), plus the cases Veyra adds.
#include "../../src/ui/CaptionPresenter.h"

#include <algorithm>
#include <cstdio>
#include <string>

using veyra::ui::CaptionPresenter;
using Act = CaptionPresenter<std::string>::Act;

namespace {
int failures = 0;
void check(bool passed, const char* name) {
    std::printf("%s %s\n", passed ? "PASS" : "FAIL", name);
    if (!passed) ++failures;
}

// VI Translator's tests have no minimum time on screen: 0 here keeps their numbers.
void viTranslatorCases() {
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "one", 600, 0);
        check(p.tick(600) == Act::Show && *p.shown() == "one", "translation shown when ready");
        p.ended(1, 3000); // the original was up 3 s
        check(p.tick(3100) == Act::None && p.tick(3590) == Act::None, "stays while it has not had the original's time");
        check(p.tick(3600) == Act::Hide && !p.shown(), "taken down as long after the original as it came after it");
    }
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "one", 800, 0);
        p.tick(800);
        p.ended(1, 2000);
        p.ready(2, 2000, "two", 2500, 0);
        check(p.tick(2500) == Act::None, "next line waits until the current one had its time");
        check(p.tick(2800) == Act::Show && *p.shown() == "two", "then switches without a gap");
    }
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "one", 500, 0);
        p.tick(500);
        p.ended(1, 1000);
        p.ready(2, 1000, "two", 3000, 0);
        check(p.tick(3000) == Act::Show && *p.shown() == "two", "next line switches at once when the current one had its time");
    }
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "one", 320000, 0);
        p.tick(320000);
        p.ended(1, 321000);
        p.ready(2, 321000, "two", 321000, 0);
        check(p.tick(323900) == Act::None, "a very late line stays at most the lag limit after its original");
        check(p.tick(324000) == Act::Show, "and does not hold up the next line");
    }
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "one", 500, 0);
        p.tick(500);
        p.ready(2, 900, "two", 900, 0);
        check(p.clear(2) && !p.shown(), "clearing takes the line down at once");
        check(p.tick(5000) == Act::None, "nothing left waiting after clearing");
        check(!p.ready(2, 900, "two", 5100, 0), "a translation of a cleared line is dropped");
        check(p.ready(3, 5200, "three", 5300, 0) && p.tick(5300) == Act::Show, "a line read after clearing is shown");
    }
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "one", 500, 0);
        check(p.tick(500) == Act::Show, "first line shown");
        p.ready(2, 60000, "two", 60000, 0); // no end told for line 1
        check(p.tick(60000) == Act::None, "a line whose end was never told keeps its own lag");
        check(p.tick(60600) == Act::Show && *p.shown() == "two", "then gives way to the next");
    }
}

void veyraCases() {
    {
        // The reported case: a CPU model needs 3 s, the line is up 2 s. Before, the
        // translation came after the line had gone and was never shown.
        CaptionPresenter<std::string> p;
        p.ended(1, 2000);
        check(p.ready(1, 0, "late", 3000), "a translation after its line left is still taken");
        check(p.tick(3000) == Act::Show && *p.shown() == "late", "and shown");
        check(p.tick(4400) == Act::None, "for at least the minimum time on screen");
        check(p.tick(5000) == Act::Hide, "then for as long as its line was up");
    }
    {
        CaptionPresenter<std::string> p;
        p.ended(1, 1000);
        check(!p.ready(1, 0, "stale", 16500), "a line that left long ago is dropped");
    }
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "one", 100);
        p.tick(100);
        p.ended(1, 300); // a short line
        check(p.tick(1000) == Act::None && p.tick(1600) == Act::Hide, "a short line stays long enough to read");
    }
    {
        // a dialogue faster than its translation: every line has its turn, in order, each a little shorter
        CaptionPresenter<std::string> p;
        for (uint64_t k = 1; k <= 5; ++k) p.expect(k, int64_t(k) * 300);
        for (uint64_t k = 1; k <= 5; ++k) p.ended(k, int64_t(k) * 300 + 300);
        check(p.ready(2, 600, "two", 1600) && p.tick(1700) == Act::None && !p.shown(), "a later line waits for the one before it");
        p.ready(1, 300, "one", 1800);
        check(p.tick(1800) == Act::Show && *p.shown() == "one", "then they come in order");
        p.ready(3, 900, "three", 1900); p.ready(4, 1200, "four", 2000); p.ready(5, 1500, "five", 2100);
        std::string seen = "one";
        int64_t last = 1800, shortest = 1 << 30;
        for (int64_t t = 1900; t < 12000; t += 100) if (p.tick(t) == Act::Show) { shortest = std::min(shortest, t - last); last = t; seen += " " + *p.shown(); }
        check(seen == "one two three four five", "and none is left out");
        check(shortest >= 600 && last < 6500 && !p.shown(), "each long enough to be seen, the delay does not grow, and the last one goes");
    }
    {
        CaptionPresenter<std::string> p;
        p.expect(1, 0); p.expect(2, 500);
        p.ready(2, 500, "two", 700);
        check(p.tick(800) == Act::None, "waiting for the first");
        p.forget(1);
        check(p.tick(900) == Act::Show && *p.shown() == "two", "a line whose translation failed does not hold up the next");
        p.expect(3, 1000);
        p.ready(4, 1500, "four", 1600);
        p.ended(2, 1000);
        check(p.tick(9000) == Act::Hide && p.tick(11100) == Act::Show && *p.shown() == "four", "nor one that never comes");
    }
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "Your", 100); p.tick(100);
        p.ended(1, 300); p.supersede(1);
        p.ready(2, 300, "Your patronage", 400);
        check(p.tick(400) == Act::Show && *p.shown() == "Your patronage", "a line that was typed out: the whole of it takes the place of its beginning at once");
        p.expect(3, 500); p.supersede(3);
        check(!p.ready(3, 500, "And", 600), "a beginning still being translated is not shown afterwards");
    }
    {
        CaptionPresenter<std::string> p;
        p.ready(1, 0, "one", 200);
        p.tick(200);
        check(p.tick(100000) == Act::None && *p.shown() == "one", "a line still on screen stays");
    }
}
}

int main() {
    viTranslatorCases();
    veyraCases();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "ALL PASSED", failures);
    return failures ? 1 : 0;
}
