#include "SshWorker.h"

#include <QMetaObject>

#include <libssh/libssh.h>

namespace {

QString fromSshString(const char *text) {
	return text ? QString::fromUtf8(text) : QString();
}

} // namespace

SshWorker::SshWorker(QObject *parent)
	: QObject(parent) {
}

SshWorker::~SshWorker() = default;

QString SshWorker::libsshVersion() {
	const char *version = ssh_version(0);
	return fromSshString(version);
}

void SshWorker::cancel() {
	m_cancelled.store(true);
}

void SshWorker::setOptions(const SshWorker::Options &options) {
	m_options = options;
}

void SshWorker::run() {
	ssh_session session = nullptr;
	ssh_channel channel = nullptr;
	QString failure;

	auto emitError = [this](const QString &message) {
		QMetaObject::invokeMethod(this, [this, message]() { emit error(message); },
								  Qt::QueuedConnection);
	};

	if (ssh_init() != SSH_OK) {
		emitError(QStringLiteral("ssh_init() failed"));
		emit finished();
		return;
	}

	session = ssh_new();
	if (session == nullptr) {
		ssh_finalize();
		emitError(QStringLiteral("ssh_new() failed"));
		emit finished();
		return;
	}

	const QByteArray host = m_options.host.trimmed().toUtf8();
	const QByteArray user = m_options.user.trimmed().toUtf8();
	const QByteArray password = m_options.password.toUtf8();
	const QByteArray command = m_options.command.toUtf8();
	unsigned int port = m_options.port;
	long timeout = 10;

	int rc = ssh_options_set(session, SSH_OPTIONS_HOST, host.constData());
	if (rc == SSH_OK) rc = ssh_options_set(session, SSH_OPTIONS_PORT, &port);
	if (rc == SSH_OK && !user.isEmpty()) rc = ssh_options_set(session, SSH_OPTIONS_USER, user.constData());
	if (rc == SSH_OK) rc = ssh_options_set(session, SSH_OPTIONS_TIMEOUT, &timeout);
	if (rc != SSH_OK) {
		failure = QStringLiteral("ssh_options_set() failed: %1")
					  .arg(fromSshString(ssh_get_error(session)));
	}

	if (failure.isEmpty()) {
		QMetaObject::invokeMethod(this, [this, host, port]() {
			emit output(QStringLiteral("Connecting to %1:%2 ...\n")
							.arg(QString::fromUtf8(host)).arg(port));
		}, Qt::QueuedConnection);

		if (ssh_connect(session) != SSH_OK) {
			failure = QStringLiteral("Connection failed: %1")
						  .arg(fromSshString(ssh_get_error(session)));
		}
	}

	if (failure.isEmpty()) {
		// NOTE: This demo does not verify the server host key. A production
		// client must compare it against known_hosts before authenticating.
		if (ssh_userauth_password(session, nullptr, password.constData()) != SSH_AUTH_SUCCESS) {
			failure = QStringLiteral("Authentication failed: %1")
						  .arg(fromSshString(ssh_get_error(session)));
		}
	}

	if (failure.isEmpty()) {
		channel = ssh_channel_new(session);
		if (channel == nullptr) {
			failure = QStringLiteral("ssh_channel_new() failed: %1")
						  .arg(fromSshString(ssh_get_error(session)));
		} else if (ssh_channel_open_session(channel) != SSH_OK) {
			failure = QStringLiteral("ssh_channel_open_session() failed: %1")
						  .arg(fromSshString(ssh_get_error(session)));
		}
	}

	if (failure.isEmpty()) {
		if (ssh_channel_request_exec(channel, command.constData()) != SSH_OK) {
			failure = QStringLiteral("ssh_channel_request_exec() failed: %1")
						  .arg(fromSshString(ssh_get_error(session)));
		}
	}

	if (failure.isEmpty()) {
		char buffer[4096];
		while (!m_cancelled.load()) {
			const int n = ssh_channel_read_timeout(channel, buffer, sizeof(buffer), 0, 500);
			if (n > 0) {
				const QString text = QString::fromUtf8(buffer, n);
				QMetaObject::invokeMethod(this, [this, text]() { emit output(text); },
										  Qt::QueuedConnection);
				continue;
			}
			if (n == 0) {
				break; // EOF
			}
			if (n == SSH_AGAIN) {
				if (ssh_channel_is_eof(channel)) {
					break;
				}
				continue; // read timeout, keep polling so cancel() is honoured
			}
			failure = QStringLiteral("Read failed: %1")
						  .arg(fromSshString(ssh_get_error(session)));
			break;
		}

		if (m_cancelled.load()) {
			QMetaObject::invokeMethod(this, [this]() {
				emit output(QStringLiteral("\n[Session cancelled by user]\n"));
			}, Qt::QueuedConnection);
		}
	}

	if (channel != nullptr) {
		ssh_channel_send_eof(channel);
		ssh_channel_close(channel);
		ssh_channel_free(channel);
	}
	if (session != nullptr) {
		ssh_disconnect(session);
		ssh_free(session);
	}
	ssh_finalize();

	if (!failure.isEmpty()) {
		emitError(failure);
	}
	emit finished();
}
