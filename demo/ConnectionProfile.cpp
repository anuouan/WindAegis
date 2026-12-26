#include "ConnectionProfile.h"

#include <QCoreApplication>
#include <QJsonValue>

QString ConnectionProfile::protocolToString(ConnectionProtocol protocol)
{
    switch (protocol) {
    case ConnectionProtocol::Local:
        return QStringLiteral("local");
    case ConnectionProtocol::Ssh:
        return QStringLiteral("ssh");
    case ConnectionProtocol::Telnet:
        return QStringLiteral("telnet");
    case ConnectionProtocol::RawTcp:
        return QStringLiteral("raw");
    }
    return QStringLiteral("local");
}

ConnectionProtocol ConnectionProfile::protocolFromString(const QString &text, ConnectionProtocol fallback)
{
    const QString lower = text.trimmed().toLower();
    if (lower == QLatin1String("local"))
        return ConnectionProtocol::Local;
    if (lower == QLatin1String("ssh"))
        return ConnectionProtocol::Ssh;
    if (lower == QLatin1String("telnet"))
        return ConnectionProtocol::Telnet;
    if (lower == QLatin1String("raw") || lower == QLatin1String("rawtcp") || lower == QLatin1String("tcp"))
        return ConnectionProtocol::RawTcp;
    return fallback;
}

QString ConnectionProfile::protocolDisplayName(ConnectionProtocol protocol)
{
    switch (protocol) {
    case ConnectionProtocol::Local:
        return QCoreApplication::translate("ConnectionProfile", "Local Shell");
    case ConnectionProtocol::Ssh:
        return QStringLiteral("SSH");
    case ConnectionProtocol::Telnet:
        return QStringLiteral("Telnet");
    case ConnectionProtocol::RawTcp:
        return QCoreApplication::translate("ConnectionProfile", "Raw TCP");
    }
    return QCoreApplication::translate("ConnectionProfile", "Local Shell");
}

QString ConnectionProfile::authToString(SshAuth auth)
{
    switch (auth) {
    case SshAuth::Password:
        return QStringLiteral("password");
    case SshAuth::PrivateKey:
        return QStringLiteral("privatekey");
    }
    return QStringLiteral("password");
}

SshAuth ConnectionProfile::authFromString(const QString &text, SshAuth fallback)
{
    const QString lower = text.trimmed().toLower();
    if (lower == QLatin1String("password"))
        return SshAuth::Password;
    if (lower == QLatin1String("privatekey") || lower == QLatin1String("key") || lower == QLatin1String("publickey"))
        return SshAuth::PrivateKey;
    return fallback;
}

QString ConnectionProfile::authDisplayName(SshAuth auth)
{
    switch (auth) {
    case SshAuth::Password:
        return QCoreApplication::translate("ConnectionProfile", "Password");
    case SshAuth::PrivateKey:
        return QCoreApplication::translate("ConnectionProfile", "Private key");
    }
    return QCoreApplication::translate("ConnectionProfile", "Password");
}

quint16 ConnectionProfile::defaultPort(ConnectionProtocol protocol)
{
    switch (protocol) {
    case ConnectionProtocol::Ssh:
        return 22;
    case ConnectionProtocol::Telnet:
        return 23;
    case ConnectionProtocol::RawTcp:
        return 0;
    case ConnectionProtocol::Local:
        return 0;
    }
    return 0;
}

QString ConnectionProfile::endpointText() const
{
    if (protocol == ConnectionProtocol::Local) {
        QString text = localCommand;
        if (!localArguments.isEmpty())
            text += QLatin1Char(' ') + localArguments;
        return text;
    }
    QString text;
    if (!username.isEmpty())
        text = username + QLatin1Char('@');
    text += host.isEmpty() ? QCoreApplication::translate("ConnectionProfile", "(no host)") : host;
    if (port != 0)
        text += QLatin1Char(':') + QString::number(port);
    return text;
}

QString ConnectionProfile::summary() const
{
    const QString proto = protocolDisplayName(protocol);
    if (protocol == ConnectionProtocol::Local) {
        QString detail = localCommand;
        if (!workingDirectory.isEmpty())
            detail += QStringLiteral("  ·  ") + workingDirectory;
        return proto + QLatin1Char('\n') + detail;
    }
    return proto + QLatin1Char('\n') + endpointText();
}

QJsonObject ConnectionProfile::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id);
    object.insert(QStringLiteral("name"), name);
    object.insert(QStringLiteral("protocol"), protocolToString(protocol));
    object.insert(QStringLiteral("host"), host);
    object.insert(QStringLiteral("port"), int(port));
    object.insert(QStringLiteral("username"), username);
    object.insert(QStringLiteral("sshAuth"), authToString(sshAuth));
    object.insert(QStringLiteral("privateKeyPath"), privateKeyPath);
    object.insert(QStringLiteral("localCommand"), localCommand);
    object.insert(QStringLiteral("localArguments"), localArguments);
    object.insert(QStringLiteral("workingDirectory"), workingDirectory);
    return object;
}

ConnectionProfile ConnectionProfile::fromJson(const QJsonObject &object)
{
    ConnectionProfile profile;
    profile.id = object.value(QStringLiteral("id")).toString();
    profile.name = object.value(QStringLiteral("name")).toString();
    profile.protocol = protocolFromString(object.value(QStringLiteral("protocol")).toString());
    profile.host = object.value(QStringLiteral("host")).toString(QStringLiteral("localhost"));
    const int port = object.value(QStringLiteral("port")).toInt(int(defaultPort(profile.protocol)));
    profile.port = quint16(qBound(0, port, 65535));
    profile.username = object.value(QStringLiteral("username")).toString();
    profile.sshAuth = authFromString(object.value(QStringLiteral("sshAuth")).toString());
    profile.privateKeyPath = object.value(QStringLiteral("privateKeyPath")).toString();
    profile.localCommand = object.value(QStringLiteral("localCommand")).toString(QStringLiteral("cmd.exe"));
    profile.localArguments = object.value(QStringLiteral("localArguments")).toString();
    profile.workingDirectory = object.value(QStringLiteral("workingDirectory")).toString();

    if (profile.localCommand.trimmed().isEmpty())
        profile.localCommand = QStringLiteral("cmd.exe");
    if (profile.name.trimmed().isEmpty()) {
        if (profile.protocol == ConnectionProtocol::Local)
            profile.name = QCoreApplication::translate("ConnectionProfile", "Local Shell");
        else
            profile.name = profile.endpointText();
    }
    return profile;
}
