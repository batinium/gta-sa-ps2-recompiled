#include "game/sa_schoolflight_failure.h"

#include <cassert>
#include <cstdio>

using namespace gtasa::timing::schoolflight;

int main()
{
    const uint8_t reset[] = {6, 0, 3, 173, 0, 4, 0};
    const uint8_t failed[] = {6, 0, 3, 236, 0, 4, 1};
    const uint8_t wait[] = {1, 0, 3, 173, 0, 4, 0};
    assert(matchesAssignment(reset, 173, 0));
    assert(matchesAssignment(failed, 236, 1));
    assert(!matchesAssignment(reset, 174, 0));
    assert(!matchesAssignment(failed, 236, 0));
    assert(!matchesAssignment(wait, 173, 0));

    constexpr uint64_t failureNs = 2000000000ull;
    constexpr uint64_t scoreScreenNs = failureNs + 65000000000ull;
    Failure event{};
    event.school = {failureNs, 17916, 0, 0, 0, 0.0f, -21.0f, "before_fail_reverse"};
    event.firstRing = 1;
    event.flight.ms = 12345;
    event.flight.lx = 127;
    event.flight.cross = 255;
    event.flight.rightZ = -0.45f;
    event.model = 513;
    event.aircraft = true;

    LastFailure disabled(false);
    disabled.retain(event);
    assert(!disabled.enabled() && !disabled.view(failureNs));

    LastFailure slot(true);
    assert(slot.enabled() && !slot.view(failureNs));
    slot.retain(event);
    event.flight.lx = 0;
    assert(!slot.view(failureNs - 1));
    const auto kept = slot.view(scoreScreenNs);
    assert(kept && kept->ageNs == 65000000000ull);
    assert(kept->failure.firstRing == 1 && kept->failure.school.phase == 0);
    assert(kept->failure.school.pc == 17916 && kept->failure.school.reverse == -21.0f);
    assert(kept->failure.flight.lx == 127 && kept->failure.flight.cross == 255);
    assert(kept->failure.flight.rightZ == -0.45f && kept->failure.flight.ms == 12345);

    slot.reset();
    assert(!slot.view(scoreScreenNs));
    event.school.ns = scoreScreenNs + 1;
    slot.retain(event);
    const auto retry = slot.view(scoreScreenNs + 1);
    assert(retry && retry->ageNs == 0 && retry->failure.flight.lx == 0);
    std::puts("Barrel Roll failure snapshot: assignment, disabled mode, retention, age and retry reset passed");
}
