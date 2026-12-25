#pragma once

#include "TerminalSession.h"

#include <QString>
#include <QTimer>

class ConPty;
class Pty;

// Runs a local process attached to a Windows pseudo console (ConPTY).
// Output is drained from the ConPty buffer on the GUI thread.
class LocalSession : public TerminalSession
{
    Q_OBJECT
public:
    struct Options {
        QString command = QStringLiteral("cmd.exe");
        QString arguments = QStringLiteral("/k chcp 65001>nul");
        QString workingDirectory;
        int rows = 24;
        int columns = 80;
    };

    explicit LocalSession(const Options &options, QObject *parent = nullptr);
    ~LocalSession() override;

    void setOptions(const Options &options) { m_options = options; }

    QString displayName() const override;
    QString endpoint() const override;

public slots:
    void start() override;
    void stop() override;
    void write(const QByteArray &data) override;
    void resize(int rows, int columns) override;

private slots:
    void onPtyReadyRead();
    void onPtyError();
    void finalizeClose();

private:
    void drain();
    void cleanupPty();

    Options m_options;
    ConPty *m_pty = nullptr;
    QTimer m_drainTimer;
    QTimer m_finalizeTimer;
    int m_pendingRows = 0;
    int m_pendingColumns = 0;
    QString m_exitDetail;
    bool m_closing = false;
};
