#pragma once
// F7 movement physics probe: one [F7-PHYS] log line per physics step of the actor's
// character controller while it moves or is airborne.
// Off unless the bodycam_movement_probe console command is 1: callers test g_enabled first.
class CPHSimpleCharacter;

namespace BodycamMovementProbe
{
extern int g_enabled;

// SafeAndLimitVelocity cut the speed this step (`position_reset`: the stock reset moved the body back to
// the safe position + v*dt on all axes). Recorded for the actor only; Reader::Step logs and clears it.
void Clamp(CPHSimpleCharacter& character, float speed, float limit, bool position_reset);

// A friend of CPHSimpleCharacter: reads the controller state after SafeAndLimitVelocity.
struct Reader
{
	static void Step(CPHSimpleCharacter& character);
};
} // namespace BodycamMovementProbe
