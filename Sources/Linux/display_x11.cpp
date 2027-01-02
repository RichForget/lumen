#include "display_x11.h"

#include "original_store.h"

#include <QMap>
#include <QSet>
#include <QStringList>

#include <algorithm>

#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>

namespace lumen {

namespace {

struct CrtcEntry {
    RRCrtc crtc = None;
    QString name;
    int gammaSize = 0;
};

} // namespace

struct X11GammaBackend::Impl {
    Display *display = nullptr;
    Window root = None;
    bool available = false;
    bool recovered = false;
    QString reason;
    QMap<QString, Lut> originals;

    ~Impl()
    {
        if (display) XCloseDisplay(display);
    }

    bool initialize()
    {
        display = XOpenDisplay(nullptr);
        if (!display) {
            reason = QStringLiteral("cannot open the X display");
            return false;
        }
        int eventBase = 0;
        int errorBase = 0;
        if (!XRRQueryExtension(display, &eventBase, &errorBase)) {
            reason = QStringLiteral("the X server has no RandR extension");
            return false;
        }
        int opcode = 0;
        int event = 0;
        int error = 0;
        if (XQueryExtension(display, "XWAYLAND", &opcode, &event, &error)) {
            reason = QStringLiteral("XWayland does not apply gamma ramps to Wayland outputs; use a compositor with wlr-gamma-control");
            return false;
        }
        root = DefaultRootWindow(display);
        const QVector<CrtcEntry> current = queryOutputs();
        if (current.isEmpty()) {
            reason = QStringLiteral("no connected RandR CRTC exposes a gamma ramp");
            return false;
        }
        available = true;
        reason = QStringLiteral("XRandR gamma ramps");
        return true;
    }

    QVector<CrtcEntry> queryOutputs() const
    {
        QVector<CrtcEntry> result;
        if (!display) return result;
        XRRScreenResources *resources = XRRGetScreenResourcesCurrent(display, root);
        if (!resources) return result;
        QSet<RRCrtc> seen;
        for (int i = 0; i < resources->noutput; ++i) {
            XRROutputInfo *outputInfo = XRRGetOutputInfo(display, resources, resources->outputs[i]);
            if (!outputInfo) continue;
            if (outputInfo->connection == RR_Connected && outputInfo->crtc != None && !seen.contains(outputInfo->crtc)) {
                const int size = XRRGetCrtcGammaSize(display, outputInfo->crtc);
                if (size > 0) {
                    QString name = QString::fromUtf8(outputInfo->name, outputInfo->nameLen).trimmed();
                    if (name.isEmpty()) name = QStringLiteral("crtc-%1").arg(static_cast<qulonglong>(outputInfo->crtc));
                    seen.insert(outputInfo->crtc);
                    result.append(CrtcEntry{outputInfo->crtc, name, size});
                }
            }
            XRRFreeOutputInfo(outputInfo);
        }
        XRRFreeScreenResources(resources);
        return result;
    }

    bool capture(const CrtcEntry &entry, Lut &out) const
    {
        XRRCrtcGamma *gamma = XRRGetCrtcGamma(display, entry.crtc);
        if (!gamma) return false;
        const int size = gamma->size;
        const bool valid = size > 0 && size <= 65536;
        if (valid) {
            out.size = size;
            out.red.resize(size);
            out.green.resize(size);
            out.blue.resize(size);
            for (int i = 0; i < size; ++i) {
                out.red[i] = gamma->red[i];
                out.green[i] = gamma->green[i];
                out.blue[i] = gamma->blue[i];
            }
        }
        XRRFreeGamma(gamma);
        return valid;
    }

    bool setLut(RRCrtc crtc, const Lut &lut) const
    {
        if (!lut.isValid()) return false;
        if (XRRGetCrtcGammaSize(display, crtc) != lut.size) return false;
        XRRCrtcGamma *gamma = XRRAllocGamma(lut.size);
        if (!gamma) return false;
        for (int i = 0; i < lut.size; ++i) {
            gamma->red[i] = lut.red[i];
            gamma->green[i] = lut.green[i];
            gamma->blue[i] = lut.blue[i];
        }
        XRRSetCrtcGamma(display, crtc, gamma);
        XRRFreeGamma(gamma);
        return true;
    }

    bool recoverOriginals(QString *error)
    {
        recovered = true;
        if (!available) return true;
        OriginalStore store = OriginalStore::forFile(QStringLiteral("original_gamma.json"));
        const QMap<QString, Lut> saved = store.load();
        if (saved.isEmpty()) {
            store.remove();
            return true;
        }
        QMap<QString, CrtcEntry> currentByName;
        for (const CrtcEntry &entry : queryOutputs()) currentByName.insert(entry.name, entry);
        bool allRestored = true;
        for (auto it = saved.constBegin(); it != saved.constEnd(); ++it) {
            const auto current = currentByName.constFind(it.key());
            if (current == currentByName.constEnd()) continue;
            if (current->gammaSize != it.value().size || !setLut(current->crtc, it.value())) {
                allRestored = false;
            }
        }
        XSync(display, False);
        // A stale file is never useful after a recovery attempt: any output we
        // could restore has been restored, and removed outputs have no ramp.
        store.remove();
        if (!allRestored && error) {
            *error = QStringLiteral("some saved display tables could not be restored");
        }
        originals.clear();
        return allRestored;
    }

    bool apply(const TransferTable &table, QString *error)
    {
        if (!available) {
            if (error) *error = reason;
            return false;
        }
        if (!recovered) recoverOriginals(nullptr);
        const QVector<CrtcEntry> current = queryOutputs();
        if (current.isEmpty()) {
            if (error) *error = QStringLiteral("no active display output is available");
            return false;
        }
        bool capturedAny = false;
        bool ok = true;
        QString failure;
        for (const CrtcEntry &entry : current) {
            if (originals.contains(entry.name) && originals.value(entry.name).size != entry.gammaSize) {
                // Mode switch replaced the ramp; the stale table belongs to the old mode.
                originals.remove(entry.name);
            }
            if (!originals.contains(entry.name)) {
                Lut lut;
                if (!capture(entry, lut)) {
                    ok = false;
                    failure = QStringLiteral("cannot read the original gamma table for %1").arg(entry.name);
                    continue;
                }
                originals.insert(entry.name, lut);
                capturedAny = true;
            }
            const Lut &original = originals[entry.name];
            Lut target;
            target.size = original.size;
            target.red = sampleRamp(table.red, original.size);
            target.green = sampleRamp(table.green, original.size);
            target.blue = sampleRamp(table.blue, original.size);
            if (!setLut(entry.crtc, target)) {
                ok = false;
                failure = QStringLiteral("cannot set the gamma table for %1").arg(entry.name);
            }
        }
        XSync(display, False);
        if (capturedAny) {
            const OriginalStore store = OriginalStore::forFile(QStringLiteral("original_gamma.json"));
            if (!store.save(originals)) {
                qWarning("Lumen: could not save original display tables for crash recovery");
            }
        }
        if (!ok && error) *error = failure;
        return ok;
    }

    bool restore(QString *error)
    {
        Q_UNUSED(error)
        if (!display) return true;
        const QVector<CrtcEntry> current = queryOutputs();
        QMap<QString, CrtcEntry> currentByName;
        for (const CrtcEntry &entry : current) currentByName.insert(entry.name, entry);
        for (auto it = originals.constBegin(); it != originals.constEnd(); ++it) {
            const auto entry = currentByName.constFind(it.key());
            if (entry == currentByName.constEnd()) continue;
            if (entry->gammaSize == it.value().size) setLut(entry->crtc, it.value());
        }
        XSync(display, False);
        originals.clear();
        OriginalStore::forFile(QStringLiteral("original_gamma.json")).remove();
        return true;
    }

    void flushEvents()
    {
        if (display) XSync(display, False);
    }
};

X11GammaBackend::X11GammaBackend()
    : d(std::make_unique<Impl>())
{
    d->initialize();
}

X11GammaBackend::~X11GammaBackend() = default;

QString X11GammaBackend::id() const
{
    return QStringLiteral("x11-randr");
}

QString X11GammaBackend::description() const
{
    return d->reason;
}

bool X11GammaBackend::isAvailable() const
{
    return d->available;
}

QVector<DisplayOutput> X11GammaBackend::outputs() const
{
    QVector<DisplayOutput> result;
    for (const CrtcEntry &entry : d->queryOutputs()) {
        result.append(DisplayOutput{entry.name, entry.gammaSize});
    }
    return result;
}

bool X11GammaBackend::recoverOriginals(QString *error)
{
    return d->recoverOriginals(error);
}

bool X11GammaBackend::apply(const TransferTable &table, QString *error, bool grayscale)
{
    Q_UNUSED(grayscale)
    if (error) error->clear();
    return d->apply(table, error);
}

bool X11GammaBackend::restore(QString *error)
{
    if (error) error->clear();
    return d->restore(error);
}

void X11GammaBackend::flushEvents()
{
    d->flushEvents();
}

} // namespace lumen
