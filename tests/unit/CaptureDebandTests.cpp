#include "veyra/pipeline/CaptureDeband.h"
#include <cstdlib>
#define CHECK(x) do { if (!(x)) return EXIT_FAILURE; } while (false)

int main() {
    using namespace veyra::pipeline;
    constexpr SourceKind kinds[] = {SourceKind::Unknown, SourceKind::File, SourceKind::CaptureCard,
        SourceKind::RemotePlay, SourceKind::Image, SourceKind::TestPattern,
        SourceKind::ScreenCapture, SourceKind::Moonlight, SourceKind::Xbox};
    for (auto kind : kinds) {
        CHECK(!captureDebandEligible(false, kind, false, false));
        CHECK(captureDebandEligible(true, kind, false, false) == (kind == SourceKind::CaptureCard));
        CHECK(!captureDebandEligible(true, kind, true, false));
        CHECK(!captureDebandEligible(true, kind, false, true));
        CHECK(!captureDebandEligible(true, kind, true, true));
    }
    CHECK(!captureDebandEligible(true, static_cast<SourceKind>(255), false, false));
    for (auto kind : kinds) {
        const bool active=captureDebandEligible(true,kind,false,false);
        CHECK(captureDebandAllowsPausedReuse(active,false)==(kind!=SourceKind::CaptureCard));
        CHECK(!captureDebandAllowsPausedReuse(active,true));
    }
    CHECK(captureDebandAllowsPausedReuse(false,false));
    CHECK(!captureDebandAllowsPausedReuse(true,false));
}
