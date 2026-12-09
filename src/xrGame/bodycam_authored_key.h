#pragma once
// Motion key sampling lives in bodycam_reference_skeleton.cpp, which builds without the xrGame
// precompiled header: the renderer's AnimationKeyCalculate.h redefines DET from xrPhysics/MathUtils.h.
class IKinematicsAnimated;
class CBlend;
struct MotionID;

// A bone's model-space transform at one moment of a motion, read from the motion's keys without playing it.
Fmatrix BodycamAuthoredBoneTransform(IKinematicsAnimated* model, const MotionID& motion, const CBlend& moment, u16 bone);
