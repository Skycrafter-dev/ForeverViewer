#ifndef FOREVERVALIDATOR_REPLAY_INPUT_CLOCK_H
#define FOREVERVALIDATOR_REPLAY_INPUT_CLOCK_H

#include <vector>

#include "format/replay/replay_input_timeline.h"

namespace ReplayInputClock {

bool NormalizeStoredEvents(
        std::vector<ReplayInputEvent> *events,
        const ReplayInputMetadata &metadata,
        ReplayInputProvenance *provenance);

} // namespace ReplayInputClock

#endif
