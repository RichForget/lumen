#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "display_wayland.h"

#include "display_hyprland.h"
#include "protocol/wlr-gamma-control-client-protocol.h"

#include <QObject>
#include <QSocketNotifier>
#include <QStringList>

#include <wayland-client.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

namespace lumen {

namespace {

struct Output {
    uint32_t globalName = 0;
    wl_output *output = nullptr;
    uint32_t version = 1;
    QString name;
    bool done = false;
    zwlr_gamma_control_v1 *control = nullptr;
    uint32_t gammaSize = 0;
    bool failed = false;
    quint64 *revision = nullptr;
};

int createAnonymousFd()
{
    int fd = ::memfd_create("lumen-gamma", MFD_CLOEXEC);
    if (fd >= 0) return fd;
    char path[] = "/tmp/lumen-gamma-XXXXXX";
    fd = ::mkstemp(path);
    if (fd >= 0) {
        ::unlink(path);
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    return fd;
}

} // namespace

struct WaylandGammaBackend::Impl {
    wl_display *display = nullptr;
    wl_registry *registry = nullptr;
    zwlr_gamma_control_manager_v1 *manager = nullptr;
    std::map<uint32_t, std::unique_ptr<Output>> outputs;
    std::unique_ptr<QSocketNotifier> notifier;
    quint64 revision = 0;
    bool attempted = false;
    bool ready = false;
    bool applied = false;
    QString errorMessage;

    ~Impl() { cleanup(); }

    bool init();
    void cleanup();
    void destroyControl(Output &output);
    void onReadable();
    bool failConnection(QString *error, const QString &message);
    bool readAvailable(QString *error);

    QString description() const
    {
        if (ready) return QStringLiteral("zwlr_gamma_control_unstable_v1");
        return errorMessage.isEmpty() ? QStringLiteral("not connected") : errorMessage;
    }

    bool ensureInitialized()
    {
        if (!attempted) init();
        return ready;
    }

    void fail(const QString &message)
    {
        ready = false;
        errorMessage = message;
        if (notifier) notifier->setEnabled(false);
    }

    bool flushRoundtrip(QString *error)
    {
        if (!display) {
            if (error) *error = QStringLiteral("Wayland display is not connected");
            return false;
        }
        if (wl_display_roundtrip(display) < 0) {
            const QString message = QStringLiteral("Wayland connection lost: %1").arg(QString::fromLocal8Bit(std::strerror(errno)));
            fail(message);
            if (error) *error = message;
            return false;
        }
        return true;
    }

    bool ensureControls(QString *error);
    bool setRamps(Output &output, const QVector<quint16> &red, const QVector<quint16> &green,
                  const QVector<quint16> &blue, std::vector<int> &pendingFds, QString *error);
    bool restoreInternal(QString *error);
};

namespace {

void outputGeometry(void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *, int32_t)
{
}

void outputMode(void *, wl_output *, uint32_t, int32_t, int32_t, int32_t)
{
}

void outputDone(void *data, wl_output *)
{
    static_cast<Output *>(data)->done = true;
}

void outputScale(void *, wl_output *, int32_t)
{
}

void outputName(void *data, wl_output *, const char *name)
{
    if (name && *name) static_cast<Output *>(data)->name = QString::fromUtf8(name);
}

void outputDescription(void *, wl_output *, const char *)
{
}

const wl_output_listener kOutputListener{
    outputGeometry,
    outputMode,
    outputDone,
    outputScale,
    outputName,
    outputDescription,
};

void gammaSize(void *data, zwlr_gamma_control_v1 *, uint32_t size)
{
    static_cast<Output *>(data)->gammaSize = size;
}

void gammaFailed(void *data, zwlr_gamma_control_v1 *)
{
    Output *output = static_cast<Output *>(data);
    output->failed = true;
    if (output->revision) ++*output->revision;
}

const zwlr_gamma_control_v1_listener kGammaListener{
    gammaSize,
    gammaFailed,
};

void registryGlobal(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    auto *impl = static_cast<WaylandGammaBackend::Impl *>(data);
    if (std::strcmp(interface, wl_output_interface.name) == 0) {
        auto output = std::make_unique<Output>();
        output->globalName = name;
        output->version = std::min(version, 4u);
        output->name = QStringLiteral("output-%1").arg(name);
        output->revision = &impl->revision;
        output->output = static_cast<wl_output *>(
            wl_registry_bind(registry, name, &wl_output_interface, output->version));
        if (!output->output) return;
        wl_output_add_listener(output->output, &kOutputListener, output.get());
        ++impl->revision;
        impl->outputs.emplace(name, std::move(output));
    } else if (std::strcmp(interface, zwlr_gamma_control_manager_v1_interface.name) == 0 && !impl->manager) {
        impl->manager = static_cast<zwlr_gamma_control_manager_v1 *>(
            wl_registry_bind(registry, name, &zwlr_gamma_control_manager_v1_interface, 1));
    }
}

void registryGlobalRemove(void *data, wl_registry *, uint32_t name)
{
    auto *impl = static_cast<WaylandGammaBackend::Impl *>(data);
    auto it = impl->outputs.find(name);
    if (it == impl->outputs.end()) return;
    ++impl->revision;
    Output &output = *it->second;
    if (output.control) {
        zwlr_gamma_control_v1_destroy(output.control);
        output.control = nullptr;
    }
    if (output.output) {
        if (wl_output_get_version(output.output) >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
            wl_output_release(output.output);
        } else {
            wl_output_destroy(output.output);
        }
        output.output = nullptr;
    }
    impl->outputs.erase(it);
}

const wl_registry_listener kRegistryListener{
    registryGlobal,
    registryGlobalRemove,
};

} // namespace

void WaylandGammaBackend::Impl::destroyControl(Output &output)
{
    if (output.control) {
        zwlr_gamma_control_v1_destroy(output.control);
        output.control = nullptr;
    }
    output.gammaSize = 0;
    output.failed = false;
}

void WaylandGammaBackend::Impl::onReadable()
{
    QString error;
    readAvailable(&error);
}

bool WaylandGammaBackend::Impl::failConnection(QString *error, const QString &message)
{
    if (ready) ++revision;
    fail(message);
    if (error) *error = message;
    return false;
}

bool WaylandGammaBackend::Impl::readAvailable(QString *error)
{
    if (!display) {
        const QString message = QStringLiteral("Wayland display is not connected");
        if (error) *error = message;
        return false;
    }
    if (wl_display_dispatch_pending(display) < 0) {
        return failConnection(error, QStringLiteral("Wayland event dispatch failed: %1")
                                         .arg(QString::fromLocal8Bit(std::strerror(errno))));
    }
    if (wl_display_flush(display) < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        return failConnection(error, QStringLiteral("Wayland flush failed: %1")
                                         .arg(QString::fromLocal8Bit(std::strerror(errno))));
    }
    pollfd descriptor{wl_display_get_fd(display), POLLIN, 0};
    const int pollResult = ::poll(&descriptor, 1, 0);
    if (pollResult < 0) {
        if (errno == EINTR) return true;
        return failConnection(error, QStringLiteral("Wayland poll failed: %1")
                                         .arg(QString::fromLocal8Bit(std::strerror(errno))));
    }
    if (pollResult == 0) return true;
    if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        return failConnection(error, QStringLiteral("Wayland connection closed"));
    }
    if (!(descriptor.revents & POLLIN)) return true;
    while (wl_display_prepare_read(display) != 0) {
        if (wl_display_dispatch_pending(display) < 0) {
            return failConnection(error, QStringLiteral("Wayland event dispatch failed: %1")
                                             .arg(QString::fromLocal8Bit(std::strerror(errno))));
        }
    }
    if (wl_display_flush(display) < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        wl_display_cancel_read(display);
        return failConnection(error, QStringLiteral("Wayland flush failed: %1")
                                         .arg(QString::fromLocal8Bit(std::strerror(errno))));
    }
    if (wl_display_read_events(display) < 0) {
        return failConnection(error, QStringLiteral("Wayland read failed: %1")
                                         .arg(QString::fromLocal8Bit(std::strerror(errno))));
    }
    if (wl_display_dispatch_pending(display) < 0) {
        return failConnection(error, QStringLiteral("Wayland event dispatch failed: %1")
                                         .arg(QString::fromLocal8Bit(std::strerror(errno))));
    }
    // Event handlers (for example registryGlobal binding a new wl_output)
    // queue requests; flush them so the compositor sends the follow-up events.
    if (wl_display_flush(display) < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        return failConnection(error, QStringLiteral("Wayland flush failed: %1")
                                         .arg(QString::fromLocal8Bit(std::strerror(errno))));
    }
    return true;
}

bool WaylandGammaBackend::Impl::init()
{
    attempted = true;
    ready = false;
    errorMessage.clear();

    display = wl_display_connect(nullptr);
    if (!display) {
        errorMessage = QStringLiteral("cannot connect to the Wayland display (%1)").arg(QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    notifier = std::make_unique<QSocketNotifier>(wl_display_get_fd(display), QSocketNotifier::Read);
    QObject::connect(notifier.get(), &QSocketNotifier::activated, notifier.get(), [this] { onReadable(); });
    registry = wl_display_get_registry(display);
    if (!registry) {
        cleanup();
        errorMessage = QStringLiteral("cannot create a Wayland registry");
        return false;
    }
    wl_registry_add_listener(registry, &kRegistryListener, this);

    if (wl_display_roundtrip(display) < 0) {
        cleanup();
        errorMessage = QStringLiteral("Wayland registry roundtrip failed");
        return false;
    }
    if (!manager) {
        cleanup();
        errorMessage = QStringLiteral("compositor does not expose zwlr_gamma_control_manager_v1");
        return false;
    }
    // Second roundtrip delivers wl_output name/mode/done events for outputs
    // bound while dispatching the registry globals.
    if (wl_display_roundtrip(display) < 0) {
        cleanup();
        errorMessage = QStringLiteral("Wayland output enumeration failed");
        return false;
    }
    if (outputs.empty()) {
        cleanup();
        errorMessage = QStringLiteral("compositor reports no outputs");
        return false;
    }
    ready = true;
    return true;
}

void WaylandGammaBackend::Impl::cleanup()
{
    notifier.reset();
    for (auto &entry : outputs) {
        Output &output = *entry.second;
        if (output.control) zwlr_gamma_control_v1_destroy(output.control);
        if (output.output) {
            if (wl_output_get_version(output.output) >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
                wl_output_release(output.output);
            } else {
                wl_output_destroy(output.output);
            }
        }
        output.control = nullptr;
        output.output = nullptr;
    }
    outputs.clear();
    if (manager) {
        zwlr_gamma_control_manager_v1_destroy(manager);
        manager = nullptr;
    }
    if (registry) {
        wl_registry_destroy(registry);
        registry = nullptr;
    }
    if (display) {
        wl_display_flush(display);
        wl_display_disconnect(display);
        display = nullptr;
    }
    applied = false;
    ready = false;
}

bool WaylandGammaBackend::Impl::ensureControls(QString *error)
{
    if (!ensureInitialized()) {
        if (error) *error = description();
        return false;
    }
    if (!readAvailable(error)) {
        if (error && error->isEmpty()) *error = description();
        return false;
    }
    if (outputs.empty()) {
        if (error) *error = QStringLiteral("compositor reports no outputs");
        return false;
    }
    // A control object that received "failed" is dead. Destroy it and request a
    // fresh one once per output. Outputs also get a fresh control after restore.
    for (int attempt = 0; attempt < 2; ++attempt) {
        bool createdAny = false;
        for (auto &entry : outputs) {
            Output &output = *entry.second;
            if (output.failed && output.control) {
                destroyControl(output);
            }
            if (!output.control && output.output) {
                output.control = zwlr_gamma_control_manager_v1_get_gamma_control(manager, output.output);
                output.gammaSize = 0;
                output.failed = false;
                if (output.control) {
                    zwlr_gamma_control_v1_add_listener(output.control, &kGammaListener, &output);
                    createdAny = true;
                }
            }
        }
        if (!createdAny) break;
        if (!flushRoundtrip(error)) return false;
    }
    for (const auto &entry : outputs) {
        const Output &output = *entry.second;
        if (!output.control || output.failed || output.gammaSize == 0) {
            const QString message = QStringLiteral("compositor rejected the gamma control for %1").arg(output.name);
            if (error) *error = message;
            return false;
        }
    }
    return !outputs.empty();
}

bool WaylandGammaBackend::Impl::setRamps(Output &output, const QVector<quint16> &red,
                                         const QVector<quint16> &green, const QVector<quint16> &blue,
                                         std::vector<int> &pendingFds, QString *error)
{
    const int size = static_cast<int>(output.gammaSize);
    if (size <= 0 || red.size() != size || green.size() != size || blue.size() != size) {
        if (error) *error = QStringLiteral("gamma ramp size mismatch for %1").arg(output.name);
        return false;
    }
    const size_t bytesPerChannel = static_cast<size_t>(size) * sizeof(quint16);
    const size_t totalBytes = bytesPerChannel * 3;
    const int fd = createAnonymousFd();
    if (fd < 0) {
        if (error) {
            *error = QStringLiteral("cannot allocate gamma buffer: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        return false;
    }
    if (::ftruncate(fd, static_cast<off_t>(totalBytes)) != 0) {
        if (error) {
            *error = QStringLiteral("cannot size gamma buffer: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        ::close(fd);
        return false;
    }
    void *mapping = ::mmap(nullptr, totalBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        if (error) {
            *error = QStringLiteral("cannot map gamma buffer: %1")
                         .arg(QString::fromLocal8Bit(std::strerror(errno)));
        }
        ::close(fd);
        return false;
    }
    auto *destination = static_cast<quint16 *>(mapping);
    std::memcpy(destination, red.constData(), bytesPerChannel);
    std::memcpy(destination + size, green.constData(), bytesPerChannel);
    std::memcpy(destination + size * 2, blue.constData(), bytesPerChannel);
    ::munmap(mapping, totalBytes);
    ::lseek(fd, 0, SEEK_SET);

    zwlr_gamma_control_v1_set_gamma(output.control, fd);
    pendingFds.push_back(fd);
    return true;
}

bool WaylandGammaBackend::Impl::restoreInternal(QString *error)
{
    if (!display || !ready) {
        for (auto &entry : outputs) destroyControl(*entry.second);
        applied = false;
        return true;
    }
    std::vector<int> pendingFds;
    bool wroteIdentity = false;
    if (applied) {
        for (auto &entry : outputs) {
            Output &output = *entry.second;
            if (!output.control || output.failed || output.gammaSize == 0) continue;
            const QVector<quint16> identity = identityRamp(static_cast<int>(output.gammaSize));
            QString rampError;
            if (setRamps(output, identity, identity, identity, pendingFds, &rampError)) {
                wroteIdentity = true;
            } else if (error) {
                *error = rampError;
            }
        }
    }
    bool ok = true;
    if (wroteIdentity) {
        ok = flushRoundtrip(error);
        if (!ok && error && error->isEmpty()) *error = QStringLiteral("failed to restore the gamma ramp");
        for (auto &entry : outputs) {
            if (entry.second->failed) ok = false;
        }
    }
    for (int fd : pendingFds) ::close(fd);
    // Destroying a valid control makes the compositor restore the table that
    // was active before Lumen acquired the output.
    for (auto &entry : outputs) destroyControl(*entry.second);
    if (display && ok) wl_display_flush(display);
    applied = false;
    return ok;
}

WaylandGammaBackend::WaylandGammaBackend()
    : d(std::make_unique<Impl>())
{
    d->ensureInitialized();
}

WaylandGammaBackend::~WaylandGammaBackend()
{
    if (d->display && d->ready) {
        // Closing our connection restores every gamma table we changed. Flush
        // explicit destroys first so the compositor sees an orderly teardown.
        for (auto &entry : d->outputs) {
            if (entry.second->control) {
                zwlr_gamma_control_v1_destroy(entry.second->control);
                entry.second->control = nullptr;
            }
        }
        wl_display_flush(d->display);
    }
    d->cleanup();
}

QString WaylandGammaBackend::id() const
{
    return QStringLiteral("wayland-gamma");
}

QString WaylandGammaBackend::description() const
{
    return d->description();
}

bool WaylandGammaBackend::isAvailable() const
{
    return d->ensureInitialized() && !d->outputs.empty() && d->manager;
}

QVector<DisplayOutput> WaylandGammaBackend::outputs() const
{
    QVector<DisplayOutput> result;
    if (!d->ensureInitialized()) return result;
    for (const auto &entry : d->outputs) {
        const Output &output = *entry.second;
        if (!output.done && output.version >= WL_OUTPUT_DONE_SINCE_VERSION) continue;
        result.append(DisplayOutput{output.name, static_cast<int>(output.gammaSize)});
    }
    std::sort(result.begin(), result.end(), [](const DisplayOutput &a, const DisplayOutput &b) {
        return a.name < b.name;
    });
    return result;
}

bool WaylandGammaBackend::recoverOriginals(QString *)
{
    // The protocol only allows writing ramps. Compositors reset gamma when the
    // client disconnects, so a crashed Lumen cannot leave a stale table behind.
    return true;
}

bool WaylandGammaBackend::probeControls(QString *error)
{
    if (error) error->clear();
    return d->ensureControls(error);
}

std::unique_ptr<DisplayBackend> WaylandGammaBackend::fallbackBackend(QString *reason)
{
    auto fallback = std::make_unique<HyprlandShaderBackend>();
    if (fallback->isAvailable()) return fallback;
    if (reason) *reason = fallback->description();
    return nullptr;
}

bool WaylandGammaBackend::apply(const TransferTable &table, QString *error, bool grayscale)
{
    Q_UNUSED(grayscale)
    if (error) error->clear();
    if (!d->ensureControls(error)) return false;

    std::vector<int> pendingFds;
    for (auto &entry : d->outputs) {
        Output &output = *entry.second;
        const int size = static_cast<int>(output.gammaSize);
        const QVector<quint16> red = sampleRamp(table.red, size);
        const QVector<quint16> green = sampleRamp(table.green, size);
        const QVector<quint16> blue = sampleRamp(table.blue, size);
        if (!d->setRamps(output, red, green, blue, pendingFds, error)) {
            // Earlier outputs may already have a set_gamma request queued with an
            // fd. Flush those requests before closing any descriptors.
            if (!pendingFds.empty()) {
                d->flushRoundtrip(nullptr);
                d->applied = true;
            }
            for (int fd : pendingFds) ::close(fd);
            return false;
        }
    }
    const bool ok = d->flushRoundtrip(error);
    for (int fd : pendingFds) ::close(fd);
    if (!ok) {
        d->applied = false;
        return false;
    }
    bool anyFailed = false;
    for (const auto &entry : d->outputs) {
        if (entry.second->failed) anyFailed = true;
    }
    if (anyFailed) {
        if (error) *error = QStringLiteral("the compositor rejected a gamma table update");
        d->applied = true;
        return false;
    }
    d->applied = true;
    return true;
}

bool WaylandGammaBackend::restore(QString *error)
{
    if (error) error->clear();
    return d->restoreInternal(error);
}

quint64 WaylandGammaBackend::configurationRevision() const
{
    return d->revision;
}

void WaylandGammaBackend::flushEvents()
{
    if (!d->display || !d->ready) return;
    QString error;
    d->readAvailable(&error);
}

} // namespace lumen
