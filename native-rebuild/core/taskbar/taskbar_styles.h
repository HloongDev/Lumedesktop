#pragma once
#include "core/taskbar/taskbar_state.h"
#include "vendor/nlohmann/json.hpp"

namespace lume::taskbar {
// The settings page and recovery journal use the same bounded schema.
nlohmann::json EncodeStyles(const Styles&);
bool DecodeStyles(const nlohmann::json&, Styles&);
std::string TranslucentTBSettings(const Styles&, bool fullscreen);
}  // namespace lume::taskbar
