#pragma once

namespace lumen {

// Opens a short-lived Wayland connection and checks whether the compositor
// advertises zwlr_layer_shell_v1. Does not create any surfaces or change state.
bool waylandSupportsLayerShell();

} // namespace lumen
