#pragma once

#include <QMap>
#include <QString>
#include <QVector>

namespace lumen {

struct Lut {
    int size = 0;
    QVector<quint16> red;
    QVector<quint16> green;
    QVector<quint16> blue;

    bool isValid() const
    {
        return size > 0 && size <= 65536
            && red.size() == size && green.size() == size && blue.size() == size;
    }
};

// Stores original hardware tables on disk so a crash (or SIGKILL) does not
// leave the display or keyboard backlight modified. The on-disk data is
// untrusted after a crash: load() validates every table before returning it.
class OriginalStore {
public:
    explicit OriginalStore(QString filePath);

    static OriginalStore forFile(const QString &name);

    QString path() const { return m_path; }

    QMap<QString, Lut> load() const;
    bool save(const QMap<QString, Lut> &tables) const;
    void remove() const;

private:
    QString m_path;
};

} // namespace lumen
