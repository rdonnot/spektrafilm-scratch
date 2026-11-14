#pragma once
// SCRATCH SPA controls for spektrafilm: page layout, control ids, and the
// mapping from control values to spektrafilm::RenderParams. Mirrors the OFX
// plugin's parameter set and readParams() (core/reference_ofx/SpektraFilmPlugin.cpp).
//
// Control ids are "sf_" + the OFX parameter name (e.g. "sf_filmExposureEv");
// they are what the SCRATCH REST API shows and sets, so never rename them.

#include "SPA.h"
#include "SpaSuites.h"
#include "SpektraParameters.h"

namespace spektraspa {

struct ParamUi;   // owns the control handles; opaque to the plugin

// Builds every page and control (ACTION_INIT). `log` may be null.
ParamUi *CreateParamUi(SuiteCtrl *ctrl, SuiteLog *log);
void DestroyParamUi(ParamUi *ui);

// Current control values -> renderer parameters (ACTION_GFX_PROCESS).
spektrafilm::RenderParams ReadParams(ParamUi *ui, double time);

// ACTION_CTRL_UPDATE / ACTION_CTRL_CHANGE with the control that changed.
// Updates dependent visibility / enable state and handles buttons.
// Returns true when the change affects the rendered image.
bool OnControlChanged(ParamUi *ui, SpaCtrlHandle changed);

// Re-applies visibility / enable state from all current values (after project load).
void RefreshUiState(ParamUi *ui);

} // namespace spektraspa
