#pragma once

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QObject>
#include <QString>

namespace lumen {

// One-shot location request through GeoClue2 (org.freedesktop.GeoClue2). Only
// city-level accuracy is requested, matching the macOS app's kilometer
// accuracy, and coordinates never leave the process.
class GeoClueLocation : public QObject {
    Q_OBJECT

public:
    explicit GeoClueLocation(QObject *parent = nullptr);
    ~GeoClueLocation() override;

    void request();
    bool isRequesting() const { return m_requesting; }

signals:
    void locationChanged(double latitude, double longitude);
    void failed(const QString &reason);

private slots:
    void onClientReply(QDBusPendingCallWatcher *watcher);
    void onStartReply(QDBusPendingCallWatcher *watcher);
    void onLocationUpdated(const QDBusObjectPath &oldPath, const QDBusObjectPath &newPath);

private:
    bool setClientProperty(const QString &name, const QVariant &value);
    void stopClient();
    void fail(const QString &reason);

    QDBusConnection m_bus;
    QString m_clientPath;
    bool m_requesting = false;
    bool m_signalConnected = false;
    bool m_stopping = false;
};

} // namespace lumen
