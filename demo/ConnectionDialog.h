#pragma once

#include "ConnectionProfile.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QSpinBox;
class QWidget;

/// Editor for a connection profile. Secrets are entered here only for the
/// current connection attempt and are not part of the saved profile.
class ConnectionDialog : public QDialog {
    Q_OBJECT

public:
    explicit ConnectionDialog(QWidget *parent = nullptr);

    /// Populates the dialog. For a new profile pass an empty id and
    /// isNew = true; existing profiles keep their id.
    void setProfile(const ConnectionProfile &profile, bool isNew);

    ConnectionProfile profile() const;
    bool connectAfterSave() const;
    ConnectionCredentials credentials() const;

protected:
    void accept() override;

private slots:
    void onProtocolChanged();
    void onAuthChanged();
    void browseKey();
    void browseWorkingDir();

private:
    QLineEdit *m_name = nullptr;
    QComboBox *m_protocol = nullptr;
    QLineEdit *m_host = nullptr;
    QSpinBox *m_port = nullptr;
    QLineEdit *m_user = nullptr;
    QComboBox *m_auth = nullptr;
    QLineEdit *m_password = nullptr;
    QLineEdit *m_keyPath = nullptr;
    QLineEdit *m_passphrase = nullptr;
    QLineEdit *m_command = nullptr;
    QLineEdit *m_arguments = nullptr;
    QLineEdit *m_workingDir = nullptr;
    QCheckBox *m_connectAfter = nullptr;

    QWidget *m_remoteGroup = nullptr;
    QWidget *m_localGroup = nullptr;
    QWidget *m_authRow = nullptr;
    QWidget *m_passwordRow = nullptr;
    QWidget *m_keyRow = nullptr;
    QWidget *m_passphraseRow = nullptr;

    QString m_id;
    bool m_isNew = true;
    ConnectionProtocol m_lastProtocol = ConnectionProtocol::Local;
    bool m_updating = false;
};
