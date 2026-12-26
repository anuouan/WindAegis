#include "ConnectionStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

namespace {

const int kFormatVersion = 1;

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// Data saved by the previous application identity (WindTerm /
// WindTermComponentsDemo) sits in a sibling directory of the current
// WindAegis AppDataLocation (%APPDATA%/WindAegis/WindAegis).
QString legacyDefaultFilePath()
{
    const QString currentDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (currentDir.isEmpty())
        return QString();
    const QString roamingDir = QDir::cleanPath(currentDir + QStringLiteral("/../.."));
    return QDir(roamingDir).filePath(QStringLiteral("WindTerm/WindTermComponentsDemo/connections.json"));
}

bool migrateLegacyConnections(const QString &target)
{
    const QString legacy = legacyDefaultFilePath();
    if (legacy.isEmpty() || !QFileInfo::exists(legacy))
        return false;
    QFile source(legacy);
    if (!source.open(QIODevice::ReadOnly))
        return false;
    const QByteArray data = source.readAll();
    source.close();
    if (data.isEmpty())
        return false;

    const QFileInfo info(target);
    QDir dir = info.absoluteDir();
    if (!dir.exists() && !dir.mkpath(QStringLiteral(".")))
        return false;
    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    out.write(data);
    return out.commit();
}

} // namespace

ConnectionStore::ConnectionStore(QObject *parent)
    : QObject(parent)
    , m_filePath(defaultFilePath())
{
}

QString ConnectionStore::defaultFilePath()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.windaegis");
    return QDir(dir).filePath(QStringLiteral("connections.json"));
}

void ConnectionStore::seedDefaults()
{
    m_profiles.clear();

    ConnectionProfile local;
    local.id = newId();
    local.name = QStringLiteral("Local Shell (cmd.exe)");
    local.protocol = ConnectionProtocol::Local;
    local.localCommand = QStringLiteral("cmd.exe");
    local.localArguments = QStringLiteral("/k chcp 65001>nul");
    m_profiles.append(local);

    ConnectionProfile ssh;
    ssh.id = newId();
    ssh.name = QStringLiteral("SSH — localhost");
    ssh.protocol = ConnectionProtocol::Ssh;
    ssh.host = QStringLiteral("localhost");
    ssh.port = 22;
    ssh.username = qEnvironmentVariable("USERNAME", QStringLiteral("root"));
    ssh.sshAuth = SshAuth::Password;
    m_profiles.append(ssh);

    ConnectionProfile telnet;
    telnet.id = newId();
    telnet.name = QStringLiteral("Telnet — localhost");
    telnet.protocol = ConnectionProtocol::Telnet;
    telnet.host = QStringLiteral("localhost");
    telnet.port = 23;
    m_profiles.append(telnet);
}

bool ConnectionStore::load(QString *error)
{
    if (m_filePath == defaultFilePath() && !QFileInfo::exists(m_filePath))
        migrateLegacyConnections(m_filePath);

    QFile file(m_filePath);
    if (!file.exists()) {
        seedDefaults();
        QString saveError;
        if (!save(&saveError) && error)
            *error = saveError;
        emit changed();
        return true;
    }

    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = tr("Cannot open %1: %2").arg(m_filePath, file.errorString());
        seedDefaults();
        emit changed();
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = tr("Invalid connection file %1: %2").arg(m_filePath, parseError.errorString());
        seedDefaults();
        emit changed();
        return false;
    }

    const QJsonArray array = document.object().value(QStringLiteral("connections")).toArray();
    QVector<ConnectionProfile> loaded;
    loaded.reserve(array.size());
    for (const QJsonValue &value : array) {
        if (!value.isObject())
            continue;
        ConnectionProfile profile = ConnectionProfile::fromJson(value.toObject());
        // Assign a fresh id when the entry has none or duplicates an earlier one.
        bool duplicate = false;
        for (const ConnectionProfile &existing : loaded) {
            if (existing.id == profile.id) {
                duplicate = true;
                break;
            }
        }
        if (profile.id.isEmpty() || duplicate)
            profile.id = newId();
        loaded.append(profile);
    }

    if (loaded.isEmpty()) {
        seedDefaults();
        QString saveError;
        save(&saveError);
    } else {
        m_profiles = loaded;
    }
    emit changed();
    return true;
}

bool ConnectionStore::save(QString *error) const
{
    const QFileInfo info(m_filePath);
    QDir dir = info.absoluteDir();
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        if (error)
            *error = tr("Cannot create directory %1").arg(dir.absolutePath());
        return false;
    }

    QJsonArray array;
    for (const ConnectionProfile &profile : m_profiles)
        array.append(profile.toJson());

    QJsonObject root;
    root.insert(QStringLiteral("version"), kFormatVersion);
    root.insert(QStringLiteral("connections"), array);

    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = tr("Cannot write %1: %2").arg(m_filePath, file.errorString());
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error)
            *error = tr("Cannot save %1: %2").arg(m_filePath, file.errorString());
        return false;
    }
    return true;
}

int ConnectionStore::indexOf(const QString &id) const
{
    for (int i = 0; i < m_profiles.size(); ++i) {
        if (m_profiles.at(i).id == id)
            return i;
    }
    return -1;
}

ConnectionProfile ConnectionStore::profile(const QString &id) const
{
    const int index = indexOf(id);
    return index >= 0 ? m_profiles.at(index) : ConnectionProfile();
}

int ConnectionStore::add(const ConnectionProfile &profile)
{
    ConnectionProfile copy = profile;
    if (copy.id.isEmpty() || indexOf(copy.id) >= 0)
        copy.id = newId();
    m_profiles.append(copy);
    emit changed();
    return m_profiles.size() - 1;
}

bool ConnectionStore::update(const ConnectionProfile &profile)
{
    const int index = indexOf(profile.id);
    if (index < 0)
        return false;
    m_profiles[index] = profile;
    emit changed();
    return true;
}

bool ConnectionStore::remove(const QString &id)
{
    const int index = indexOf(id);
    if (index < 0)
        return false;
    m_profiles.remove(index);
    emit changed();
    return true;
}
