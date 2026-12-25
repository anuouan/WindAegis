#include "ConnectionDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

QWidget *makeRow(const QString &labelText, QWidget *field, QWidget *browseButton = nullptr)
{
    QWidget *row = new QWidget;
    QHBoxLayout *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    QLabel *label = new QLabel(labelText);
    label->setMinimumWidth(110);
    layout->addWidget(label);
    layout->addWidget(field, 1);
    if (browseButton)
        layout->addWidget(browseButton);
    return row;
}

} // namespace

ConnectionDialog::ConnectionDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Connection"));
    setModal(true);

    m_name = new QLineEdit;
    m_name->setPlaceholderText(QStringLiteral("Name shown in the connection list"));

    m_protocol = new QComboBox;
    m_protocol->addItem(ConnectionProfile::protocolDisplayName(ConnectionProtocol::Local), int(ConnectionProtocol::Local));
    m_protocol->addItem(ConnectionProfile::protocolDisplayName(ConnectionProtocol::Ssh), int(ConnectionProtocol::Ssh));
    m_protocol->addItem(ConnectionProfile::protocolDisplayName(ConnectionProtocol::Telnet), int(ConnectionProtocol::Telnet));
    m_protocol->addItem(ConnectionProfile::protocolDisplayName(ConnectionProtocol::RawTcp), int(ConnectionProtocol::RawTcp));

    m_host = new QLineEdit;
    m_host->setPlaceholderText(QStringLiteral("hostname or IP address"));
    m_port = new QSpinBox;
    m_port->setRange(1, 65535);
    m_port->setValue(22);
    m_user = new QLineEdit;
    m_user->setPlaceholderText(QStringLiteral("login name"));

    m_auth = new QComboBox;
    m_auth->addItem(ConnectionProfile::authDisplayName(SshAuth::Password), int(SshAuth::Password));
    m_auth->addItem(ConnectionProfile::authDisplayName(SshAuth::PrivateKey), int(SshAuth::PrivateKey));

    m_password = new QLineEdit;
    m_password->setEchoMode(QLineEdit::Password);
    m_password->setPlaceholderText(QStringLiteral("asked when connecting (never saved)"));

    m_keyPath = new QLineEdit;
    m_keyPath->setPlaceholderText(QStringLiteral("OpenSSH or PEM private key file"));
    QPushButton *keyBrowse = new QPushButton(QStringLiteral("Browse…"));
    connect(keyBrowse, &QPushButton::clicked, this, &ConnectionDialog::browseKey);

    m_passphrase = new QLineEdit;
    m_passphrase->setEchoMode(QLineEdit::Password);
    m_passphrase->setPlaceholderText(QStringLiteral("optional; asked when connecting"));
    m_passphrase->setClearButtonEnabled(true);

    m_command = new QLineEdit;
    m_command->setPlaceholderText(QStringLiteral("cmd.exe"));
    m_arguments = new QLineEdit;
    m_arguments->setPlaceholderText(QStringLiteral("/k chcp 65001>nul"));
    m_workingDir = new QLineEdit;
    m_workingDir->setPlaceholderText(QStringLiteral("optional; defaults to the user profile"));
    QPushButton *dirBrowse = new QPushButton(QStringLiteral("Browse…"));
    connect(dirBrowse, &QPushButton::clicked, this, &ConnectionDialog::browseWorkingDir);

    QVBoxLayout *mainLayout = new QVBoxLayout(this);

    QFormLayout *topForm = new QFormLayout;
    topForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    topForm->addRow(QStringLiteral("Name"), m_name);
    topForm->addRow(QStringLiteral("ConnectionProtocol"), m_protocol);
    mainLayout->addLayout(topForm);

    // Remote settings.
    m_remoteGroup = new QWidget;
    QVBoxLayout *remoteLayout = new QVBoxLayout(m_remoteGroup);
    remoteLayout->setContentsMargins(0, 8, 0, 0);
    remoteLayout->addWidget(makeRow(QStringLiteral("Host"), m_host));
    remoteLayout->addWidget(makeRow(QStringLiteral("Port"), m_port));
    remoteLayout->addWidget(makeRow(QStringLiteral("Username"), m_user));
    m_authRow = makeRow(QStringLiteral("Authentication"), m_auth);
    remoteLayout->addWidget(m_authRow);
    m_passwordRow = makeRow(QStringLiteral("Password"), m_password);
    remoteLayout->addWidget(m_passwordRow);
    m_keyRow = makeRow(QStringLiteral("Private key"), m_keyPath, keyBrowse);
    remoteLayout->addWidget(m_keyRow);
    m_passphraseRow = makeRow(QStringLiteral("Passphrase"), m_passphrase);
    remoteLayout->addWidget(m_passphraseRow);
    mainLayout->addWidget(m_remoteGroup);

    // Local settings.
    m_localGroup = new QWidget;
    QVBoxLayout *localLayout = new QVBoxLayout(m_localGroup);
    localLayout->setContentsMargins(0, 8, 0, 0);
    localLayout->addWidget(makeRow(QStringLiteral("Command"), m_command));
    localLayout->addWidget(makeRow(QStringLiteral("Arguments"), m_arguments));
    localLayout->addWidget(makeRow(QStringLiteral("Working dir"), m_workingDir, dirBrowse));
    mainLayout->addWidget(m_localGroup);

    QLabel *hint = new QLabel(QStringLiteral(
        "Passwords and passphrases are kept in memory for this session only and are never written to disk."));
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: palette(mid);"));
    mainLayout->addWidget(hint);

    m_connectAfter = new QCheckBox(QStringLiteral("Connect after saving"));
    m_connectAfter->setChecked(true);
    mainLayout->addWidget(m_connectAfter);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Save"));
    connect(buttons, &QDialogButtonBox::accepted, this, &ConnectionDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &ConnectionDialog::reject);
    mainLayout->addWidget(buttons);

    connect(m_protocol, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ConnectionDialog::onProtocolChanged);
    connect(m_auth, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ConnectionDialog::onAuthChanged);

    onProtocolChanged();
    onAuthChanged();
}

void ConnectionDialog::setProfile(const ConnectionProfile &profile, bool isNew)
{
    m_updating = true;
    m_isNew = isNew;
    m_id = isNew ? QString() : profile.id;
    setWindowTitle(isNew ? QStringLiteral("New Connection") : QStringLiteral("Edit Connection"));

    m_name->setText(profile.name);
    const int protocolIndex = m_protocol->findData(int(profile.protocol));
    m_protocol->setCurrentIndex(protocolIndex >= 0 ? protocolIndex : 0);
    m_host->setText(profile.host);
    m_port->setValue(profile.port > 0 ? profile.port : qMax<int>(1, ConnectionProfile::defaultPort(profile.protocol)));
    m_user->setText(profile.username);
    const int authIndex = m_auth->findData(int(profile.sshAuth));
    m_auth->setCurrentIndex(authIndex >= 0 ? authIndex : 0);
    m_password->clear();
    m_keyPath->setText(profile.privateKeyPath);
    m_passphrase->clear();
    m_command->setText(profile.localCommand);
    m_arguments->setText(profile.localArguments);
    m_workingDir->setText(profile.workingDirectory);
    m_connectAfter->setChecked(isNew);
    m_lastProtocol = profile.protocol;
    m_updating = false;

    onProtocolChanged();
    onAuthChanged();
}

ConnectionProfile ConnectionDialog::profile() const
{
    ConnectionProfile result;
    result.id = m_id;
    result.name = m_name->text().trimmed();
    result.protocol = static_cast<ConnectionProtocol>(m_protocol->currentData().toInt());
    result.host = m_host->text().trimmed();
    result.port = quint16(m_port->value());
    result.username = m_user->text().trimmed();
    result.sshAuth = static_cast<SshAuth>(m_auth->currentData().toInt());
    result.privateKeyPath = m_keyPath->text().trimmed();
    result.localCommand = m_command->text().trimmed();
    result.localArguments = m_arguments->text().trimmed();
    result.workingDirectory = m_workingDir->text().trimmed();
    if (result.localCommand.isEmpty())
        result.localCommand = QStringLiteral("cmd.exe");
    if (result.name.isEmpty()) {
        if (result.protocol == ConnectionProtocol::Local)
            result.name = QStringLiteral("Local Shell");
        else
            result.name = result.endpointText();
    }
    return result;
}

bool ConnectionDialog::connectAfterSave() const
{
    return m_connectAfter->isChecked();
}

ConnectionCredentials ConnectionDialog::credentials() const
{
    ConnectionCredentials result;
    result.password = m_password->text();
    result.passphrase = m_passphrase->text();
    return result;
}

void ConnectionDialog::onProtocolChanged()
{
    const ConnectionProtocol protocol = static_cast<ConnectionProtocol>(m_protocol->currentData().toInt());
    if (m_updating)
        return;

    // Switching to a remote protocol resets the port to its default when the
    // current value was the default of the previous protocol (or zero).
    const quint16 previousDefault = ConnectionProfile::defaultPort(m_lastProtocol);
    const quint16 newDefault = ConnectionProfile::defaultPort(protocol);
    if (protocol != ConnectionProtocol::Local && newDefault != 0
        && (m_port->value() == int(previousDefault) || previousDefault == 0) && m_lastProtocol == ConnectionProtocol::Local) {
        m_port->setValue(newDefault);
    } else if (protocol != ConnectionProtocol::Local && newDefault != 0 && m_lastProtocol != ConnectionProtocol::Local
               && m_port->value() == int(previousDefault)) {
        m_port->setValue(newDefault);
    }

    const bool isLocal = protocol == ConnectionProtocol::Local;
    const bool isSsh = protocol == ConnectionProtocol::Ssh;
    m_localGroup->setVisible(isLocal);
    m_remoteGroup->setVisible(!isLocal);
    m_authRow->setVisible(isSsh);

    m_lastProtocol = protocol;
    onAuthChanged();
}

void ConnectionDialog::onAuthChanged()
{
    const ConnectionProtocol protocol = static_cast<ConnectionProtocol>(m_protocol->currentData().toInt());
    if (protocol != ConnectionProtocol::Ssh) {
        m_passwordRow->setVisible(false);
        m_keyRow->setVisible(false);
        m_passphraseRow->setVisible(false);
        return;
    }
    const SshAuth auth = static_cast<SshAuth>(m_auth->currentData().toInt());
    const bool passwordMode = auth == SshAuth::Password;
    m_passwordRow->setVisible(passwordMode);
    m_keyRow->setVisible(!passwordMode);
    m_passphraseRow->setVisible(!passwordMode);
}

void ConnectionDialog::browseKey()
{
    const QString start = QFileInfo(m_keyPath->text().trimmed()).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Select Private Key"), start.isEmpty() ? QDir::homePath() : start,
        QStringLiteral("All files (*)"));
    if (!path.isEmpty())
        m_keyPath->setText(QDir::toNativeSeparators(path));
}

void ConnectionDialog::browseWorkingDir()
{
    const QString start = m_workingDir->text().trimmed();
    const QString path = QFileDialog::getExistingDirectory(
        this, QStringLiteral("Select Working Directory"), start.isEmpty() ? QDir::homePath() : start);
    if (!path.isEmpty())
        m_workingDir->setText(QDir::toNativeSeparators(path));
}

void ConnectionDialog::accept()
{
    const ConnectionProfile candidate = profile();
    if (candidate.name.trimmed().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), QStringLiteral("Please enter a name for this connection."));
        m_name->setFocus();
        return;
    }
    if (candidate.protocol != ConnectionProtocol::Local) {
        if (candidate.host.isEmpty()) {
            QMessageBox::warning(this, windowTitle(), QStringLiteral("Please enter the host to connect to."));
            m_host->setFocus();
            return;
        }
        if (candidate.port == 0) {
            QMessageBox::warning(this, windowTitle(), QStringLiteral("Please enter a valid port."));
            m_port->setFocus();
            return;
        }
        if (candidate.protocol == ConnectionProtocol::Ssh) {
            if (candidate.sshAuth == SshAuth::Password && candidate.username.isEmpty()) {
                QMessageBox::warning(this, windowTitle(), QStringLiteral("Please enter the SSH username."));
                m_user->setFocus();
                return;
            }
            if (candidate.sshAuth == SshAuth::PrivateKey) {
                if (candidate.privateKeyPath.isEmpty()) {
                    QMessageBox::warning(this, windowTitle(), QStringLiteral("Please select a private key file."));
                    m_keyPath->setFocus();
                    return;
                }
                if (!QFileInfo::exists(candidate.privateKeyPath)) {
                    QMessageBox::warning(this, windowTitle(),
                                         QStringLiteral("Private key file does not exist:\n%1").arg(candidate.privateKeyPath));
                    m_keyPath->setFocus();
                    return;
                }
            }
        }
    } else if (candidate.localCommand.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), QStringLiteral("Please enter a command to run."));
        m_command->setFocus();
        return;
    }
    QDialog::accept();
}
