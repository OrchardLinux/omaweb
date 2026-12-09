#include "browsersettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace omaweb {

namespace {

QString readWord(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readLine(64)).trimmed().toLower();
}

bool writeWord(const QString &path, const QString &word)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(word.toUtf8() + '\n');
    return file.commit();
}

} // namespace

std::optional<bool> desktopPagesSetting(const QString &directory)
{
    const QString word = readWord(directory + QLatin1String("/desktop-pages"));
    if (word == QLatin1String("on"))
        return true;
    if (word == QLatin1String("off"))
        return false;
    return std::nullopt;
}

bool webGPUSetting(const QString &directory)
{
    // No hidden switch: WebGPU stays off until the page options menu has a
    // row for it (designed), shown where the WebKit can do WebGPU.
    Q_UNUSED(directory);
    return false;
}

bool setWebGPUSetting(bool enabled, const QString &directory)
{
    // A "webgpu" file left by an earlier build is removed; turning it on is
    // not possible without the designed menu row.
    const QString path = directory + QLatin1String("/webgpu");
    if (QFileInfo::exists(path))
        QFile::remove(path);
    return !enabled;
}

} // namespace omaweb
