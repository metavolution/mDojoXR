#pragma once

// Compatibility forwarder. Experimental split these frame value contracts
// into their own header; production keeps ONE definition of
// FrameViewNames, FrameViewResources, FrameSceneColorObservation, FrameFogVolumeObservation, FrameViewContext
// in mgfx/FrameRenderTypes.h (single source of truth, no ODR duplicates).
#include "mgfx/FrameRenderTypes.h"
