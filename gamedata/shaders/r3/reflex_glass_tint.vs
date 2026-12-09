#include "common.h"
#include "skin.h"
// reflex_glass_tint.ps reads only the position, so this needs no GAMMA Patch glass header.
float4 tint_main(v_model v) : SV_Position { return mul(m_WVP, v.P); }
#ifdef SKIN_NONE
float4 main(v_model v) : SV_Position { return tint_main(v); }
#endif
#ifdef SKIN_0
float4 main(v_model_skinned_0 v) : SV_Position { return tint_main(skinning_0(v)); }
#endif
#ifdef SKIN_1
float4 main(v_model_skinned_1 v) : SV_Position { return tint_main(skinning_1(v)); }
#endif
#ifdef SKIN_2
float4 main(v_model_skinned_2 v) : SV_Position { return tint_main(skinning_2(v)); }
#endif
#ifdef SKIN_3
float4 main(v_model_skinned_3 v) : SV_Position { return tint_main(skinning_3(v)); }
#endif
#ifdef SKIN_4
float4 main(v_model_skinned_4 v) : SV_Position { return tint_main(skinning_4(v)); }
#endif
