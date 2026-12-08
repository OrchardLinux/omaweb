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

bool setDesktopPagesSetting(bool desktop, const QString &directory)
{
    return writeWord(directory + QLatin1String("/desktop-pages"), desktop ? QStringLiteral("on") : QStringLiteral("off"));
}

bool webGPUSetting(const QString &directory)
{
    return QFileInfo::exists(directory + QLatin1String("/webgpu"));
}

bool setWebGPUSetting(bool enabled, const QString &directory)
{
    const QString path = directory + QLatin1String("/webgpu");
    if (!enabled)
        return !QFileInfo::exists(path) || QFile::remove(path);
    return writeWord(path, QString());
}

} // namespace omaweb
