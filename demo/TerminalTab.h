#pragma once

#include "ConnectionProfile.h"
#include "session/SshSession.h"
#include "session/TerminalSession.h"

#include <QElapsedTimer>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QToolButton;
class QWidget;
class TerminalView;

/// One terminal tab: a TerminalView wired to a live TerminalSession.
class TerminalTab : public QWidget {
    Q_OBJECT

public:
    explicit TerminalTab(const ConnectionProfile &profile, QWidget *parent = nullptr);
    ~TerminalTab() override;

    const ConnectionProfile &profile() const { return m_profile; }
    TerminalView *view() const { return m_view; }
    TerminalSession *session() const { return m_session; }

    QString title() const { return m_title; }
    QString endpoint() const { return m_profile.endpointText(); }
    QString stateDetail() const;
    TerminalSession::State state() const { return m_state; }

    bool isActiveSession() const;
    bool isFinished() const;

    /// Starts a session for the profile. Any previous session is torn down first
    /// and the terminal screen is reset.
    void startSession(const ConnectionCredentials &credentials,
                      SshSession::Options::HostKeyPolicy policy = SshSession::Options::Ask);
    void restartSession();
    void stopSession();
    bool hasCredentials() const { return m_hasCredentials; }

    void showFindBar();
    void hideFindBar();
    bool isFindBarVisible() const;

signals:
    void titleChanged(const QString &title);
    void stateChanged(TerminalSession::State state, const QString &detail);
    void hostKeyPrompt(int status, const QString &fingerprint, const QString &keyType,
                       const QString &host, quint16 port, bool canRemember);
    void statusMessage(const QString &message);
    void sessionFinished();
    void bell();

private slots:
    void onStateChanged(TerminalSession::State state, const QString &detail);
    void onSessionFinished();
    void onViewTitleChanged(const QString &title);
    void onViewSizeChanged(int rows, int columns);
    void onBell();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void destroySession();
    void updateTitle();
    void updateFindStatus();

    ConnectionProfile m_profile;
    TerminalView *m_view = nullptr;
    QWidget *m_findBar = nullptr;
    QLineEdit *m_findEdit = nullptr;
    QCheckBox *m_findCase = nullptr;
    QLabel *m_findStatus = nullptr;
    QToolButton *m_findPrev = nullptr;
    QToolButton *m_findNext = nullptr;
    QToolButton *m_findClose = nullptr;
    TerminalSession *m_session = nullptr;
    ConnectionCredentials m_credentials;
    bool m_hasCredentials = false;
    SshSession::Options::HostKeyPolicy m_hostKeyPolicy = SshSession::Options::Ask;
    QString m_title;
    QString m_customTitle;
    TerminalSession::State m_state = TerminalSession::Idle;
    QString m_stateDetail;
    QElapsedTimer m_connectTimer;
};
