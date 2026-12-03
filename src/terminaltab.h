#pragma once
#include <QTemporaryFile>
#include <QWidget>
#include <QProcess>
#include <QByteArray>
#include <QRegularExpression>
#include "session.h"
#include "sensitivedatafilter.h"

class QTermWidget;
class QLabel;
class QThread;
class QTimer;
class SshConnection;
class QFrame;
class QLineEdit;
class QPushButton;
class QCheckBox;
class ConPty;
class QFile;
class QEvent;
class QKeyEvent;
class QAxWidget;
class VncClientWidget;
class RdpClientWidget;
class QSerialPort;
class TerminalHighlighter;

class TerminalTab : public QWidget {
    Q_OBJECT
public:
    explicit TerminalTab(const Session& session, QWidget* parent = nullptr);
    ~TerminalTab() override;

    const Session& getSession() const {
        return m_session;
    }
    void setRemoteDirectory(const QString& path) {
        m_session.remoteDirectory = path;
    }
    QTermWidget* getTerminalWidget() const {
        return m_terminal;
    }
    bool isSsh() const {
        return m_session.type == SessionType::SSH;
    }
    const Session& session() const {
        return m_session;
    }
    bool isRdpOrVnc() const {
        return m_session.type == SessionType::RDP || m_session.type == SessionType::VNC;
    }
    bool isSessionActive() const {
        return m_isActive;
    }
    SshConnection* connection() const {
        return m_connection;
    }
    void startSshConnection();
    void updateFontFromSettings();
    void syncTerminalSize();
    void receiveSynchronizedKey(QKeyEvent* event, bool fromPaste);
    bool capturesApplicationShortcuts() const {
        return m_captureApplicationShortcuts;
    }
    void setCaptureApplicationShortcuts(bool enabled);
    void sendInputText(const QString& text);
    void sendSensitiveInputText(const QString& text);
    void sendRaw(const QString& text);
    void reportMacroMessage(const QString& message);
    void sendBreak();
    void sendCiscoEscape();
    void sendTelnetEscape();
    void sendBytes(const QByteArray& bytes);
    void sendSpecialCharacter(const QByteArray& bytes);
    void sendSerialFile();
    void cancelSerialFile();
    bool searchText(const QString& str, bool next, bool caseSensitive);
    void showTerminalSearch();
    void copySelection();
    void pasteSelection();
    void clearTerminal();

    void closeExternalProcess();

protected:
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

signals:
    void bell();
    void userKeyInput(QKeyEvent* event, bool fromPaste);
    void userStringInput(const QString& text);
    void terminalDataReceived(const QByteArray& data);
    void shortcutCaptureChanged(bool enabled);
    void promptDetected(const QString& prompt);
    void tabFinished();
    void titleChanged(const QString& title);
    void remoteDirChanged(const QString& dir);
    void reconnectRequested(const Session& session);
    void closeRequested();
    void exitRequested();

private slots:
    void onTerminalFinished();
    void onRemoteDirChanged(const QString& dir);
    void onTitleChanged();
    void showTerminalContextMenu(const QPoint& pos);
    void onSendData(const char* data, int size);
    void showSearchFrame();
    void hideSearchFrame();
    void onSearchNext();
    void onSearchPrev();

    // NOLINTNEXTLINE(readability-redundant-access-specifiers) Qt MOC uses this section.
private:
    bool m_sendingRawBytes = false;
    void launchExternalClient();
    void setupSshTerminal();
    void setupLocalTerminal();
    void finishSerialSession(const QString& message);
    void setupWindowsConPty(const QString& program, const QStringList& args);
    void applySshOptions();
    void attemptSshConnection(const QString& password);
    void setupWindowsRdpActiveX();
    void setupEmbeddedVnc();
    void setupEmbeddedRdp();
    void startConPtyPolling();
    void pollConPtyOutput();
    void startLogging();
    void logData(const QByteArray& data);
    void maybeScheduleReconnect();
    void requestReconnect();
    void showStoppedPrompt();
    void saveTerminalOutput();
    void applyTerminalSize(int rows, int cols);
    void feedTerminalData(const QByteArray& data);
    void recordTerminalData(const QByteArray& data);
    QWidget* terminalView() const;
    bool hasSelection() const;
    void doSendText(const QString& text);
    void doToggleSearchBar();
    void doFocusTerminal();
    void doCopy();
    void doPaste(bool forceReview = false, bool primarySelection = false);
    void doClear();
    void doZoomIn();
    void doZoomOut();
    void recordCommand(const QString& command);
    void recordTypedInput(const QByteArray& data);
    void showCommandHistory();
    void handleXmodemInput(const QByteArray& data);
    void sendXmodemPacket();
    void finishXmodem(bool success, const QString& message);
    void finishZmodem(bool success, const QString& message);

    Session m_session;
    QTermWidget* m_terminal = nullptr;
    TerminalHighlighter* m_highlighter = nullptr;
    QLabel* m_statusLabel = nullptr;
    QPushButton* m_reconnectButton = nullptr;
    QWidget* m_embeddedContainer = nullptr;
    QProcess* m_externalProcess = nullptr;
    SshConnection* m_connection = nullptr;
    QThread* m_connectionThread = nullptr;
    QFile* m_logFile = nullptr;
    QTimer* m_reconnectTimer = nullptr;
    int m_sshAttempts = 0;
    bool m_sshAttemptPending = false;
    QAxWidget* m_rdpWidget = nullptr;
    QTimer* m_rdpPollTimer = nullptr;
    bool m_rdpWasConnected = false;
    bool m_rdpDynamicResolution = true;
    VncClientWidget* m_vncWidget = nullptr;
    RdpClientWidget* m_nativeRdpWidget = nullptr;
    QSerialPort* m_serialPort = nullptr;
#ifdef Q_OS_WIN
    ConPty* m_conpty = nullptr;
    QTimer* m_conptyPollTimer = nullptr;
    bool m_conptyStarted = false;
    QString m_pendingShell;
#endif
    bool m_captureApplicationShortcuts = false;
    QWidget* m_shortcutCaptureBar = nullptr;
    bool m_isActive = true;
    bool m_closing = false;
    bool m_stopPromptShown = false;
    QTemporaryFile m_outputSpool;
    QByteArray m_directoryBuffer;
    QByteArray m_promptBuffer;
    QRegularExpression m_promptPattern;
    QString m_lastDetectedPrompt;
    QByteArray m_commandInputBuffer;
    bool m_sendingSensitiveInput = false;
    SensitiveDataFilter m_sensitiveLogFilter;
    SensitiveDataFilter m_sensitiveOutputFilter;
    QFile* m_xmodemFile = nullptr;
    QTimer* m_xmodemTimer = nullptr;
    QByteArray m_xmodemPacket;
    int m_xmodemBlock = 1;
    int m_xmodemRetries = 0;
    bool m_xmodemCrcMode = true;
    bool m_xmodemWaitingEotAck = false;
    bool m_ymodem = false;
    bool m_ymodemHeaderPending = false;
    bool m_ymodemFinalHeader = false;
    QString m_ymodemFileName;
    QProcess* m_zmodemProcess = nullptr;
    QString m_zmodemFileName;

    QFrame* m_searchFrame = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QPushButton* m_btnPrev = nullptr;
    QPushButton* m_btnNext = nullptr;
    QCheckBox* m_caseSensitiveCheck = nullptr;
};
