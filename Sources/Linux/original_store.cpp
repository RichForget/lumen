#include "original_store.h"

#include "lumen_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>

#include <cmath>

namespace lumen {

namespace {

constexpr int kMaxTableSize = 65536;

bool parseChannel(const QJsonValue &value, int expectedSize, QVector<quint16> &out)
{
    if (!value.isArray()) return false;
    const QJsonArray array = value.toArray();
    if (array.size() != expectedSize || array.isEmpty() || array.size() > kMaxTableSize) return false;
    out.clear();
    out.reserve(array.size());
    for (const QJsonValue &entry : array) {
        if (!entry.isDouble()) return false;
        const double number = entry.toDouble();
        if (!std::isfinite(number) || number < 0.0 || number > 65535.0
            || std::floor(number) != number) {
            return false;
        }
        out.append(static_cast<quint16>(number));
    }
    return true;
}

} // namespace

OriginalStore::OriginalStore(QString filePath)
    : m_path(std::move(filePath))
{
}

OriginalStore OriginalStore::forFile(const QString &name)
{
    return OriginalStore(dataFilePath(name));
}

QMap<QString, Lut> OriginalStore::load() const
{
    QMap<QString, Lut> result;
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) return result;
    const QByteArray bytes = file.read(32 * 1024 * 1024);
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) return result;
    const QJsonObject outputs = document.object().value(QStringLiteral("outputs")).toObject();
    for (auto it = outputs.constBegin(); it != outputs.constEnd(); ++it) {
        if (it.key().isEmpty() || !it.value().isObject()) continue;
        const QJsonObject channels = it.value().toObject();
        const QJsonValue redValue = channels.value(QStringLiteral("red"));
        if (!redValue.isArray()) continue;
        const int count = redValue.toArray().size();
        if (count <= 0 || count > kMaxTableSize) continue;
        Lut lut;
        lut.size = count;
        if (!parseChannel(redValue, count, lut.red)) continue;
        if (!parseChannel(channels.value(QStringLiteral("green")), count, lut.green)) continue;
        if (!parseChannel(channels.value(QStringLiteral("blue")), count, lut.blue)) continue;
        if (!lut.isValid()) continue;
        result.insert(it.key(), std::move(lut));
    }
    return result;
}

bool OriginalStore::save(const QMap<QString, Lut> &tables) const
{
    if (!ensureDirectory(QFileInfo(m_path).absolutePath())) return false;
    QJsonObject outputs;
    for (auto it = tables.constBegin(); it != tables.constEnd(); ++it) {
        const Lut &lut = it.value();
        if (it.key().isEmpty() || !lut.isValid()) continue;
        auto toArray = [](const QVector<quint16> &channel) {
            QJsonArray array;
            for (quint16 value : channel) array.append(static_cast<int>(value));
            return array;
        };
        outputs.insert(it.key(), QJsonObject{
                                    {QStringLiteral("red"), toArray(lut.red)},
                                    {QStringLiteral("green"), toArray(lut.green)},
                                    {QStringLiteral("blue"), toArray(lut.blue)},
                                });
    }
    if (outputs.isEmpty()) return false;
    const QJsonObject root{
        {QStringLiteral("version"), 1},
        {QStringLiteral("outputs"), outputs},
    };
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

void OriginalStore::remove() const
{
    QFile::remove(m_path);
}

} // namespace lumen
