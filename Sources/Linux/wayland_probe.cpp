#include "wayland_probe.h"

#include <QString>
#include <QtGlobal>

#ifdef LUMEN_HAVE_WAYLAND
#include <wayland-client.h>

#include <cstring>
#endif

namespace lumen {

bool waylandSupportsLayerShell()
{
#ifdef LUMEN_HAVE_WAYLAND
    if (qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")
        && qEnvironmentVariable("XDG_SESSION_TYPE").compare(QStringLiteral("wayland"), Qt::CaseInsensitive) != 0) {
        return false;
    }
    wl_display *display = wl_display_connect(nullptr);
    if (!display) return false;
    wl_registry *registry = wl_display_get_registry(display);
    if (!registry) {
        wl_display_disconnect(display);
        return false;
    }
    struct Probe {
        bool found = false;
    } probe;
    const wl_registry_listener listener = {
        [](void *data, wl_registry *, uint32_t, const char *interface, uint32_t) {
            if (std::strcmp(interface, "zwlr_layer_shell_v1") == 0) {
                static_cast<Probe *>(data)->found = true;
            }
        },
        [](void *, wl_registry *, uint32_t) {},
    };
    wl_registry_add_listener(registry, &listener, &probe);
    wl_display_roundtrip(display);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);
    return probe.found;
#else
    return false;
#endif
}

} // namespace lumen
