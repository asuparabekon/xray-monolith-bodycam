#pragma once

XRCORE_API u32 getShaderSourceCrc32(const void* sourceData, u32 sourceSize, LPCSTR shaderPath);
// Forgets the include bytes read so far, so edited headers count again (r__shader_reload).
XRCORE_API void resetShaderSourceIncludes();
