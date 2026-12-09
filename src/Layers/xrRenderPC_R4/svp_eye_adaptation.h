#pragma once

// The main view's eye adaptation on the CPU: the exposure the luminance pass wrote, read back a few frames
// late through a small staging ring (adaptation moves over seconds), as the scene luminance the eye is
// adapted to, in the units the luminance pass measures.
namespace SvpEyeAdaptation
{
void Capture(ID3DTexture2D* exposure); // the main view's exposure, once per frame after its luminance pass
float AdaptedLuminance(); // below zero until the first readback
// Between the game's luminance and cd/m2. The game's exposure spans far less than real light, so the two
// are matched at two anchors measured in GAMMA with Atmospherics 2.69: clear noon (0.28) as an overcast day,
// 2500 cd/m2, and a clear 1 AM (0.044) as moonlight, 0.25 cd/m2.
float ToCandela(float luminance);
float FromCandela(float candela);
void Release();
}
