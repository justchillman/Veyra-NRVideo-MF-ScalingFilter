#pragma once
#include "veyra/pipeline/FramePacket.h"

namespace veyra::pipeline {
// A source's UI mode is not authoritative: check the actual frame kind.
constexpr bool captureDebandEligible(bool enabled, SourceKind kind, bool inputHdr, bool hdrWorking) {
    return enabled && kind == SourceKind::CaptureCard && !inputHdr && !hdrWorking;
}
// Do not reuse a cached NR residual across a change to its input.
constexpr bool captureDebandAllowsPausedReuse(bool active, bool transition) {
    return !active && !transition;
}
}
