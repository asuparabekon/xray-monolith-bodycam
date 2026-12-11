#ifndef SCOPE_REFERENCE_METER_H
#define SCOPE_REFERENCE_METER_H

// The main view's exposure texture under its own name: the capture renders in the PiP target,
// whose s_tonemap is the PiP view's own.
Texture2D scope_reference_main_meter;

// The floor keeps the exposure positive.
float scope_reference_meter()
{
    return max(scope_reference_main_meter.Load(int3(0, 0, 0)).x, 1e-4);
}

#endif
