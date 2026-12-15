#pragma once

// Composition header for entry points that coordinate several subsystems.
#include "runtime/runtime_state.h"
#include "session_abi.h"
#include "audio/audio_bindings.h"
#include "engine_types.h"
#include "presentation/renderers/gdi_presenter.h"
#include "host/host_hooks.h"
#include "input/input_state.h"
#include "sessions/layer_state.h"
#include "world/map_state.h"
#include "sessions/options_state.h"
#include "runtime/perf_telemetry.h"
#include "session_slots.h"
#include "sessions/session_state.h"
#include "sessions/ui_state.h"
#include "presentation/view_state.h"
#include "presentation/window_reveal.h"
#include "world/world_state.h"
#include <client_symbols_generated.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
