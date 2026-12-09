#pragma once

class IBlender;
// Process-lifetime shader recipe; resource ownership stays with CRenderTarget.
IBlender& tube_illumination_blender();
