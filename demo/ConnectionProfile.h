#pragma once

#include <QJsonObject>
#include <QString>

/// The transport used by a connection profile.
enum class ConnectionProtocol {
    Local,   // Local shell through a Windows pseudo console (ConPTY)
    Ssh,     // SSH (libssh) with an interactive PTY shell
    Telnet,  // Telnet (RFC 854) with option negotiation
    RawTcp   // Plain TCP byte stream without Telnet negotiation
};

enum class SshAuth {
    Password,
    PrivateKey
};

/// A saved connection description. Secrets (passwords, passphrases) are never
/// stored in a profile; they are supplied at connect time.
struct ConnectionProfile {
    QString id;
    QString name;
    ConnectionProtocol protocol = ConnectionProtocol::Local;

    // Remote endpoints (SSH, Telnet, Raw TCP).
    QString host = QStringLiteral("localhost");
    quint16 port = 22;
    QString username;

    // SSH authentication.
    SshAuth sshAuth = SshAuth::Password;
    QString privateKeyPath;

    // Local shell settings.
    QString localCommand = QStringLiteral("cmd.exe");
    QString localArguments = QStringLiteral("/k chcp 65001>nul");
    QString workingDirectory;

    static QString protocolToString(ConnectionProtocol protocol);
    static ConnectionProtocol protocolFromString(const QString &text, ConnectionProtocol fallback = ConnectionProtocol::Local);
    static QString protocolDisplayName(ConnectionProtocol protocol);
    static QString authToString(SshAuth auth);
    static SshAuth authFromString(const QString &text, SshAuth fallback = SshAuth::Password);
    static QString authDisplayName(SshAuth auth);
    static quint16 defaultPort(ConnectionProtocol protocol);
    static bool isRemote(ConnectionProtocol protocol) { return protocol != ConnectionProtocol::Local; }

    /// One-line human readable endpoint description, e.g. "alice@example.com:22".
    QString endpointText() const;
    /// Two-line summary used in the connection sidebar.
    QString summary() const;

    QJsonObject toJson() const;
    static ConnectionProfile fromJson(const QJsonObject &object);

    bool operator==(const ConnectionProfile &other) const { return id == other.id; }
};

/// Credentials provided by the user for a single connection attempt.
struct ConnectionCredentials {
    QString password;
    QString passphrase;
};
