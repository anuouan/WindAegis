#pragma once

#include <QObject>
#include <QString>

#include <atomic>

class SshWorker : public QObject {
	Q_OBJECT

public:
	struct Options {
		QString host;
		quint16 port = 22;
		QString user;
		QString password;
		QString command;
	};

	explicit SshWorker(QObject *parent = nullptr);
	~SshWorker() override;

	/// Version string reported by the statically linked libssh.
	static QString libsshVersion();

	/// Ask a running session to stop as soon as possible (thread-safe).
	void cancel();

public slots:
	void setOptions(const SshWorker::Options &options);
	void run();

signals:
	void output(const QString &text);
	void error(const QString &message);
	void finished();

private:
	Options m_options;
	std::atomic_bool m_cancelled{ false };
};
