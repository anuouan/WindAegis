#pragma once

#include "ConnectionProfile.h"

#include <QObject>
#include <QString>
#include <QVector>

/// Loads and saves connection profiles in a JSON file.
class ConnectionStore : public QObject {
    Q_OBJECT

public:
    explicit ConnectionStore(QObject *parent = nullptr);

    static QString defaultFilePath();

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString &path) { m_filePath = path; }

    /// Loads profiles from disk. When the file does not exist, a small set of
    /// starter profiles is created and saved. Returns false on I/O or parse
    /// errors (the in-memory list still contains usable defaults).
    bool load(QString *error = nullptr);
    bool save(QString *error = nullptr) const;

    const QVector<ConnectionProfile> &profiles() const { return m_profiles; }
    int indexOf(const QString &id) const;
    ConnectionProfile profile(const QString &id) const;

    /// Adds a profile (assigning a fresh id when empty). Returns its index.
    int add(const ConnectionProfile &profile);
    bool update(const ConnectionProfile &profile);
    bool remove(const QString &id);

signals:
    void changed();

private:
    void seedDefaults();

    QVector<ConnectionProfile> m_profiles;
    QString m_filePath;
};
