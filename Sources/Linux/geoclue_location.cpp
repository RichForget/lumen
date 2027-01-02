#include "geoclue_location.h"

#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusVariant>
#include <QVariant>

#include <cmath>

namespace lumen {

namespace {
const QString kService = QStringLiteral("org.freedesktop.GeoClue2");
const QString kManagerPath = QStringLiteral("/org/freedesktop/GeoClue2/Manager");
const QString kManagerInterface = QStringLiteral("org.freedesktop.GeoClue2.Manager");
const QString kClientInterface = QStringLiteral("org.freedesktop.GeoClue2.Client");
const QString kLocationInterface = QStringLiteral("org.freedesktop.GeoClue2.Location");
const QString kPropertiesInterface = QStringLiteral("org.freedesktop.DBus.Properties");
// GClueAccuracyLevel::CITY = 4 (COUNTRY = 1, STREET = 8). GeoClue2 is a
// system-bus service; the session bus never owns org.freedesktop.GeoClue2.
constexpr uint kCityAccuracyLevel = 4;
} // namespace

GeoClueLocation::GeoClueLocation(QObject *parent)
    : QObject(parent)
    , m_bus(QDBusConnection::systemBus())
{
}

GeoClueLocation::~GeoClueLocation()
{
    if (m_requesting) {
        m_stopping = true;
        stopClient();
    }
}

void GeoClueLocation::request()
{
    if (m_requesting) return;
    if (!m_bus.isConnected()) {
        emit failed(QStringLiteral("no D-Bus system bus for GeoClue"));
        return;
    }
    m_requesting = true;
    m_stopping = false;
    m_clientPath.clear();

    QDBusMessage message = QDBusMessage::createMethodCall(
        kService, kManagerPath, kManagerInterface, QStringLiteral("GetClient"));
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, &GeoClueLocation::onClientReply);
}

void GeoClueLocation::onClientReply(QDBusPendingCallWatcher *watcher)
{
    watcher->deleteLater();
    if (watcher->isError()) {
        fail(QStringLiteral("GeoClue GetClient failed: %1").arg(watcher->error().message()));
        return;
    }
    const QList<QVariant> arguments = watcher->reply().arguments();
    if (arguments.isEmpty()) {
        fail(QStringLiteral("GeoClue returned no client path"));
        return;
    }
    m_clientPath = arguments.constFirst().value<QDBusObjectPath>().path();
    if (m_clientPath.isEmpty()) {
        fail(QStringLiteral("GeoClue returned an empty client path"));
        return;
    }
    if (!setClientProperty(QStringLiteral("DesktopId"), QStringLiteral("lumen"))) {
        fail(QStringLiteral("GeoClue rejected the DesktopId property"));
        return;
    }
    if (!setClientProperty(QStringLiteral("RequestedAccuracyLevel"), kCityAccuracyLevel)) {
        fail(QStringLiteral("GeoClue rejected the accuracy property"));
        return;
    }
    m_signalConnected = m_bus.connect(
        kService, m_clientPath, kClientInterface, QStringLiteral("LocationUpdated"),
        this, SLOT(onLocationUpdated(QDBusObjectPath,QDBusObjectPath)));
    if (!m_signalConnected) {
        fail(QStringLiteral("could not subscribe to GeoClue location updates"));
        return;
    }
    QDBusMessage start = QDBusMessage::createMethodCall(
        kService, m_clientPath, kClientInterface, QStringLiteral("Start"));
    auto *startWatcher = new QDBusPendingCallWatcher(m_bus.asyncCall(start, 30000), this);
    connect(startWatcher, &QDBusPendingCallWatcher::finished, this, &GeoClueLocation::onStartReply);
}

bool GeoClueLocation::setClientProperty(const QString &name, const QVariant &value)
{
    QDBusMessage message = QDBusMessage::createMethodCall(
        kService, m_clientPath, kPropertiesInterface, QStringLiteral("Set"));
    message << kClientInterface << name << QVariant::fromValue(QDBusVariant(value));
    const QDBusMessage reply = m_bus.call(message, QDBus::Block, 3000);
    return reply.type() == QDBusMessage::ReplyMessage;
}

void GeoClueLocation::onStartReply(QDBusPendingCallWatcher *watcher)
{
    watcher->deleteLater();
    if (watcher->isError()) {
        fail(QStringLiteral("GeoClue Start failed: %1").arg(watcher->error().message()));
    }
}

void GeoClueLocation::onLocationUpdated(const QDBusObjectPath &oldPath, const QDBusObjectPath &newPath)
{
    Q_UNUSED(oldPath)
    if (!m_requesting || m_stopping || newPath.path().isEmpty() || newPath.path() == QLatin1String("/")) return;

    auto readProperty = [&](const QString &name, double &out) -> bool {
        QDBusMessage message = QDBusMessage::createMethodCall(
            kService, newPath.path(), kPropertiesInterface, QStringLiteral("Get"));
        message << kLocationInterface << name;
        const QDBusMessage reply = m_bus.call(message, QDBus::Block, 1500);
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) return false;
        out = reply.arguments().constFirst().value<QDBusVariant>().variant().toDouble();
        return true;
    };
    double latitude = 0.0;
    double longitude = 0.0;
    const bool ok = readProperty(QStringLiteral("Latitude"), latitude)
        && readProperty(QStringLiteral("Longitude"), longitude)
        && std::isfinite(latitude) && std::isfinite(longitude)
        && latitude >= -90.0 && latitude <= 90.0
        && longitude >= -180.0 && longitude <= 180.0;
    const double resultLatitude = latitude;
    const double resultLongitude = longitude;
    m_stopping = true;
    stopClient();
    m_stopping = false;
    m_requesting = false;
    if (ok) emit locationChanged(resultLatitude, resultLongitude);
    else emit failed(QStringLiteral("GeoClue returned an invalid location"));
}

void GeoClueLocation::stopClient()
{
    if (!m_clientPath.isEmpty()) {
        if (m_signalConnected) {
            m_bus.disconnect(kService, m_clientPath, kClientInterface, QStringLiteral("LocationUpdated"),
                             this, SLOT(onLocationUpdated(QDBusObjectPath,QDBusObjectPath)));
            m_signalConnected = false;
        }
        QDBusMessage stop = QDBusMessage::createMethodCall(
            kService, m_clientPath, kClientInterface, QStringLiteral("Stop"));
        m_bus.call(stop, QDBus::Block, 1500);
    }
    m_clientPath.clear();
    m_requesting = false;
}

void GeoClueLocation::fail(const QString &reason)
{
    m_stopping = true;
    stopClient();
    m_stopping = false;
    m_requesting = false;
    emit failed(reason);
}

} // namespace lumen
