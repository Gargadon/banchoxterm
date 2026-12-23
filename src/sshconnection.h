#pragma once
#include "uploadfolderentries.h"
#include "transferconflict.h"
#include <QObject>
#include <QByteArray>
#include <QList>
#include <QDateTime>
#include <QElapsedTimer>
#include <QTimer>
#include <functional>
#include <atomic>
#include <libssh2.h>
#include <libssh2_sftp.h>
#include "session.h"
#include "sshtunnel.h"

class QSocketNotifier;

// Bridges an incoming X11 channel to the local X server socket.
struct X11Bridge {
    LIBSSH2_CHANNEL* channel = nullptr;
    int xSock = -1;
    bool channelEof = false;
    bool sockEof = false;
    QSocketNotifier* xNotifier = nullptr;
};

// Owns a single libssh2 session shared by the terminal shell channel and the
// SFTP file browser. Runs in its own thread; all libssh2 calls happen there.
class SshConnection : public QObject {
    Q_OBJECT
public:
    int remoteOverwriteDecision(const QString& path);
    explicit SshConnection();
    std::shared_ptr<TransferConflict> transferConflict;
    ~SshConnection() override;

    bool isConnected() const {
        return m_connected;
    }

    // NOLINTNEXTLINE(readability-redundant-access-specifiers) Qt MOC uses this section.
public slots:
    void connectToHost(const QString& host, int port, const QString& user, const QString& keyPath,
                       const QString& password, const QList<TunnelConfig>& tunnels, const QString& jumpHost = QString(),
                       int jumpPort = 22, const QString& jumpUser = QString(), const QString& jumpKeyPath = QString(),
                       const QString& sessionId = QString());
    void setX11Forwarding(bool enabled);
    void setKeepAliveSeconds(int seconds);
    void reloadMonitoringSettings();
    void setCipherAlgorithms(const QString& ciphers);
    void setKexAlgorithm(const QString& kex);
    void setMacAlgorithm(const QString& mac);
    void setTerminalType(const QString& terminalType);
    void setLanguage(const QString& language);
    void setInitialSize(int rows, int cols);
    void disconnectFromHost();
    void sendToShell(const QByteArray& data);
    void sendBreak();
    void resizePty(int rows, int cols);
    void listDirectory(const QString& path);
    void navigateDirectory(const QString& path);
    void downloadFile(const QString& remotePath, const QString& localPath);
    void uploadFile(const QString& localPath, const QString& remotePath);
    void deleteFile(const QString& remotePath, bool isDir);
    void createDirectory(const QString& path);
    void renamePath(const QString& oldPath, const QString& newPath);
    void chmodPath(const QString& path, int mode);
    void uploadDirectory(const QString& localPath, const QString& remoteBasePath);
    void uploadPreparedDirectory(const QString& localPath, const QString& remoteBasePath,
                                 const std::shared_ptr<const UploadFolderPlan>& plan);
    void cancelTransfer();
    void pauseTransfer();
    void resumeTransfer();
    void startTunnel(int index);
    void stopTunnel(int index);

signals:
    void connectionSuccess();
    void connectionFailed(const QString& error);
    void passwordRequired(const QString& prompt);
    void retryableConnectionFailure();
    void shellDataReceived(const QByteArray& data);
    void shellClosed();
    void directoryListed(const QString& path, const QList<SftpFile>& files);
    void operationFinished(bool success, const QString& error);
    void fileTransferred(const QString& localPath);
    void transferProgress(const QString& fileName, qint64 bytesDone, qint64 totalBytes);
    void tunnelStatus(const QString& message, bool active);
    void tunnelStateChanged(int index, bool active);
    void diagnosticMessage(const QString& message);
    void remoteStatsUpdated(double cpu, double mem, double disk, double uptimeSecs);
    void remoteDirectoryChanged(const QString& path);

private slots:
    void onSocketActivity();
    void onKeepAlive();
    void onStatsTimer();
    void pollRemoteDirectory();

    // NOLINTNEXTLINE(readability-redundant-access-specifiers) Qt MOC uses this section.
private:
    bool interrupted() const;
    void checkTransport();
    bool openSocket();
    void closeSocket();
    bool waitSocket(int timeoutMs);
    int retry(const std::function<int()>& fn);
    bool authenticateSession(const QString& user, const QString& keyPath, const QString& password,
                             bool bastion = false);
    void configureSession(LIBSSH2_SESSION* session, bool enableX11);
    static ssize_t proxySend(libssh2_socket_t socket, const void* buffer, size_t length, int flags, void** abstract);
    static ssize_t proxyRecv(libssh2_socket_t socket, void* buffer, size_t length, int flags, void** abstract);

    template <typename Fn> auto retryPtr(Fn&& fn) -> decltype(fn()) {
        QElapsedTimer deadline;
        deadline.start();
        while (!interrupted() && !m_transportFailed && deadline.elapsed() < 15000) {
            auto result = fn();
            if (result) {
                return result;
            }
            if (libssh2_session_last_errno(m_session) != LIBSSH2_ERROR_EAGAIN) {
                return nullptr;
            }
            if (!waitSocket(15000)) {
                return nullptr;
            }
        }
        if (m_connected && !interrupted()) {
            handleShellClosed();
        }
        return nullptr;
    }

    void openShell();
    QByteArray readRemoteProcFile(const QByteArray& path);
    QByteArray readRemoteLink(const QByteArray& path);
    QString listDirectoryImpl(const QString& path);
    void readShell();
    void handleShellClosed();
    void armNotifiers();
    void stopNotifiers();
    void setupX11Cookie();
    int connectToXServer();
    void handleX11Open(LIBSSH2_CHANNEL* channel, const char* shost, int sport);
    void pollX11Bridges();
    static void x11OpenCallback(LIBSSH2_SESSION* session, LIBSSH2_CHANNEL* channel, const char* shost, int sport,
                                void** abstract);

    bool finishUploadedFile(LIBSSH2_SFTP_HANDLE* handle, qint64 expectedSize, const QString& remotePath,
                            QString& error);
    bool ensureRemoteDirectory(const QString& remotePath, QString& error);
    bool uploadOneFile(const QString& localPath, const QString& remotePath, QString& error);
    bool uploadDirectoryContents(const QString& localDir, const QString& remoteDir, QString& error,
                                 const UploadFolderPlan* plan);
    bool transferCancelled() const {
        return m_transferCancelRequested.load(std::memory_order_relaxed);
    }
    void waitIfTransferPaused() const;

    void startStats();
    void pollStats();
    void finishStats();
    void closeStats();

    bool verifyHostKey();
    bool promptHostKey(const QString& host, const QString& fingerprint, const QString& keyType, bool changed);
    QString hostKeyFingerprint(const QByteArray& key) const;
    QString knownHostsPath() const;

    static void kbdIntResponseCallback(const char* name, int name_len, const char* instruction, int instruction_len,
                                       int num_prompts, const LIBSSH2_USERAUTH_KBDINT_PROMPT* prompts,
                                       LIBSSH2_USERAUTH_KBDINT_RESPONSE* responses, void** abstract);
    void handleKbdInt(const char* name, int name_len, const char* instruction, int instruction_len, int num_prompts,
                      const LIBSSH2_USERAUTH_KBDINT_PROMPT* prompts, LIBSSH2_USERAUTH_KBDINT_RESPONSE* responses);
    bool promptKbdInteractive(const QString& name, const QString& instruction, const QList<QByteArray>& promptTexts,
                              const QList<bool>& echoFlags, QStringList& answers);

    int m_sock = -1;
    LIBSSH2_SESSION* m_session = nullptr;
    LIBSSH2_CHANNEL* m_channel = nullptr;
    LIBSSH2_SFTP* m_sftp = nullptr;
    int m_jumpSock = -1;
    LIBSSH2_SESSION* m_jumpSession = nullptr;
    LIBSSH2_CHANNEL* m_jumpChannel = nullptr;
    bool m_proxyTransport = false;

    QString m_host;
    int m_port = 22;
    QString m_user;
    QString m_keyPath;
    QString m_sessionId;

    int m_ptyRows = 24;
    int m_ptyCols = 80;

    QTimer* m_statsTimer = nullptr;
    QTimer* m_directoryTimer = nullptr;
    QByteArray m_remoteShellPid;
    QString m_lastRemoteDirectory;
    QString m_requestedRemoteDirectory;
    QString m_directoryChangeInFlight;
    QElapsedTimer m_directoryChangeTimer;
    int m_directoryDiscoveryAttempts = 0;
    QTimer* m_transportTimer = nullptr;
    QTimer* m_keepAliveTimer = nullptr;
    QSocketNotifier* m_readNotifier = nullptr;
    QSocketNotifier* m_writeNotifier = nullptr;
    std::atomic_bool m_connected{false};
    bool m_transportFailed = false;
    // Total time spent waiting for the user to answer authentication prompts.
    qint64 m_promptElapsedMs = 0;
    QElapsedTimer m_connectionTimer;

    // Per-session SSH options (set before connectToHost)
    int m_keepAliveSeconds = 0;
    QString m_cryptCipher;
    QString m_kexAlgo;
    QString m_macAlgo;
    QString m_terminalType = QStringLiteral("xterm-256color");
    QString m_language;

    // non-blocking stats query state machine
    enum class StatsState { Idle, Opening, Execing, Writing, Reading, Closing, Freeing };
    StatsState m_statsState = StatsState::Idle;
    LIBSSH2_CHANNEL* m_statsChannel = nullptr;
    QByteArray m_statsBuffer;
    QByteArray m_statsCommand;
    QElapsedTimer m_statsSampleTimer;
    int m_statsIntervalSeconds = 3;
    bool m_statsEnabled = true;
    bool m_statsSamplePending = false;
    bool m_statsReceivedSample = false;
    bool m_remoteIsWindows = false;

    // Event-loop kick guard: when libssh2 is buffering data internally without
    // socket activity, onSocketActivity() re-arms itself via a queued kick. These
    // two members prevent the kick from spinning the event loop when no progress
    // is being made (m_activityProgress) or while a kick is already queued.
    bool m_activityProgress = false;
    bool m_socketKickPending = false;

    // X11 forwarding
    bool m_x11Forwarding = false;
    QString m_x11Display;
    QString m_x11Cookie;
    int m_x11Screen = 0;
    QList<X11Bridge*> m_x11Bridges;

    // Tunnels
    QList<TunnelConfig> m_tunnelConfigs;
    QList<SshTunnel*> m_tunnels;
    std::atomic_bool m_transferCancelRequested{false};
    std::atomic_bool m_transferPaused{false};
};
