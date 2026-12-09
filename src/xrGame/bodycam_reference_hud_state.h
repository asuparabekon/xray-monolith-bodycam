#pragma once
// Engine-side (uses engine types): kept out of bodycam_reference_host.h, which portable
// translation units also include.
#include "bodycam_reference_host.h"
#include <string>

namespace BodycamReference
{
// player_hud's Reference binding: the host it owns and the weapon calibration it last applied.
struct HudReferenceState
{
	std::unique_ptr<EngineCharacterHost> host;
	CActor* actor = nullptr;
	u16 actor_id = u16(-1);
	bool profileAttempted = false;
	// The mode request under which a Reference frame failed; Reference starts again on the next request.
	std::optional<std::uint64_t> failedRequest;
	Fmatrix engineAdsSampleGun;
	std::string engineAdsSampleMotion, poseAimMotion;
	// The aimed-idle motion resolved for adsMotionAlias on adsMotionModel (resolving searches every motion set of the
	// hands); cleared on unbind, which also runs before the hands model is replaced.
	const void* adsMotionModel = nullptr;
	shared_str adsMotionAlias;
	std::string adsMotion;
	Fmatrix lastAim, lastCanted;
};
}
