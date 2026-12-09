// Implementation objects. COM interface wrappers (one per interface version)
// live in wrappers.h and forward to these.
#pragma once
#ifdef DD2D9_HOST_TEST
#include <host_objects.h>
#else
#include "common.h"
#include "gpu.h"
#include "overlay.h"
#include "presenter.h"

#include "surfaceobject.h"

// The DirectDraw object (after the Presenter its inline functions call).
#include "ddobject.h"
#endif
