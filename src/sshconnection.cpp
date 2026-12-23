#include "sshconnection.h"
#include "uploadfolderentries.h"
#include "sshbreak.h"
#include "apppaths.h"
#include "keyring.h"
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QThread>
#include <QProcess>
#include <QRegularExpression>
#include <QSocketNotifier>
#include <QTimer>
#include <QScopeGuard>
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <QSettings>
#include <mutex>
#include <QCryptographicHash>
#include <QApplication>
#include <QMessageBox>
#include "localizedmessagebox.h"
#include <QInputDialog>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
using SockLenT = int;
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
using SockLenT = socklen_t;
#endif

namespace {

bool sameTunnel(const TunnelConfig& left, const TunnelConfig& right) {
    return left.type == right.type && left.localPort == right.localPort && left.remoteHost == right.remoteHost &&
           left.remotePort == right.remotePort && left.socksUsername == right.socksUsername &&
           left.socksPassword == right.socksPassword;
}

#ifdef Q_OS_WIN
int lastError() {
    return WSAGetLastError();
}
bool wouldBlock(int err) {
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
}
void closeSocketFd(int sock) {
    ::closesocket(sock);
}
ssize_t sockRead(int sock, void* buf, size_t len) {
    return ::recv(sock, static_cast<char*>(buf), static_cast<int>(len), 0);
}
ssize_t sockWrite(int sock, const void* buf, size_t len) {
    return ::send(sock, static_cast<const char*>(buf), static_cast<int>(len), 0);
}
#else
int lastError() {
    return errno;
}
bool wouldBlock(int err) {
    return err == EWOULDBLOCK || err == EINPROGRESS;
}
void closeSocketFd(int sock) {
    ::close(sock);
}
ssize_t sockRead(int sock, void* buf, size_t len) {
    return ::read(sock, buf, len);
}
ssize_t sockWrite(int sock, const void* buf, size_t len) {
    return ::write(sock, buf, len);
}
#endif

void setNonBlocking(int sock) {
#ifdef Q_OS_WIN
    u_long mode = 1;
    ioctlsocket(sock, FIONBIO, &mode);
#else
    int flags = fcntl(sock, F_GETFL, 0);
    fcntl(sock, F_SETFL, flags | O_NONBLOCK);
#endif
}

QString hostKeyTypeName(int type) {
    switch (type) {
    case LIBSSH2_HOSTKEY_TYPE_RSA:
        return QStringLiteral("ssh-rsa");
    case LIBSSH2_HOSTKEY_TYPE_DSS:
        return QStringLiteral("ssh-dss");
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_256:
        return QStringLiteral("ecdsa-sha2-nistp256");
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_384:
        return QStringLiteral("ecdsa-sha2-nistp384");
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_521:
        return QStringLiteral("ecdsa-sha2-nistp521");
    case LIBSSH2_HOSTKEY_TYPE_ED25519:
        return QStringLiteral("ssh-ed25519");
    default:
        return QStringLiteral("ssh-unknown");
    }
}

int knownhostKeyType(int type) {
    // Map the libssh2 session host key type to the LIBSSH2_KNOWNHOST_KEY_*
    // bit that libssh2_knownhost_addc() requires (the key type must be set in
    // the typemask, otherwise it fails with LIBSSH2_ERROR_INVAL).
    switch (type) {
    case LIBSSH2_HOSTKEY_TYPE_RSA:
        return LIBSSH2_KNOWNHOST_KEY_SSHRSA;
    case LIBSSH2_HOSTKEY_TYPE_DSS:
        return LIBSSH2_KNOWNHOST_KEY_SSHDSS;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_256:
        return LIBSSH2_KNOWNHOST_KEY_ECDSA_256;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_384:
        return LIBSSH2_KNOWNHOST_KEY_ECDSA_384;
    case LIBSSH2_HOSTKEY_TYPE_ECDSA_521:
        return LIBSSH2_KNOWNHOST_KEY_ECDSA_521;
    case LIBSSH2_HOSTKEY_TYPE_ED25519:
        return LIBSSH2_KNOWNHOST_KEY_ED25519;
    default:
        return LIBSSH2_KNOWNHOST_KEY_UNKNOWN;
    }
}

} // namespace

SshConnection::SshConnection() = default;

SshConnection::~SshConnection() {
    disconnectFromHost();
}

bool SshConnection::interrupted() const {
    return QThread::currentThread()->isInterruptionRequested();
}

void SshConnection::checkTransport() {
    if (!m_connected) {
        return;
    }
    const int socket = m_jumpSock >= 0 ? m_jumpSock : m_sock;
    char byte;
    const int result = ::recv(socket, &byte, 1, MSG_PEEK);
    if (result == 0 || (result < 0 && !wouldBlock(lastError()))) {
        handleShellClosed();
    } else {
        readShell();
    }
}

bool SshConnection::openSocket() {
    if (interrupted()) {
        return false;
    }
    m_sock = ::socket(AF_INET, SOCK_STREAM, 0);
    if (m_sock < 0) {
        emit connectionFailed(QString("socket() failed: %1").arg(lastError()));
        return false;
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* res = nullptr;
    QByteArray portBytes = QString::number(m_port).toUtf8();
    int rc = getaddrinfo(m_host.toUtf8().constData(), portBytes.constData(), &hints, &res);
    if (rc != 0 || (res == nullptr)) {
        emit connectionFailed(QString("Could not resolve host %1").arg(m_host));
        closeSocketFd(m_sock);
        m_sock = -1;
        return false;
    }

    setNonBlocking(m_sock);

    int flag = 1;
    ::setsockopt(m_sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&flag), sizeof(flag));
    ::setsockopt(m_sock, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&flag), sizeof(flag));
#ifdef TCP_KEEPIDLE
    int idle = 15;
    int interval = 5;
    int probes = 3;
    ::setsockopt(m_sock, IPPROTO_TCP, TCP_KEEPIDLE, reinterpret_cast<const char*>(&idle), sizeof(idle));
    ::setsockopt(m_sock, IPPROTO_TCP, TCP_KEEPINTVL, reinterpret_cast<const char*>(&interval), sizeof(interval));
    ::setsockopt(m_sock, IPPROTO_TCP, TCP_KEEPCNT, reinterpret_cast<const char*>(&probes), sizeof(probes));
#endif
#ifdef TCP_USER_TIMEOUT
    int transportTimeout = 15000;
    ::setsockopt(m_sock, IPPROTO_TCP, TCP_USER_TIMEOUT, reinterpret_cast<const char*>(&transportTimeout),
                 sizeof(transportTimeout));
#endif
    int bufSize = 262144;
    ::setsockopt(m_sock, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));
    ::setsockopt(m_sock, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&bufSize), sizeof(bufSize));

    int cres = ::connect(m_sock, res->ai_addr, static_cast<SockLenT>(res->ai_addrlen));
    freeaddrinfo(res);

    if (cres != 0 && !wouldBlock(lastError())) {
        emit connectionFailed(QString("connect() failed: %1").arg(lastError()));
        closeSocketFd(m_sock);
        m_sock = -1;
        return false;
    }

    // Wait for the connection to complete (writable) with a 10s timeout.
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(m_sock, &wfds);
    struct timeval tv;
    tv.tv_sec = 10;
    tv.tv_usec = 0;
    int sres = select(m_sock + 1, nullptr, &wfds, nullptr, &tv);
    if (sres <= 0) {
        emit connectionFailed("TCP connection timeout");
        closeSocketFd(m_sock);
        m_sock = -1;
        return false;
    }

    int soerr = 0;
    SockLenT len = sizeof(soerr);
    getsockopt(m_sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soerr), &len);
    if (soerr != 0) {
        emit connectionFailed(QString("TCP connect error: %1").arg(soerr));
        closeSocketFd(m_sock);
        m_sock = -1;
        return false;
    }

    return true;
}

void SshConnection::closeSocket() {
    if (m_sock >= 0) {
        closeSocketFd(m_sock);
        m_sock = -1;
    }
}

bool SshConnection::waitSocket(int timeoutMs) {
    if ((m_session == nullptr) || interrupted()) {
        return false;
    }

    LIBSSH2_SESSION* waitSession = m_proxyTransport && (m_jumpSession != nullptr) ? m_jumpSession : m_session;
    const int waitSock = m_proxyTransport && m_jumpSock >= 0 ? m_jumpSock : m_sock;
    if (waitSock < 0) {
        return false;
    }
    int dir = libssh2_session_block_directions(waitSession);
    if (dir == 0) {
        // libssh2 does not need to wait on the socket (it has buffered data to
        // process); yield briefly to avoid a busy loop, then let the caller
        // retry the call immediately.
#ifdef Q_OS_WIN
        Sleep(10);
#else
        usleep(10000);
#endif
        return true;
    }

    QElapsedTimer deadline;
    deadline.start();
    while (!interrupted() && deadline.elapsed() < timeoutMs) {
        fd_set rfds;
        fd_set wfds;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        if ((dir & LIBSSH2_SESSION_BLOCK_INBOUND) != 0) {
            FD_SET(waitSock, &rfds);
        }
        if ((dir & LIBSSH2_SESSION_BLOCK_OUTBOUND) != 0) {
            FD_SET(waitSock, &wfds);
        }
        timeval tv{0, 100000};
        const int rc = select(waitSock + 1, &rfds, &wfds, nullptr, &tv);
        if (rc > 0) {
            return true;
        }
        if (rc < 0) {
            break;
        }
    }
    if (m_connected && !interrupted()) {
        handleShellClosed();
    }
    return false;
}

int SshConnection::retry(const std::function<int()>& fn) {
    QElapsedTimer deadline;
    deadline.start();
    const qint64 promptElapsedAtStart = m_promptElapsedMs;
    int rc = -1;
    while (!interrupted() && !m_transportFailed && (rc = fn()) == LIBSSH2_ERROR_EAGAIN) {
        // Prompts can run inside fn(); typing time is not network time.
        if (deadline.elapsed() - (m_promptElapsedMs - promptElapsedAtStart) >= 15000) {
            if (m_connected) {
                handleShellClosed();
            }
            return -1;
        }
        if (!waitSocket(15000)) {
            return -1;
        }
    }
    if (m_connected && (rc == LIBSSH2_ERROR_SOCKET_RECV || rc == LIBSSH2_ERROR_SOCKET_SEND ||
                        rc == LIBSSH2_ERROR_SOCKET_DISCONNECT || rc == LIBSSH2_ERROR_TIMEOUT)) {
        handleShellClosed();
    }
    return interrupted() ? -1 : rc;
}

QString SshConnection::knownHostsPath() const {
    return AppPaths::configDir() + QStringLiteral("/known_hosts");
}

QString SshConnection::hostKeyFingerprint(const QByteArray& key) const {
    QByteArray hash = QCryptographicHash::hash(key, QCryptographicHash::Sha256);
    QString b64 = QString::fromLatin1(hash.toBase64());
    b64.remove('=');
    return QStringLiteral("SHA256:") + b64;
}

bool SshConnection::promptHostKey(const QString& host, const QString& fingerprint, const QString& keyType,
                                  bool changed) {
    bool accept = false;

    auto showDialog = [&] {
        QString text;
        if (changed) {
            text = tr("WARNING: The host key for '%1' has CHANGED!\n\n"
                      "This could mean someone is intercepting your connection (man-in-the-middle attack)\n"
                      "or that the server administrator changed the key.\n\n"
                      "New key fingerprint (%2):\n%3\n\n"
                      "Continue connecting anyway?")
                       .arg(host, keyType, fingerprint);
        } else {
            text = tr("The authenticity of host '%1' can't be established.\n\n"
                      "%2 key fingerprint:\n%3\n\n"
                      "Are you sure you want to continue connecting and remember this key?")
                       .arg(host, keyType, fingerprint);
        }

        QMessageBox box;
        box.setIcon(changed ? QMessageBox::Warning : QMessageBox::Question);
        box.setWindowTitle(tr("Host Key Verification"));
        box.setText(text);
        box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
        box.setDefaultButton(QMessageBox::No);
        localizeMessageBoxButtons(box);
        accept = (box.exec() == QMessageBox::Yes);
    };

    if (QThread::currentThread() == qApp->thread()) {
        showDialog();
    } else {
        QMetaObject::invokeMethod(qApp, showDialog, Qt::BlockingQueuedConnection);
    }
    return accept;
}

bool SshConnection::verifyHostKey() {
    size_t keyLen = 0;
    int keyType = LIBSSH2_HOSTKEY_TYPE_UNKNOWN;
    const char* key = libssh2_session_hostkey(m_session, &keyLen, &keyType);
    if ((key == nullptr) || keyLen == 0) {
        return true;
    }

    const int typemask = LIBSSH2_KNOWNHOST_TYPE_PLAIN | LIBSSH2_KNOWNHOST_KEYENC_RAW | knownhostKeyType(keyType);

    LIBSSH2_KNOWNHOSTS* hosts = libssh2_knownhost_init(m_session);
    if (hosts == nullptr) {
        return true;
    }

    QString path = knownHostsPath();
    if (QFile::exists(path)) {
        libssh2_knownhost_readfile(hosts, path.toUtf8().constData(), LIBSSH2_KNOWNHOST_FILE_OPENSSH);
    }

    struct libssh2_knownhost* store = nullptr;
    int rc = libssh2_knownhost_checkp(hosts, m_host.toUtf8().constData(), m_port, key, keyLen, typemask, &store);

    bool ok = true;
    bool modified = false;

    if (rc == LIBSSH2_KNOWNHOST_CHECK_MATCH) {
        ok = true;
    } else if (rc == LIBSSH2_KNOWNHOST_CHECK_MISMATCH) {
        ok = promptHostKey(m_host, hostKeyFingerprint(QByteArray(key, static_cast<int>(keyLen))),
                           hostKeyTypeName(keyType), true);
        emit diagnosticMessage(ok ? QStringLiteral("Changed host key accepted for %1").arg(m_host)
                                  : QStringLiteral("Changed host key rejected for %1").arg(m_host));
        if (ok && (store != nullptr)) {
            libssh2_knownhost_del(hosts, store);
            modified = true;
        }
    } else {
        // NOTFOUND or FAILURE: prompt for first-time trust.
        ok = promptHostKey(m_host, hostKeyFingerprint(QByteArray(key, static_cast<int>(keyLen))),
                           hostKeyTypeName(keyType), false);
        emit diagnosticMessage(ok ? QStringLiteral("New host key trusted for %1").arg(m_host)
                                  : QStringLiteral("New host key rejected for %1").arg(m_host));
        if (ok) {
            modified = true;
        }
    }

    if (ok && modified) {
        struct libssh2_knownhost* added = nullptr;
        if (libssh2_knownhost_addc(hosts, m_host.toUtf8().constData(), nullptr, key, keyLen, nullptr, 0, typemask,
                                   &added) == 0) {
            QDir().mkpath(QFileInfo(path).absolutePath());
            libssh2_knownhost_writefile(hosts, path.toUtf8().constData(), LIBSSH2_KNOWNHOST_FILE_OPENSSH);
        }
    }

    libssh2_knownhost_free(hosts);
    return ok;
}

void SshConnection::kbdIntResponseCallback(const char* name, int name_len, const char* instruction, int instruction_len,
                                           int num_prompts, const LIBSSH2_USERAUTH_KBDINT_PROMPT* prompts,
                                           LIBSSH2_USERAUTH_KBDINT_RESPONSE* responses, void** abstract) {
    SshConnection* self = static_cast<SshConnection*>(*abstract);
    if (self == nullptr) {
        for (int i = 0; i < num_prompts; ++i) {
            responses[i].text = nullptr;
            responses[i].length = 0;
        }
        return;
    }
    self->handleKbdInt(name, name_len, instruction, instruction_len, num_prompts, prompts, responses);
}

void SshConnection::handleKbdInt(const char* name, int name_len, const char* instruction, int instruction_len,
                                 int num_prompts, const LIBSSH2_USERAUTH_KBDINT_PROMPT* prompts,
                                 LIBSSH2_USERAUTH_KBDINT_RESPONSE* responses) {
    const QString nameStr = QString::fromUtf8(name, name_len);
    const QString instrStr = QString::fromUtf8(instruction, instruction_len);

    QList<QByteArray> promptTexts;
    QList<bool> echoFlags;
    for (int i = 0; i < num_prompts; ++i) {
        promptTexts.append(
            QByteArray(reinterpret_cast<const char*>(prompts[i].text), static_cast<int>(prompts[i].length)));
        echoFlags.append(prompts[i].echo != 0);
    }

    QStringList answers;
    const bool ok = promptKbdInteractive(nameStr, instrStr, promptTexts, echoFlags, answers);

    for (int i = 0; i < num_prompts; ++i) {
        if (ok && i < answers.size() && !answers[i].isEmpty()) {
            const QByteArray a = answers[i].toUtf8();
            responses[i].text = static_cast<char*>(malloc(static_cast<size_t>(a.size()) + 1));
            if (responses[i].text != nullptr) {
                memcpy(responses[i].text, a.constData(), static_cast<size_t>(a.size()));
                responses[i].text[a.size()] = '\0';
                responses[i].length = static_cast<unsigned int>(a.size());
            } else {
                responses[i].length = 0;
            }
        } else {
            responses[i].text = nullptr;
            responses[i].length = 0;
        }
    }
}

bool SshConnection::promptKbdInteractive(const QString& name, const QString& instruction,
                                         const QList<QByteArray>& promptTexts, const QList<bool>& echoFlags,
                                         QStringList& answers) {
    bool ok = false;

    auto doPrompt = [&] {
        QString header;
        if (!name.isEmpty()) {
            header += name + "\n";
        }
        if (!instruction.isEmpty()) {
            header += instruction + "\n";
        }

        for (int i = 0; i < promptTexts.size(); ++i) {
            const QString prompt = QString::fromUtf8(promptTexts[i]);
            bool okOne = false;
            QString answer = QInputDialog::getText(nullptr, tr("SSH Authentication"), header + prompt,
                                                   echoFlags[i] ? QLineEdit::Normal : QLineEdit::Password, "", &okOne);
            if (!okOne) {
                answers.clear();
                ok = false;
                return;
            }
            answers.append(answer);
        }
        ok = true;
    };

    QElapsedTimer promptTimer;
    promptTimer.start();
    if (QThread::currentThread() == qApp->thread()) {
        doPrompt();
    } else {
        QMetaObject::invokeMethod(qApp, doPrompt, Qt::BlockingQueuedConnection);
    }
    m_promptElapsedMs += promptTimer.elapsed();
    return ok;
}

void SshConnection::configureSession(LIBSSH2_SESSION* session, bool enableX11) {
    libssh2_session_set_timeout(session, 5000);
    libssh2_session_set_blocking(session, 0);
    if (!m_cryptCipher.isEmpty()) {
        libssh2_session_method_pref(session, LIBSSH2_METHOD_CRYPT_CS, m_cryptCipher.toUtf8().constData());
        libssh2_session_method_pref(session, LIBSSH2_METHOD_CRYPT_SC, m_cryptCipher.toUtf8().constData());
    }
    if (!m_macAlgo.isEmpty()) {
        libssh2_session_method_pref(session, LIBSSH2_METHOD_MAC_CS, m_macAlgo.toUtf8().constData());
        libssh2_session_method_pref(session, LIBSSH2_METHOD_MAC_SC, m_macAlgo.toUtf8().constData());
    }
    if (!m_kexAlgo.isEmpty()) {
        libssh2_session_method_pref(session, LIBSSH2_METHOD_KEX, m_kexAlgo.toUtf8().constData());
    }
    if (enableX11) {
        libssh2_session_callback_set2(session, LIBSSH2_CALLBACK_X11,
                                      reinterpret_cast<libssh2_cb_generic*>(&SshConnection::x11OpenCallback));
    }
}

bool SshConnection::authenticateSession(const QString& user, const QString& keyPath, const QString& password,
                                        bool bastion) {
    // libssh2's public-key authentication is a multi-packet exchange. Keep
    // this short initial exchange blocking so it cannot be interrupted between
    // the public-key probe and the signed request; the interactive session
    // returns to non-blocking I/O immediately afterwards.
    libssh2_session_set_blocking(m_session, 1);
    int rc = 0;
    bool authenticated = false;

    const QByteArray userBytes = user.toUtf8();
    char* availableMethods = libssh2_userauth_list(m_session, userBytes.constData(), userBytes.size());
    if (availableMethods != nullptr) {
        emit diagnosticMessage(
            QStringLiteral("SSH authentication methods offered: %1").arg(QString::fromLatin1(availableMethods)));
    }

    if (!keyPath.isEmpty()) {
        emit diagnosticMessage(QStringLiteral("Trying SSH public-key authentication"));
        rc = retry([this, &user, &keyPath] {
            return libssh2_userauth_publickey_fromfile(m_session, user.toUtf8().constData(), nullptr,
                                                       keyPath.toUtf8().constData(), nullptr);
        });
        authenticated = rc == 0;
        if (authenticated) {
            emit diagnosticMessage(QStringLiteral("SSH public-key authentication succeeded"));
        } else {
            char* publicKeyError = nullptr;
            const int publicKeyErrorCode = libssh2_session_last_error(m_session, &publicKeyError, nullptr, 0);
            emit diagnosticMessage(
                QStringLiteral("SSH public-key authentication failed: %1 (%2) %3")
                    .arg(rc)
                    .arg(publicKeyErrorCode)
                    .arg((publicKeyError != nullptr) ? QString::fromUtf8(publicKeyError) : QString()));
        }
    }

    if (!authenticated && !password.isEmpty()) {
        emit diagnosticMessage(QStringLiteral("Trying SSH password authentication"));
        rc = retry([this, &user, &password] {
            return libssh2_userauth_password(m_session, user.toUtf8().constData(), password.toUtf8().constData());
        });
        authenticated = rc == 0;
        emit diagnosticMessage(authenticated ? QStringLiteral("SSH password authentication succeeded")
                                             : QStringLiteral("SSH password authentication failed"));
    }

    if (!authenticated && keyPath.isEmpty() && password.isEmpty()) {
        emit diagnosticMessage(QStringLiteral("Trying SSH agent authentication"));
        LIBSSH2_AGENT* agent = libssh2_agent_init(m_session);
        if (agent != nullptr) {
            const int agentConnectRc = retry([&agent] { return libssh2_agent_connect(agent); });
            const int agentListRc =
                agentConnectRc == 0 ? retry([&agent] { return libssh2_agent_list_identities(agent); }) : agentConnectRc;
            emit diagnosticMessage(
                QStringLiteral("SSH agent setup result: connect=%1, list=%2").arg(agentConnectRc).arg(agentListRc));
            if (agentListRc == 0) {
                struct libssh2_agent_publickey* identity = nullptr;
                struct libssh2_agent_publickey* previous = nullptr;
                while (retry([&agent, &identity, &previous] {
                           return libssh2_agent_get_identity(agent, &identity, previous);
                       }) == 0) {
                    rc = retry([this, &agent, &identity, &user] {
                        return libssh2_agent_userauth(agent, user.toUtf8().constData(), identity);
                    });
                    emit diagnosticMessage(QStringLiteral("SSH agent identity authentication result: %1").arg(rc));
                    if (rc == 0) {
                        authenticated = true;
                        break;
                    }
                    previous = identity;
                }
                if (!authenticated) {
                    emit diagnosticMessage(QStringLiteral("SSH agent did not authenticate any available identity"));
                }
            }
            libssh2_agent_disconnect(agent);
            libssh2_agent_free(agent);
        }
    }

    if (!authenticated) {
        emit diagnosticMessage(QStringLiteral("Trying SSH keyboard-interactive authentication"));
        // In blocking mode libssh2 counts the time the user spends typing in
        // the response callback against its API timeout, and gives up before
        // reading the server's reply. Let retry() enforce the deadline instead.
        libssh2_session_set_blocking(m_session, 0);
        rc = retry([this, &user] {
            return libssh2_userauth_keyboard_interactive_ex(m_session, user.toUtf8().constData(),
                                                            static_cast<unsigned int>(user.toUtf8().size()),
                                                            &SshConnection::kbdIntResponseCallback);
        });
        libssh2_session_set_blocking(m_session, 1);
        authenticated = rc == 0;
        emit diagnosticMessage(authenticated ? QStringLiteral("SSH keyboard-interactive authentication succeeded")
                                             : QStringLiteral("SSH keyboard-interactive authentication failed"));
    }

    if (!authenticated && bastion) {
        QStringList answers;
        const QByteArray prompt = tr("Bastion password for %1@%2:").arg(user, m_host).toUtf8();
        if (promptKbdInteractive(QString(), QString(), {prompt}, {false}, answers) && !answers.isEmpty()) {
            const QByteArray passwordBytes = answers.first().toUtf8();
            rc = retry([this, &userBytes, &passwordBytes] {
                return libssh2_userauth_password(m_session, userBytes.constData(), passwordBytes.constData());
            });
            authenticated = rc == 0;
        }
    }

    if (!authenticated) {
        char* errorMessage = nullptr;
        const int errorCode = libssh2_session_last_error(m_session, &errorMessage, nullptr, 0);
        const QString detail =
            QStringLiteral("SSH authentication failed for %1@%2: %3 (%4)")
                .arg(user, m_host, (errorMessage != nullptr) ? QString::fromUtf8(errorMessage) : tr("unknown error"))
                .arg(errorCode);
        emit diagnosticMessage(detail);
        emit connectionFailed(detail);
        if (!bastion) {
            emit passwordRequired(QStringLiteral("Password required for %1@%2").arg(user, m_host));
        }
    }
    libssh2_session_set_blocking(m_session, 0);
    return authenticated;
}

ssize_t SshConnection::proxySend(libssh2_socket_t socket, const void* buffer, size_t length, int flags,
                                 void** abstract) {
    Q_UNUSED(socket);
    Q_UNUSED(flags);
    auto* self = (abstract != nullptr) ? static_cast<SshConnection*>(*abstract) : nullptr;
    if ((self == nullptr) || (self->m_jumpSession == nullptr) || (self->m_jumpChannel == nullptr)) {
        return -1;
    }
    const ssize_t rc = libssh2_channel_write(self->m_jumpChannel, static_cast<const char*>(buffer), length);
    if (rc == LIBSSH2_ERROR_EAGAIN) {
        return -EAGAIN;
    }
    return rc;
}

ssize_t SshConnection::proxyRecv(libssh2_socket_t socket, void* buffer, size_t length, int flags, void** abstract) {
    Q_UNUSED(socket);
    Q_UNUSED(flags);
    auto* self = (abstract != nullptr) ? static_cast<SshConnection*>(*abstract) : nullptr;
    if ((self == nullptr) || (self->m_jumpSession == nullptr) || (self->m_jumpChannel == nullptr)) {
        return -1;
    }
    const ssize_t rc = libssh2_channel_read(self->m_jumpChannel, static_cast<char*>(buffer), length);
    if (rc == LIBSSH2_ERROR_EAGAIN) {
        return -EAGAIN;
    }
    return rc;
}

void SshConnection::startTunnel(int index) {
    if (!m_connected || index < 0 || index >= m_tunnelConfigs.size()) {
        return;
    }

    const TunnelConfig config = m_tunnelConfigs.at(index);
    for (SshTunnel* tunnel : m_tunnels) {
        if ((tunnel != nullptr) && sameTunnel(tunnel->config(), config)) {
            return;
        }
    }

    auto* tunnel = new SshTunnel(m_session, config, this);
    connect(tunnel, &SshTunnel::activityRequested, this, &SshConnection::onSocketActivity);
    const QString type =
        config.type == TunnelConfig::Type::Local
            ? QStringLiteral("local")
            : (config.type == TunnelConfig::Type::Remote ? QStringLiteral("remote") : QStringLiteral("SOCKS5"));
    const int port = config.type == TunnelConfig::Type::Remote ? config.remotePort : config.localPort;
    connect(tunnel, &SshTunnel::connectionCountChanged, this, [this, type, port](int count) {
        emit tunnelStatus(
            QStringLiteral("%1 tunnel on port %2: %3 active connection(s)").arg(type).arg(port).arg(count), true);
    });
    if (!tunnel->start()) {
        emit tunnelStatus(QStringLiteral("Failed to start %1 tunnel on port %2").arg(type).arg(port), false);
        tunnel->deleteLater();
        emit tunnelStateChanged(index, false);
        return;
    }
    m_tunnels.append(tunnel);
    emit tunnelStatus(QStringLiteral("Tunnel %1 listening on port %2").arg(type).arg(port), true);
    emit tunnelStateChanged(index, true);
}

void SshConnection::stopTunnel(int index) {
    if (index < 0 || index >= m_tunnelConfigs.size()) {
        return;
    }

    const TunnelConfig config = m_tunnelConfigs.at(index);
    for (int i = 0; i < m_tunnels.size(); ++i) {
        SshTunnel* tunnel = m_tunnels.at(i);
        if ((tunnel != nullptr) && sameTunnel(tunnel->config(), config)) {
            tunnel->stop();
            delete tunnel;
            m_tunnels.removeAt(i);
            emit tunnelStatus(QStringLiteral("Tunnel %1 stopped").arg(index + 1), false);
            break;
        }
    }
    emit tunnelStateChanged(index, false);
}

void SshConnection::connectToHost(const QString& host, int port, const QString& user, const QString& keyPath,
                                  const QString& password, const QList<TunnelConfig>& tunnels, const QString& jumpHost,
                                  int jumpPort, const QString& jumpUser, const QString& jumpKeyPath,
                                  const QString& sessionId) {
    m_host = host;
    m_port = port;
    m_user = user;
    m_keyPath = keyPath;
    m_sessionId = sessionId;
    emit diagnosticMessage(QStringLiteral("Starting SSH connection to %1:%2 as %3").arg(host).arg(port).arg(user));

    // Tear down the previous session before storing the tunnel configuration
    // for the new one; disconnectFromHost() clears the old tunnel list.
    disconnectFromHost();

    m_transportFailed = false;
    m_tunnelConfigs = tunnels;
    for (int i = 0; i < m_tunnelConfigs.size(); ++i) {
        TunnelConfig& tunnel = m_tunnelConfigs[i];
        if (tunnel.type == TunnelConfig::Type::Dynamic && !tunnel.socksUsername.isEmpty() &&
            tunnel.socksPassword.isEmpty()) {
            tunnel.socksPassword = Keyring::lookupPassword(QStringLiteral("%1:socks:%2").arg(m_sessionId).arg(i));
        }
    }
    m_connectionTimer.start();

    static std::once_flag initFlag;
    std::call_once(initFlag, [] { libssh2_init(0); });

    QString resolvedJumpHost = jumpHost.trimmed();
    int resolvedJumpPort = jumpPort;
    QString resolvedJumpUser = jumpUser;
    QString resolvedJumpKey = jumpKeyPath;
    QString jumpCredentialId = m_sessionId.isEmpty() ? QString() : m_sessionId + QStringLiteral(":jump");
    bool linkedBastion = false;
    const QList<Session> savedSessions = SessionManager::loadSessions();
    for (const Session& saved : savedSessions) {
        if (saved.id != m_sessionId || saved.jumpSessionId.isEmpty()) {
            continue;
        }
        bool found = false;
        for (const Session& bastion : savedSessions) {
            if (bastion.id != saved.jumpSessionId) {
                continue;
            }
            if (bastion.id == saved.id || bastion.type != SessionType::SSH || !bastion.jumpHost.trimmed().isEmpty() ||
                !bastion.jumpSessionId.isEmpty() || bastion.host.trimmed().isEmpty()) {
                break;
            }
            resolvedJumpHost = bastion.host.trimmed();
            resolvedJumpPort = bastion.port;
            resolvedJumpUser = bastion.user;
            resolvedJumpKey = bastion.keyPath;
            jumpCredentialId = bastion.id;
            linkedBastion = true;
            found = true;
            break;
        }
        if (!found) {
            emit connectionFailed(tr("The saved bastion session is unavailable or is not a direct SSH session."));
            return;
        }
        break;
    }
    const bool useJump = !resolvedJumpHost.isEmpty();
    if (useJump) {
        // Establish and authenticate the bastion first. The active fields are
        // temporarily pointed at the bastion because retry(), host-key
        // verification and keyboard-interactive prompts use them.
        const QString targetHost = m_host;
        const int targetPort = m_port;
        const QString targetUser = m_user;
        const QString targetKey = m_keyPath;
        m_host = resolvedJumpHost;
        m_port = resolvedJumpPort > 0 ? resolvedJumpPort : 22;
        m_user = !linkedBastion && resolvedJumpUser.trimmed().isEmpty() ? targetUser : resolvedJumpUser.trimmed();
        m_keyPath = !linkedBastion && resolvedJumpKey.trimmed().isEmpty() ? targetKey : resolvedJumpKey.trimmed();
        if (!openSocket()) {
            emit retryableConnectionFailure();
            return;
        }
        emit diagnosticMessage(QStringLiteral("SSH TCP connection to bastion established"));
        m_jumpSock = m_sock;
        m_jumpSession = libssh2_session_init_ex(nullptr, nullptr, nullptr, this);
        if (m_jumpSession == nullptr) {
            emit connectionFailed("Failed to initialize SSH bastion session");
            disconnectFromHost();
            return;
        }
        m_session = m_jumpSession;
        configureSession(m_jumpSession, false);
        int jumpRc = retry([this] { return libssh2_session_handshake(m_jumpSession, m_jumpSock); });
        const QString jumpPassword = jumpCredentialId.isEmpty() ? QString() : Keyring::lookupPassword(jumpCredentialId);
        if (jumpRc != 0 || !verifyHostKey() || !authenticateSession(m_user, m_keyPath, jumpPassword, true)) {
            emit connectionFailed("SSH bastion connection failed");
            disconnectFromHost();
            if (jumpRc != 0) {
                emit retryableConnectionFailure();
            }
            return;
        }
        m_jumpChannel = retryPtr([this, &targetHost, targetPort] {
            return libssh2_channel_direct_tcpip_ex(m_jumpSession, targetHost.toUtf8().constData(), targetPort,
                                                   "127.0.0.1", 0);
        });
        if (m_jumpChannel == nullptr) {
            emit connectionFailed(
                QStringLiteral("Bastion could not open a channel to %1:%2").arg(targetHost).arg(targetPort));
            disconnectFromHost();
            return;
        }
        emit diagnosticMessage(QStringLiteral("SSH bastion handshake and authentication completed"));
        m_host = targetHost;
        m_port = targetPort;
        m_user = targetUser;
        m_keyPath = targetKey;
        m_proxyTransport = true;
        m_session = nullptr;
    } else if (!openSocket()) {
        emit retryableConnectionFailure();
        return;
    }
    emit diagnosticMessage(QStringLiteral("SSH TCP socket established"));

    m_session = libssh2_session_init_ex(nullptr, nullptr, nullptr, this);
    if (m_session == nullptr) {
        emit connectionFailed("Failed to initialize SSH session");
        disconnectFromHost();
        return;
    }

    configureSession(m_session, m_x11Forwarding);
    if (m_proxyTransport) {
        libssh2_session_callback_set2(m_session, LIBSSH2_CALLBACK_SEND,
                                      reinterpret_cast<libssh2_cb_generic*>(&SshConnection::proxySend));
        libssh2_session_callback_set2(m_session, LIBSSH2_CALLBACK_RECV,
                                      reinterpret_cast<libssh2_cb_generic*>(&SshConnection::proxyRecv));
    }

    int rc = retry([this] { return libssh2_session_handshake(m_session, m_proxyTransport ? m_jumpSock : m_sock); });
    if (rc != 0) {
        char* errmsg = nullptr;
        libssh2_session_last_error(m_session, &errmsg, nullptr, 0);
        emit connectionFailed(QString("SSH handshake failed: %1 (%2)").arg(rc).arg((errmsg != nullptr) ? errmsg : "?"));
        disconnectFromHost();
        emit retryableConnectionFailure();
        return;
    }
    emit diagnosticMessage(QStringLiteral("SSH handshake completed"));

    if (!verifyHostKey()) {
        emit connectionFailed("Host key verification failed");
        disconnectFromHost();
        return;
    }
    emit diagnosticMessage(QStringLiteral("SSH host key verified"));

    if (!authenticateSession(m_user, m_keyPath, password)) {
        disconnectFromHost();
        return;
    }
    emit diagnosticMessage(QStringLiteral("SSH user authentication completed"));

    m_sftp = retryPtr([this] { return libssh2_sftp_init(m_session); });
    if (m_sftp == nullptr) {
        emit connectionFailed("Failed to initialize SFTP session");
        disconnectFromHost();
        return;
    }
    emit diagnosticMessage(QStringLiteral("SFTP subsystem initialized"));

    openShell();

    // Event-driven I/O: instead of a 15 ms polling timer, drive the libssh2
    // session from socket notifiers on the SSH socket. The read notifier stays
    // armed (shell/SFTP/X11 data arrives asynchronously); the write notifier is
    // armed only while libssh2 actually needs to send (armNotifiers()).
    m_readNotifier = new QSocketNotifier(m_sock, QSocketNotifier::Read, this);
    m_writeNotifier = new QSocketNotifier(m_sock, QSocketNotifier::Write, this);
    connect(m_readNotifier, &QSocketNotifier::activated, this, &SshConnection::onSocketActivity);
    connect(m_writeNotifier, &QSocketNotifier::activated, this, &SshConnection::onSocketActivity);
    m_readNotifier->setEnabled(true);
    m_writeNotifier->setEnabled(false);

    m_remoteIsWindows = false;
    m_statsTimer = new QTimer(this);
    connect(m_statsTimer, &QTimer::timeout, this, &SshConnection::onStatsTimer);
    // Drive non-blocking channel operations independently of the sample interval.
    m_statsTimer->setInterval(100);
    reloadMonitoringSettings();

    if (m_keepAliveSeconds > 0) {
        libssh2_keepalive_config(m_session, 1, m_keepAliveSeconds);
        m_keepAliveTimer = new QTimer(this);
        connect(m_keepAliveTimer, &QTimer::timeout, this, &SshConnection::onKeepAlive);
        m_keepAliveTimer->start(m_keepAliveSeconds * 1000);
    }

    m_connected = true;
    m_transportTimer = new QTimer(this);
    connect(m_transportTimer, &QTimer::timeout, this, &SshConnection::checkTransport);
    m_transportTimer->start(1000);
    m_directoryTimer = new QTimer(this);
    m_directoryTimer->setInterval(1000);
    connect(m_directoryTimer, &QTimer::timeout, this, &SshConnection::pollRemoteDirectory);
    m_directoryTimer->start();

    // Start active tunnels
    for (int tunnelIndex = 0; tunnelIndex < m_tunnelConfigs.size(); ++tunnelIndex) {
        const TunnelConfig& config = m_tunnelConfigs.at(tunnelIndex);
        SshTunnel* tunnel = new SshTunnel(m_session, config, this);
        connect(tunnel, &SshTunnel::activityRequested, this, &SshConnection::onSocketActivity);
        const QString type =
            config.type == TunnelConfig::Type::Local
                ? QStringLiteral("local")
                : (config.type == TunnelConfig::Type::Remote ? QStringLiteral("remote") : QStringLiteral("SOCKS5"));
        const int port = config.type == TunnelConfig::Type::Remote ? config.remotePort : config.localPort;
        connect(tunnel, &SshTunnel::connectionCountChanged, this, [this, type, port](int count) {
            emit tunnelStatus(
                QStringLiteral("%1 tunnel on port %2: %3 active connection(s)").arg(type).arg(port).arg(count), true);
        });
        if (tunnel->start()) {
            m_tunnels.append(tunnel);
            emit tunnelStatus(QStringLiteral("Tunnel %1 listening on port %2").arg(type).arg(port), true);
            emit tunnelStateChanged(tunnelIndex, true);
        } else {
            emit tunnelStatus(
                QStringLiteral("Failed to start %1 tunnel on port %2 (the port may be busy)").arg(type).arg(port),
                false);
            delete tunnel;

            const auto retry = QSharedPointer<std::function<void(int)>>::create();
            const QWeakPointer<std::function<void(int)>> weakRetry = retry;
            *retry = [this, config, type, port, tunnelIndex, weakRetry](int attempt) {
                if (!m_connected) {
                    return;
                }
                auto* retryTunnel = new SshTunnel(m_session, config, this);
                connect(retryTunnel, &SshTunnel::activityRequested, this, &SshConnection::onSocketActivity);
                connect(retryTunnel, &SshTunnel::connectionCountChanged, this, [this, type, port](int count) {
                    emit tunnelStatus(
                        QStringLiteral("%1 tunnel on port %2: %3 active connection(s)").arg(type).arg(port).arg(count),
                        true);
                });
                if (retryTunnel->start()) {
                    m_tunnels.append(retryTunnel);
                    emit tunnelStatus(QStringLiteral("Tunnel %1 listening on port %2 after retry %3")
                                          .arg(type)
                                          .arg(port)
                                          .arg(attempt),
                                      true);
                    emit tunnelStateChanged(tunnelIndex, true);
                    return;
                }
                retryTunnel->deleteLater();
                emit tunnelStatus(
                    QStringLiteral("Tunnel %1 retry %2 failed on port %3").arg(type).arg(attempt).arg(port), false);
                emit tunnelStateChanged(tunnelIndex, false);
                if (attempt < 3) {
                    if (const auto keepRetry = weakRetry.toStrongRef()) {
                        QTimer::singleShot(3000, this, [keepRetry, attempt] { (*keepRetry)(attempt + 1); });
                    }
                }
            };
            QTimer::singleShot(3000, this, [retry] { (*retry)(1); });
        }
    }

    emit connectionSuccess();
    for (int i = 0; i < m_tunnelConfigs.size(); ++i) {
        bool running = false;
        for (SshTunnel* tunnel : m_tunnels) {
            if ((tunnel != nullptr) && sameTunnel(tunnel->config(), m_tunnelConfigs.at(i))) {
                running = true;
                break;
            }
        }
        emit tunnelStateChanged(i, running);
    }
    emit diagnosticMessage(QStringLiteral("SSH connection established in %1 ms").arg(m_connectionTimer.elapsed()));
}

void SshConnection::openShell() {
    m_channel = retryPtr([this] { return libssh2_channel_open_session(m_session); });
    if (m_channel == nullptr) {
        emit connectionFailed("Failed to open shell channel");
        return;
    }

    static const char ptyModes[] = {
        3, 0, 0, 0, 0x7f, // TTY_OP_ERASE = 0x7F (Backspace)
        0,                // TTY_OP_END
    };
    const QByteArray terminalType = m_terminalType.toUtf8();
    int rc = retry([this, &terminalType] {
        return libssh2_channel_request_pty_ex(m_channel, terminalType.constData(), terminalType.size(), ptyModes,
                                              sizeof(ptyModes), m_ptyCols, m_ptyRows, 0, 0);
    });
    if (rc != 0) {
        emit connectionFailed("Failed to request PTY");
        return;
    }

    // Environment requests are optional: servers may restrict AcceptEnv.
    // Rejection must not prevent opening the interactive shell.
    retry([this] { return libssh2_channel_setenv(m_channel, "COLORTERM", "truecolor"); });
    retry([this] { return libssh2_channel_setenv(m_channel, "TERM_PROGRAM", "banchoxterm"); });
    retry([this] { return libssh2_channel_setenv(m_channel, "TERM_PROGRAM_VERSION", BANCHO_VERSION); });

    if (!m_language.isEmpty()) {
        const QByteArray language = m_language.toUtf8();
        rc = retry([this, &language] {
            return libssh2_channel_setenv_ex(m_channel, "LANG", 4, language.constData(), language.size());
        });
        if (rc != 0) {
            emit shellDataReceived("\r\n[Warning: remote LANG could not be set]\r\n");
        }
    }

    if (m_x11Forwarding) {
        // Empty auth protocol/cookie means "no access control" (the local X
        // server, e.g. VcXsrv/X410 on Windows, must accept local connections).
        const char* proto = m_x11Cookie.isEmpty() ? "" : "MIT-MAGIC-COOKIE-1";
        int xrc = retry([this, proto] {
            return libssh2_channel_x11_req_ex(m_channel, 0, proto, m_x11Cookie.toLatin1().constData(), m_x11Screen);
        });
        if (xrc != 0) {
            m_x11Forwarding = false;
        }
    }

    rc = retry([this] { return libssh2_channel_shell(m_channel); });
    if (rc != 0) {
        emit connectionFailed("Failed to start shell");
        return;
    }
}

QByteArray SshConnection::readRemoteProcFile(const QByteArray& path) {
    auto* handle = retryPtr([&] { return libssh2_sftp_open(m_sftp, path.constData(), LIBSSH2_FXF_READ, 0); });
    if (handle == nullptr) {
        return {};
    }
    QByteArray result;
    char buffer[4096];
    while (result.size() < 16384) {
        const int count = retry([&] { return static_cast<int>(libssh2_sftp_read(handle, buffer, sizeof(buffer))); });
        if (count <= 0) {
            break;
        }
        result.append(buffer, count);
    }
    retry([&] { return libssh2_sftp_close_handle(handle); });
    return result;
}

QByteArray SshConnection::readRemoteLink(const QByteArray& path) {
    char buffer[4096];
    const int count = retry([&] { return libssh2_sftp_readlink(m_sftp, path.constData(), buffer, sizeof(buffer)); });
    return count > 0 ? QByteArray(buffer, count) : QByteArray();
}

void SshConnection::pollRemoteDirectory() {
    if (!m_connected || (m_sftp == nullptr) || !QSettings().value("terminal/shellIntegration", true).toBool()) {
        return;
    }
    // SFTP reads can buffer data for the shell/stats channels internally.
    // Drain it even if no new socket notification follows this request.
    const auto drain = qScopeGuard([this] { onSocketActivity(); });

    if (m_remoteShellPid.isEmpty()) {
        // The SFTP subsystem and interactive shell are children of the same
        // SSH session. Identify its one PTY process without relying on a shell
        // name, prompt hooks, or commands injected into the user's terminal.
        auto parentPid = [](const QByteArray& stat) {
            const int end = stat.lastIndexOf(')');
            const auto fields = stat.mid(end + 2).simplified().split(' ');
            return end >= 0 && fields.size() > 1 ? fields[1] : QByteArray();
        };
        QByteArray parent = parentPid(readRemoteProcFile("/proc/self/stat"));
        for (int depth = 0; depth < 3 && !parent.isEmpty() && parent != "1"; ++depth) {
            const auto children =
                readRemoteProcFile("/proc/" + parent + "/task/" + parent + "/children").simplified().split(' ');
            QList<QByteArray> candidates;
            for (const auto& child : children) {
                bool valid = false;
                child.toLongLong(&valid);
                if (!valid) {
                    continue;
                }
                const auto tty = readRemoteLink("/proc/" + child + "/fd/0");
                if (tty.startsWith("/dev/pts/") || tty.startsWith("/dev/tty")) {
                    candidates.append(child);
                }
            }
            if (candidates.size() == 1) {
                m_remoteShellPid = candidates.first();
                break;
            }
            if (candidates.size() > 1) {
                break; // Ambiguous: never follow a different session's shell.
            }
            parent = parentPid(readRemoteProcFile("/proc/" + parent + "/stat"));
        }
        if (m_remoteShellPid.isEmpty()) {
            if (++m_directoryDiscoveryAttempts >= 5) {
                m_directoryTimer->stop(); // Non-Linux/restricted servers still use OSC 7.
                emit diagnosticMessage(QStringLiteral("Automatic directory tracking unavailable: remote /proc "
                                                      "is inaccessible or the PTY process is ambiguous; "
                                                      "OSC 7 directory announcements are still supported."));
            }
            return;
        }
    }
    const auto path = readRemoteLink("/proc/" + m_remoteShellPid + "/cwd");
    if (!path.startsWith('/')) {
        return;
    }
    const QString directory = QString::fromUtf8(path);
    if (!m_directoryChangeInFlight.isEmpty()) {
        if (directory == m_directoryChangeInFlight) {
            m_directoryChangeInFlight.clear();
        } else if (m_directoryChangeTimer.elapsed() > 5000) {
            m_directoryChangeInFlight.clear();
            m_lastRemoteDirectory.clear();
            emit diagnosticMessage(QStringLiteral("The shell did not accept the requested directory change."));
        } else {
            return;
        }
    }
    if (!m_requestedRemoteDirectory.isEmpty()) {
        if (directory == m_requestedRemoteDirectory) {
            m_requestedRemoteDirectory.clear();
        } else {
            const auto stat = readRemoteProcFile("/proc/" + m_remoteShellPid + "/stat");
            const int end = stat.lastIndexOf(')');
            const auto fields = stat.mid(end + 2).simplified().split(' ');
            // Never type a cd into an editor, pager or other foreground job.
            // Wait until the interactive shell owns the foreground process group.
            if (end < 0 || fields.size() < 6 || fields[2] != fields[5]) {
                return;
            }
            QString quoted = m_requestedRemoteDirectory;
            quoted.replace('\'', QStringLiteral("'\\''"));
            // Move to the end and clear the editable line. Ctrl+U also clears
            // canonical PTY input for shells without a line-editing library.
            sendToShell((QStringLiteral("\x05\x15") + "cd -- '" + quoted + "'\r").toUtf8());
            m_directoryChangeInFlight = m_requestedRemoteDirectory;
            m_requestedRemoteDirectory.clear();
            m_directoryChangeTimer.start();
            return;
        }
    }
    if (path.startsWith('/') && QString::fromUtf8(path) != m_lastRemoteDirectory) {
        m_lastRemoteDirectory = QString::fromUtf8(path);
        emit remoteDirectoryChanged(m_lastRemoteDirectory);
    }
}

void SshConnection::readShell() {
    if ((m_channel == nullptr) || !m_connected) {
        return;
    }

    // libssh2_channel_read() drives the transport read itself, pulling pending
    // packets off the OS socket into the session queue, so it is safe to call
    // from a socket notifier. (A libssh2_poll() gate would miss data still
    // sitting in the kernel socket buffer, since poll only inspects the
    // already-queued packets.)
    //
    // All chunks read in this pass are accumulated into one buffer and emitted
    // as a single queued signal. shellDataReceived crosses a thread boundary, so
    // emitting one signal per 8 KiB chunk would swamp the UI thread's event
    // queue with signal deliveries and buffer copies under heavy output.
    char buf[8192];
    ssize_t n;
    QByteArray data;
    while ((n = libssh2_channel_read(m_channel, buf, sizeof(buf))) > 0) {
        m_activityProgress = true;
        data.append(buf, static_cast<int>(n));
    }
    if (!data.isEmpty()) {
        emit shellDataReceived(data);
    }
    if (n < 0 && n != LIBSSH2_ERROR_EAGAIN) {
        handleShellClosed();
        return;
    }

    if (libssh2_channel_eof(m_channel) != 0) {
        // Drain any remaining buffered data before reporting closure.
        data.clear();
        while ((n = libssh2_channel_read(m_channel, buf, sizeof(buf))) > 0) {
            m_activityProgress = true;
            data.append(buf, static_cast<int>(n));
        }
        if (!data.isEmpty()) {
            emit shellDataReceived(data);
        }
        handleShellClosed();
    }
}

void SshConnection::handleShellClosed() {
    if (!m_connected) {
        return;
    }
    m_connected = false;
    m_transportFailed = true;
    if (m_transportTimer != nullptr) {
        m_transportTimer->stop();
    }
    if (m_directoryTimer != nullptr) {
        m_directoryTimer->stop();
    }
    stopNotifiers();
    if (m_statsTimer != nullptr) {
        m_statsTimer->stop();
    }
    if (m_keepAliveTimer != nullptr) {
        m_keepAliveTimer->stop();
    }
    emit shellClosed();
}

void SshConnection::onSocketActivity() {
    if (!m_connected) {
        return;
    }
    m_activityProgress = false;
    readShell();
    if (!m_connected) {
        return;
    }
    pollX11Bridges();
    pollStats();

    for (SshTunnel* t : m_tunnels) {
        t->poll();
    }
    armNotifiers();

    // libssh2 can buffer data internally and return LIBSSH2_ERROR_EAGAIN even
    // though there is nothing pending on the OS socket (block_directions == 0).
    // In that case no socket notifier will ever fire, so the non-blocking state
    // machines (stats, tunnels) would stall forever. Kick them again on the next
    // event-loop turn so buffered data is processed.
    //
    // Guarded by m_activityProgress: only re-arm the kick while the state
    // machines actually consumed data in this pass. Once there is no buffered
    // progress left, stop kicking and let the always-armed read notifier wake us
    // when real network data arrives, instead of spinning the event loop.
    if (m_connected && (m_session != nullptr) && libssh2_session_block_directions(m_session) == 0 &&
        m_statsState != StatsState::Idle && m_activityProgress && !m_socketKickPending) {
        m_socketKickPending = true;
        QTimer::singleShot(0, this, [this] {
            m_socketKickPending = false;
            onSocketActivity();
        });
    }
}

void SshConnection::armNotifiers() {
    if ((m_readNotifier == nullptr) || (m_writeNotifier == nullptr)) {
        return;
    }
    if ((m_session == nullptr) || !m_connected) {
        m_readNotifier->setEnabled(false);
        m_writeNotifier->setEnabled(false);
        return;
    }
    // Inbound data can arrive at any time, so the read notifier stays armed.
    m_readNotifier->setEnabled(true);
    // Arm the write notifier only while libssh2 needs to send; while the socket
    // is writable a level-triggered write notifier would fire continuously.
    m_writeNotifier->setEnabled((libssh2_session_block_directions(m_session) & LIBSSH2_SESSION_BLOCK_OUTBOUND) != 0);
}

void SshConnection::stopNotifiers() {
    if (m_readNotifier != nullptr) {
        m_readNotifier->setEnabled(false);
        delete m_readNotifier;
        m_readNotifier = nullptr;
    }
    if (m_writeNotifier != nullptr) {
        m_writeNotifier->setEnabled(false);
        delete m_writeNotifier;
        m_writeNotifier = nullptr;
    }
}

void SshConnection::setKeepAliveSeconds(int seconds) {
    m_keepAliveSeconds = qMax(0, seconds);
}

void SshConnection::setCipherAlgorithms(const QString& ciphers) {
    m_cryptCipher = ciphers.trimmed();
}

void SshConnection::setKexAlgorithm(const QString& kex) {
    m_kexAlgo = kex.trimmed();
}

void SshConnection::setMacAlgorithm(const QString& mac) {
    m_macAlgo = mac.trimmed();
}

void SshConnection::setTerminalType(const QString& terminalType) {
    if (!terminalType.trimmed().isEmpty()) {
        m_terminalType = terminalType.trimmed();
    }
}

void SshConnection::setLanguage(const QString& language) {
    m_language = language.trimmed();
}

void SshConnection::setInitialSize(int rows, int cols) {
    if (rows > 0) {
        m_ptyRows = rows;
    }
    if (cols > 0) {
        m_ptyCols = cols;
    }
}

void SshConnection::onKeepAlive() {
    if (!m_connected || (m_session == nullptr)) {
        return;
    }
    // Non-blocking: sends a keepalive only when it is due. Re-arm the notifiers
    // in case libssh2 now wants to write (the write notifier is otherwise only
    // armed from onSocketActivity()).
    const int rc = libssh2_keepalive_send(m_session, nullptr);
    if (rc < 0 && rc != LIBSSH2_ERROR_EAGAIN) {
        handleShellClosed();
        return;
    }
    armNotifiers();
}

void SshConnection::sendBreak() {
    if (m_channel == nullptr) {
        return;
    }
    const int result = retry([this] { return bancho_ssh_channel_break(m_channel, 500); });
    if (result != 0) {
        emit tunnelStatus(tr("Could not send SSH Break (%1).").arg(result), false);
    }
}

void SshConnection::sendToShell(const QByteArray& data) {
    if (!m_connected || (m_channel == nullptr) || data.isEmpty()) {
        return;
    }

    const char* ptr = data.constData();
    ssize_t remaining = data.size();
    while (remaining > 0) {
        ssize_t written = libssh2_channel_write(m_channel, ptr, remaining);
        if (written == LIBSSH2_ERROR_EAGAIN) {
            if (!waitSocket(5000)) {
                break;
            }
            continue;
        }
        if (written <= 0) {
            break;
        }
        ptr += written;
        remaining -= written;
    }
}

void SshConnection::resizePty(int rows, int cols) {
    if (rows <= 0 || cols <= 0) {
        return;
    }
    m_ptyRows = rows;
    m_ptyCols = cols;
    if (m_channel != nullptr) {
        libssh2_channel_request_pty_size(m_channel, cols, rows);
    }
}

void SshConnection::cancelTransfer() {
    m_transferCancelRequested.store(true, std::memory_order_relaxed);
    m_transferPaused.store(false, std::memory_order_relaxed);
}

void SshConnection::pauseTransfer() {
    if (!m_transferCancelRequested.load(std::memory_order_relaxed)) {
        m_transferPaused.store(true, std::memory_order_relaxed);
    }
}

void SshConnection::resumeTransfer() {
    m_transferPaused.store(false, std::memory_order_relaxed);
}

void SshConnection::waitIfTransferPaused() const {
    while (m_transferPaused.load(std::memory_order_relaxed) &&
           !m_transferCancelRequested.load(std::memory_order_relaxed)) {
        QThread::msleep(50);
    }
}

void SshConnection::listDirectory(const QString& path) {
    listDirectoryImpl(path);
}

void SshConnection::navigateDirectory(const QString& path) {
    const QString directory = listDirectoryImpl(path);
    if (directory.isEmpty() || !QSettings().value("terminal/shellIntegration", true).toBool()) {
        return;
    }
    for (const QChar character : directory) {
        if (character.unicode() < 32 || character.unicode() == 127) {
            emit diagnosticMessage(
                QStringLiteral("Cannot send a directory containing control characters to the shell."));
            return;
        }
    }
    m_requestedRemoteDirectory = directory;
    pollRemoteDirectory();
}

QString SshConnection::listDirectoryImpl(const QString& path) {
    if (!m_connected || (m_sftp == nullptr)) {
        emit operationFinished(false, "SFTP session not active");
        return {};
    }

    // Resolve relative paths (especially the initial ".") so the SFTP
    // browser can display the complete remote path instead of a placeholder.
    const QString requestedPath = path.isEmpty() ? QStringLiteral(".") : path;
    char resolvedPath[4096] = {};
    const int canonicalPathLength = retry([this, &requestedPath, &resolvedPath] {
        return libssh2_sftp_realpath(m_sftp, requestedPath.toUtf8().constData(), resolvedPath,
                                     static_cast<unsigned int>(sizeof(resolvedPath)));
    });
    const QString listingPath =
        canonicalPathLength > 0 ? QString::fromUtf8(resolvedPath, canonicalPathLength) : requestedPath;

    LIBSSH2_SFTP_HANDLE* handle =
        retryPtr([this, &listingPath] { return libssh2_sftp_opendir(m_sftp, listingPath.toUtf8().constData()); });
    if (handle == nullptr) {
        emit operationFinished(false, "Failed to open remote directory: " + listingPath);
        return {};
    }

    QList<SftpFile> files;
    char filename[512];
    LIBSSH2_SFTP_ATTRIBUTES attrs;

    while (true) {
        int rc = retry([this, &handle, &filename, &attrs] {
            return libssh2_sftp_readdir(handle, filename, sizeof(filename), &attrs);
        });
        if (rc <= 0) {
            break;
        }

        QString name = QString::fromUtf8(filename);
        if (name == "." || name == "..") {
            continue;
        }

        SftpFile file;
        file.name = name;
        file.isDirectory =
            ((attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) != 0u) ? LIBSSH2_SFTP_S_ISDIR(attrs.permissions) : false;
        file.size = ((attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) != 0u) ? attrs.filesize : 0;
        file.mtime = ((attrs.flags & LIBSSH2_SFTP_ATTR_ACMODTIME) != 0u) ? QDateTime::fromSecsSinceEpoch(attrs.mtime)
                                                                         : QDateTime();

        files.append(file);
    }

    libssh2_sftp_closedir(handle);
    emit directoryListed(listingPath, files);
    return listingPath;
}

void SshConnection::downloadFile(const QString& remotePath, const QString& localPath) {
    if (transferConflict && (QFileInfo::exists(localPath) || QFileInfo(localPath).isSymLink())) {
        const int choice = transferConflict->resolve(localPath);
        if (choice != TransferConflict::Overwrite) {
            emit operationFinished(choice == TransferConflict::Skip,
                                   choice == TransferConflict::Skip ? QStringLiteral("File skipped")
                                                                    : QStringLiteral("Transfer cancelled by user"));
            return;
        }
    }

    if (!m_connected || (m_sftp == nullptr)) {
        emit operationFinished(false, "SFTP session not active");
        return;
    }
    m_transferCancelRequested.store(false, std::memory_order_relaxed);
    m_transferPaused.store(false, std::memory_order_relaxed);

    LIBSSH2_SFTP_HANDLE* handle = retryPtr([this, &remotePath] {
        return libssh2_sftp_open(m_sftp, remotePath.toUtf8().constData(), LIBSSH2_FXF_READ, 0);
    });
    if (handle == nullptr) {
        emit operationFinished(false, "Failed to open remote file: " + remotePath);
        return;
    }

    qint64 totalBytes = -1;
    LIBSSH2_SFTP_ATTRIBUTES attrs;
    memset(&attrs, 0, sizeof(attrs));
    if (libssh2_sftp_fstat(handle, &attrs) == 0 && ((attrs.flags & LIBSSH2_SFTP_ATTR_SIZE) != 0u)) {
        totalBytes = static_cast<qint64>(attrs.filesize);
    }

    QFile localFile(localPath);
    if (!localFile.open(QIODevice::WriteOnly)) {
        libssh2_sftp_close(handle);
        emit operationFinished(false, "Failed to open local file: " + localPath);
        return;
    }

    const QString displayName = QFileInfo(remotePath).fileName();
    char buffer[131072];
    qint64 doneBytes = 0;
    while (true) {
        waitIfTransferPaused();
        if (transferCancelled()) {
            localFile.close();
            libssh2_sftp_close(handle);
            emit operationFinished(false, "Transfer cancelled by user");
            return;
        }
        int bytesRead = retry([this, &handle, &buffer] { return libssh2_sftp_read(handle, buffer, sizeof(buffer)); });
        if (bytesRead < 0) {
            localFile.close();
            libssh2_sftp_close(handle);
            emit operationFinished(false, "Error reading remote file: " + remotePath);
            return;
        }
        if (bytesRead == 0) {
            break;
        }
        if (localFile.write(buffer, bytesRead) != bytesRead) {
            localFile.close();
            libssh2_sftp_close(handle);
            emit operationFinished(false, "Error writing local file: " + localPath);
            return;
        }
        doneBytes += bytesRead;
        emit transferProgress(displayName, doneBytes, totalBytes);
    }

    const bool saved = localFile.flush();
    localFile.close();
    libssh2_sftp_close(handle);
    if (!saved) {
        emit operationFinished(false, "Error writing local file: " + localPath);
        return;
    }
    if (totalBytes >= 0 && doneBytes != totalBytes) {
        emit operationFinished(false, "Downloaded file size does not match remote file: " + remotePath);
        return;
    }
    emit transferProgress(displayName, totalBytes, totalBytes);
    emit fileTransferred(localPath);
    emit operationFinished(true, "Download finished successfully: " + QFileInfo(remotePath).fileName());
}

int SshConnection::remoteOverwriteDecision(const QString& path) {
    if (!transferConflict || (m_sftp == nullptr)) {
        return TransferConflict::Overwrite;
    }
    LIBSSH2_SFTP_ATTRIBUTES attrs{};
    const int rc = retry([&] { return libssh2_sftp_lstat(m_sftp, path.toUtf8().constData(), &attrs); });
    if (rc != 0) {
        // Only a definite absence permits creation without confirmation.
        return libssh2_sftp_last_error(m_sftp) == LIBSSH2_FX_NO_SUCH_FILE ? TransferConflict::Overwrite
                                                                          : TransferConflict::Cancel;
    }
    return transferConflict->resolve(path);
}

void SshConnection::uploadFile(const QString& localPath, const QString& remotePath) {
    if (!m_connected || (m_sftp == nullptr)) {
        emit operationFinished(false, "SFTP session not active");
        return;
    }
    m_transferCancelRequested.store(false, std::memory_order_relaxed);
    m_transferPaused.store(false, std::memory_order_relaxed);

    const int choice = remoteOverwriteDecision(remotePath);
    if (choice != TransferConflict::Overwrite) {
        emit operationFinished(choice == TransferConflict::Skip, choice == TransferConflict::Skip
                                                                     ? QStringLiteral("File skipped")
                                                                     : QStringLiteral("Transfer cancelled by user"));
        return;
    }
    QFile localFile(localPath);
    if (!localFile.open(QIODevice::ReadOnly)) {
        emit operationFinished(false, "Failed to open local file: " + localPath);
        return;
    }

    LIBSSH2_SFTP_HANDLE* handle = retryPtr([this, &remotePath] {
        return libssh2_sftp_open(
            m_sftp, remotePath.toUtf8().constData(), LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_TRUNC,
            LIBSSH2_SFTP_S_IRUSR | LIBSSH2_SFTP_S_IWUSR | LIBSSH2_SFTP_S_IRGRP | LIBSSH2_SFTP_S_IROTH);
    });
    if (handle == nullptr) {
        localFile.close();
        emit operationFinished(false, "Failed to create remote file: " + remotePath);
        return;
    }

    char buffer[131072];
    qint64 doneBytes = 0;
    const qint64 totalBytes = localFile.size();
    const QString displayName = QFileInfo(localPath).fileName();
    while (true) {
        waitIfTransferPaused();
        if (transferCancelled()) {
            localFile.close();
            libssh2_sftp_close(handle);
            emit operationFinished(false, "Transfer cancelled by user");
            return;
        }
        qint64 bytesRead = localFile.read(buffer, sizeof(buffer));
        if (bytesRead <= 0) {
            break;
        }

        char* ptr = buffer;
        qint64 bytesToWrite = bytesRead;
        while (bytesToWrite > 0) {
            waitIfTransferPaused();
            if (transferCancelled()) {
                localFile.close();
                libssh2_sftp_close(handle);
                emit operationFinished(false, "Transfer cancelled by user");
                return;
            }
            int bytesWritten =
                retry([this, &handle, &ptr, &bytesToWrite] { return libssh2_sftp_write(handle, ptr, bytesToWrite); });
            if (bytesWritten < 0) {
                localFile.close();
                libssh2_sftp_close(handle);
                emit operationFinished(false, "Error writing remote file: " + remotePath);
                return;
            }
            bytesToWrite -= bytesWritten;
            ptr += bytesWritten;
            doneBytes += bytesWritten;
        }
        emit transferProgress(displayName, doneBytes, totalBytes);
    }

    localFile.close();
    QString error;
    if (!finishUploadedFile(handle, doneBytes, remotePath, error)) {
        emit operationFinished(false, error);
        return;
    }
    emit transferProgress(displayName, totalBytes, totalBytes);
    emit fileTransferred(localPath);
    emit operationFinished(true, "Upload finished successfully: " + QFileInfo(localPath).fileName());
}

void SshConnection::deleteFile(const QString& remotePath, bool isDir) {
    if (!m_connected || (m_sftp == nullptr)) {
        emit operationFinished(false, "SFTP session not active");
        return;
    }

    const QString cleanPath = QDir::cleanPath(remotePath);
    if (remotePath.isEmpty() || cleanPath == "/" || cleanPath == "." || cleanPath == ".." ||
        remotePath.contains(QChar::Null)) {
        emit operationFinished(false, tr("Invalid remote path for deletion."));
        return;
    }

    struct Entry {
        QByteArray path;
        bool directory;
        bool visited = false;
    };
    QList<Entry> pending{{remotePath.toUtf8(), isDir}};
    while (!pending.isEmpty()) {
        const Entry entry = pending.takeLast();
        const auto fail = [this, &entry](int code) {
            emit operationFinished(
                false, tr("Could not delete %1 (SFTP error %2).").arg(QString::fromUtf8(entry.path)).arg(code));
        };
        if (!entry.directory) {
            const int rc = retry([&] { return libssh2_sftp_unlink(m_sftp, entry.path.constData()); });
            if (rc != 0) {
                fail(rc);
                return;
            }
            continue;
        }
        if (entry.visited) {
            const int rc = retry([&] { return libssh2_sftp_rmdir(m_sftp, entry.path.constData()); });
            if (rc != 0) {
                fail(rc);
                return;
            }
            continue;
        }

        LIBSSH2_SFTP_ATTRIBUTES attrs{};
        const int stat = retry([&] { return libssh2_sftp_lstat(m_sftp, entry.path.constData(), &attrs); });
        if (stat != 0 || ((attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) == 0u)) {
            fail(stat);
            return;
        }
        if (!LIBSSH2_SFTP_S_ISDIR(attrs.permissions)) {
            // A symlink may have replaced the directory since it was listed.
            pending.append({entry.path, false});
            continue;
        }
        auto* handle = retryPtr([&] { return libssh2_sftp_opendir(m_sftp, entry.path.constData()); });
        if (handle == nullptr) {
            fail(static_cast<int>(libssh2_sftp_last_error(m_sftp)));
            return;
        }

        pending.append({entry.path, true, true});
        char name[4096];
        int rc;
        while ((rc = retry([&] {
                    attrs = {};
                    return libssh2_sftp_readdir(handle, name, sizeof(name), &attrs);
                })) > 0) {
            const QByteArray child(name, rc);
            if (child == "." || child == "..") {
                continue;
            }
            if (child.contains('/') || child.contains('\0') || ((attrs.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS) == 0u)) {
                rc = LIBSSH2_ERROR_SFTP_PROTOCOL;
                break;
            }
            pending.append(
                {entry.path + (entry.path.endsWith('/') ? "" : "/") + child, LIBSSH2_SFTP_S_ISDIR(attrs.permissions)});
        }
        const int closeResult = retry([&] { return libssh2_sftp_closedir(handle); });
        if (rc < 0 || closeResult != 0) {
            fail(rc < 0 ? rc : closeResult);
            return;
        }
    }
    emit operationFinished(true, "Deleted item successfully");
}

void SshConnection::createDirectory(const QString& path) {
    if (!m_connected || (m_sftp == nullptr)) {
        emit operationFinished(false, "SFTP session not active");
        return;
    }
    int rc = retry([this, &path] { return libssh2_sftp_mkdir(m_sftp, path.toUtf8().constData(), 0755); });
    if (rc == 0) {
        emit operationFinished(true, "Folder created successfully");
    } else {
        emit operationFinished(false, QString("Failed to create folder (Error code %1)").arg(rc));
    }
}

void SshConnection::renamePath(const QString& oldPath, const QString& newPath) {
    if (!m_connected || (m_sftp == nullptr)) {
        emit operationFinished(false, "SFTP session not active");
        return;
    }
    int rc = retry([this, &oldPath, &newPath] {
        return libssh2_sftp_rename(m_sftp, oldPath.toUtf8().constData(), newPath.toUtf8().constData());
    });
    if (rc == 0) {
        emit operationFinished(true, "Renamed successfully");
    } else {
        emit operationFinished(false, QString("Rename failed (Error code %1)").arg(rc));
    }
}

void SshConnection::chmodPath(const QString& path, int mode) {
    if (!m_connected || (m_sftp == nullptr)) {
        emit operationFinished(false, "SFTP session not active");
        return;
    }
    LIBSSH2_SFTP_ATTRIBUTES attrs;
    memset(&attrs, 0, sizeof(attrs));
    attrs.flags = LIBSSH2_SFTP_ATTR_PERMISSIONS;
    attrs.permissions = static_cast<unsigned long>(mode);
    int rc = retry([this, &path, &attrs] { return libssh2_sftp_setstat(m_sftp, path.toUtf8().constData(), &attrs); });
    if (rc == 0) {
        emit operationFinished(true, "Permissions updated successfully");
    } else {
        emit operationFinished(false, QString("chmod failed (Error code %1)").arg(rc));
    }
}

bool SshConnection::finishUploadedFile(LIBSSH2_SFTP_HANDLE* handle, qint64 expectedSize, const QString& remotePath,
                                       QString& error) {
    LIBSSH2_SFTP_ATTRIBUTES remoteAttrs;
    memset(&remoteAttrs, 0, sizeof(remoteAttrs));
    const int statResult = retry([handle, &remoteAttrs] { return libssh2_sftp_fstat(handle, &remoteAttrs); });
    const unsigned long statSftpError = statResult == 0 ? 0 : libssh2_sftp_last_error(m_sftp);
    const int closeResult = retry([handle] { return libssh2_sftp_close(handle); });

    if (statResult != 0) {
        error = tr("Failed to verify remote file %1 (libssh2 error %2, SFTP error %3)")
                    .arg(remotePath)
                    .arg(statResult)
                    .arg(statSftpError);
        return false;
    }
    constexpr auto sizeFlag = static_cast<unsigned long>(LIBSSH2_SFTP_ATTR_SIZE);
    if ((remoteAttrs.flags & sizeFlag) == 0U) {
        error = tr("The server did not return the size of uploaded file: %1").arg(remotePath);
        return false;
    }
    if (static_cast<qint64>(remoteAttrs.filesize) != expectedSize) {
        error = tr("Uploaded file size does not match local file: %1").arg(remotePath);
        return false;
    }
    if (closeResult != 0) {
        error = tr("Failed to close remote file %1 (libssh2 error %2, SFTP error %3)")
                    .arg(remotePath)
                    .arg(closeResult)
                    .arg(libssh2_sftp_last_error(m_sftp));
        return false;
    }
    return true;
}

bool SshConnection::ensureRemoteDirectory(const QString& remotePath, QString& error) {
    const int mkdirResult =
        retry([this, &remotePath] { return libssh2_sftp_mkdir(m_sftp, remotePath.toUtf8().constData(), 0755); });
    if (mkdirResult == 0) {
        return true;
    }

    LIBSSH2_SFTP_ATTRIBUTES attrs;
    memset(&attrs, 0, sizeof(attrs));
    const int statResult = retry(
        [this, &remotePath, &attrs] { return libssh2_sftp_stat(m_sftp, remotePath.toUtf8().constData(), &attrs); });
    constexpr auto permissionsFlag = static_cast<unsigned long>(LIBSSH2_SFTP_ATTR_PERMISSIONS);
    constexpr auto fileTypeMask = static_cast<unsigned long>(LIBSSH2_SFTP_S_IFMT);
    constexpr auto directoryType = static_cast<unsigned long>(LIBSSH2_SFTP_S_IFDIR);
    if (statResult == 0 && (attrs.flags & permissionsFlag) != 0U &&
        (attrs.permissions & fileTypeMask) == directoryType) {
        return true;
    }

    error = tr("Failed to create remote folder %1 (libssh2 error %2, SFTP error %3)")
                .arg(remotePath)
                .arg(mkdirResult)
                .arg(libssh2_sftp_last_error(m_sftp));
    return false;
}

bool SshConnection::uploadOneFile(const QString& localPath, const QString& remotePath, QString& error) {
    const int choice = remoteOverwriteDecision(remotePath);
    if (choice == TransferConflict::Skip) {
        return true;
    }
    if (choice == TransferConflict::Cancel) {
        error = QStringLiteral("Transfer cancelled by user");
        return false;
    }

    QFile f(localPath);
    if (!f.open(QIODevice::ReadOnly)) {
        error = tr("Failed to open local file %1: %2").arg(localPath, f.errorString());
        return false;
    }

    LIBSSH2_SFTP_HANDLE* handle = retryPtr([this, &remotePath] {
        constexpr unsigned long openFlags = static_cast<unsigned long>(LIBSSH2_FXF_WRITE) |
                                            static_cast<unsigned long>(LIBSSH2_FXF_CREAT) |
                                            static_cast<unsigned long>(LIBSSH2_FXF_TRUNC);
        constexpr auto permissionBits =
            static_cast<unsigned long>(LIBSSH2_SFTP_S_IRUSR) | static_cast<unsigned long>(LIBSSH2_SFTP_S_IWUSR) |
            static_cast<unsigned long>(LIBSSH2_SFTP_S_IRGRP) | static_cast<unsigned long>(LIBSSH2_SFTP_S_IROTH);
        constexpr auto permissions = static_cast<long>(permissionBits);
        return libssh2_sftp_open(m_sftp, remotePath.toUtf8().constData(), openFlags, permissions);
    });
    if (handle == nullptr) {
        error =
            tr("Failed to create remote file %1 (SFTP error %2)").arg(remotePath).arg(libssh2_sftp_last_error(m_sftp));
        return false;
    }

    char buffer[131072];
    bool ok = true;
    qint64 doneBytes = 0;
    const qint64 totalBytes = f.size();
    const QString displayName = QFileInfo(localPath).fileName();
    while (true) {
        waitIfTransferPaused();
        if (transferCancelled()) {
            ok = false;
            break;
        }
        qint64 n = f.read(buffer, sizeof(buffer));
        if (n <= 0) {
            break;
        }
        char* p = buffer;
        qint64 remaining = n;
        while (remaining > 0) {
            waitIfTransferPaused();
            if (transferCancelled()) {
                ok = false;
                break;
            }
            int w = retry([this, &handle, &p, &remaining] { return libssh2_sftp_write(handle, p, remaining); });
            if (w < 0) {
                error = tr("Failed to write remote file %1 (libssh2 error %2, SFTP error %3)")
                            .arg(remotePath)
                            .arg(w)
                            .arg(libssh2_sftp_last_error(m_sftp));
                ok = false;
                break;
            }
            p += w;
            remaining -= w;
            doneBytes += w;
        }
        if (!ok) {
            break;
        }
        emit transferProgress(displayName, doneBytes, totalBytes);
    }

    f.close();
    if (transferCancelled()) {
        error = tr("Transfer cancelled by user");
    }
    QString finishError;
    if (!finishUploadedFile(handle, doneBytes, remotePath, finishError) && ok) {
        error = std::move(finishError);
        ok = false;
    }
    emit transferProgress(displayName, totalBytes, totalBytes);
    if (ok) {
        emit fileTransferred(localPath);
    }
    return ok;
}

bool SshConnection::uploadDirectoryContents(const QString& localDir, const QString& remoteDir, QString& error,
                                            const UploadFolderPlan* plan) {
    waitIfTransferPaused();
    if (transferCancelled()) {
        error = tr("Transfer cancelled by user");
        return false;
    }
    if (!ensureRemoteDirectory(remoteDir, error)) {
        return false;
    }

    const QDir root(localDir);
    auto uploadEntry = [&](const QString& relative, bool directory) {
        waitIfTransferPaused();
        if (transferCancelled()) {
            error = tr("Transfer cancelled by user");
            return false;
        }
        const QString remotePath = remoteDir + '/' + relative;
        return directory ? ensureRemoteDirectory(remotePath, error)
                         : uploadOneFile(root.filePath(relative), remotePath, error);
    };
    if (plan != nullptr) {
        for (const auto& entry : *plan) {
            if (!uploadEntry(entry.relativePath, entry.directory)) {
                return false;
            }
        }
    } else {
        auto entries = uploadFolderEntries(localDir, true);
        while (entries.hasNext()) {
            const QString path = entries.next();
            if (!uploadEntry(root.relativeFilePath(path), entries.fileInfo().isDir())) {
                return false;
            }
        }
    }
    return true;
}

void SshConnection::uploadDirectory(const QString& localPath, const QString& remoteBasePath) {
    uploadPreparedDirectory(localPath, remoteBasePath, {});
}

void SshConnection::uploadPreparedDirectory(const QString& localPath, const QString& remoteBasePath,
                                            const std::shared_ptr<const UploadFolderPlan>& plan) {
    m_transferCancelRequested.store(false, std::memory_order_relaxed);
    m_transferPaused.store(false, std::memory_order_relaxed);
    if (!m_connected || m_sftp == nullptr) {
        emit operationFinished(false, "SFTP session not active");
        return;
    }

    QFileInfo li(localPath);
    if (!li.isDir()) {
        emit operationFinished(false, "Not a directory: " + localPath);
        return;
    }

    QString remoteRoot = remoteBasePath;
    if (!remoteRoot.endsWith('/')) {
        remoteRoot += '/';
    }
    remoteRoot += li.fileName();

    QString error;
    if (uploadDirectoryContents(localPath, remoteRoot, error, plan.get())) {
        emit operationFinished(true, "Folder uploaded successfully");
    } else {
        emit operationFinished(false, error.startsWith(QStringLiteral("Transfer cancelled"))
                                          ? error
                                          : tr("Folder upload failed: %1").arg(error));
    }
}

void SshConnection::startStats() {
    if (!m_connected || (m_session == nullptr) || !m_statsEnabled || m_statsState != StatsState::Idle) {
        return;
    }
    m_statsState = StatsState::Opening;
    m_statsSampleTimer.start();
    m_statsBuffer.clear();
    m_statsReceivedSample = false;
    m_statsSamplePending = false;
    // No socket event necessarily fires to start the stats channel, so kick the
    // processing once; from then on the socket notifiers drive it.
    if (m_connected) {
        onSocketActivity();
    }
}

void SshConnection::onStatsTimer() {
    if (!m_connected || (m_session == nullptr)) {
        return;
    }

    if (m_statsState == StatsState::Idle) {
        if (!m_statsEnabled) {
            m_statsTimer->stop();
            return;
        }
        // Back off after remote command failures instead of opening channels
        // at the I/O timer frequency on unsupported hosts.
        if (!m_statsSampleTimer.isValid() ||
            m_statsSampleTimer.elapsed() >= qMax(3000, m_statsIntervalSeconds * 1000)) {
            startStats();
        }
    } else {
        if (m_statsEnabled && m_statsState == StatsState::Reading && !m_statsSamplePending) {
            if (m_statsSampleTimer.elapsed() < m_statsIntervalSeconds * 1000) {
                return;
            }
            m_statsState = StatsState::Writing;
        }
        onSocketActivity();
    }
}

void SshConnection::reloadMonitoringSettings() {
    QSettings settings;
    m_statsEnabled = settings.value("ssh/monitoringEnabled", true).toBool();
    m_statsIntervalSeconds = qBound(1, settings.value("ssh/monitoringIntervalSeconds", 3).toInt(), 3600);
    if (m_statsTimer == nullptr) {
        return;
    }
    if (m_statsEnabled) {
        if (m_statsState == StatsState::Idle) {
            m_statsSampleTimer.invalidate();
        }
        m_statsTimer->start();
    } else if (m_statsState != StatsState::Idle) {
        // Let the remote read loop exit on stdin EOF before releasing its channel.
        // Finish pending libssh2 open/exec calls before sending EOF.
        if (m_statsState == StatsState::Reading) {
            m_statsState = StatsState::Closing;
        }
        m_statsTimer->start();
    } else {
        m_statsTimer->stop();
    }
}

void SshConnection::pollStats() {
    switch (m_statsState) {
    case StatsState::Idle:
        return;
    case StatsState::Opening:
        m_statsChannel = libssh2_channel_open_session(m_session);
        if (m_statsChannel != nullptr) {
            m_statsState = StatsState::Execing;
        } else if (libssh2_session_last_errno(m_session) != LIBSSH2_ERROR_EAGAIN) {
            m_statsState = StatsState::Idle;
        }
        break;
    case StatsState::Execing: {
        static const char* linuxCmd =
            "read cpu u n s id iw irq soft steal rest < /proc/stat; previdle=$((id + iw)); "
            "prevtotal=$((u + n + s + id + iw + irq + soft + steal)); sleep 0.2; "
            "read cpu u2 n2 s2 id2 iw2 irq2 soft2 steal2 rest < /proc/stat; idle=$((id2 + iw2)); "
            "total=$((u2 + n2 + s2 + id2 + iw2 + irq2 + soft2 + steal2)); "
            "diffidle=$((idle - previdle)); difftotal=$((total - prevtotal)); "
            "if [ $difftotal -eq 0 ]; then echo 0; else echo \"$((100 * (difftotal - diffidle) / "
            "difftotal))\"; fi; "
            "awk '/MemTotal/{t=$2} /MemAvailable/{a=$2} END{printf \"%.0f\\n\", 100*(t-a)/t}' "
            "/proc/meminfo; "
            "df / | tail -n 1 | awk '{print $5}' | sed 's/%//'; "
            "cat /proc/uptime | awk '{print $1}'";
        static const char* winCmd =
            R"(powershell -NoProfile -Command "$cpu=(Get-CimInstance Win32_Processor).LoadPercentage; $os=Get-CimInstance Win32_OperatingSystem; $mem=[math]::round(100*($os.TotalVisibleMemorySize-$os.FreePhysicalMemory)/$os.TotalVisibleMemorySize); $d=Get-CimInstance Win32_LogicalDisk -Filter 'DeviceID=''C:'''; $disk=[math]::round(100*($d.Size-$d.FreeSpace)/$d.Size); $up=((Get-Date)-$os.LastBootUpTime).TotalSeconds; Write-Output $cpu; Write-Output $mem; Write-Output $disk; Write-Output $up")";
        if (m_statsCommand.isEmpty()) {
            if (m_remoteIsWindows) {
                QString command = QString::fromLatin1(winCmd);
                command.insert(command.indexOf('"') + 1, "while ($null -ne [Console]::ReadLine()) { ");
                command.insert(command.size() - 1, "; Write-Output '##BanchoStats##'; }");
                m_statsCommand = command.toUtf8();
            } else {
                // A single process serves requests over stdin. No new SSH exec
                // channel is opened for subsequent samples, even after interval changes.
                QString script = "test -r /proc/stat && test -r /proc/meminfo || exit 1; "
                                 "while IFS= read -r request; do ";
                script += QString::fromLatin1(linuxCmd);
                script += "; echo '##BanchoStats##'; done";
                script.replace("'", "'\"'\"'");
                m_statsCommand = ("sh -c '" + script + "'").toUtf8();
            }
        }
        int rc = libssh2_channel_exec(m_statsChannel, m_statsCommand.constData());
        if (rc == 0) {
            m_statsState = m_statsEnabled ? StatsState::Writing : StatsState::Closing;
        } else if (rc != LIBSSH2_ERROR_EAGAIN) {
            // A rejected exec never starts the stdin loop, so close explicitly.
            m_statsState = StatsState::Freeing;
        }
        break;
    }
    case StatsState::Writing: {
        // One byte is enough to request a sample; no partial-write bookkeeping.
        int rc = libssh2_channel_write(m_statsChannel, "\n", 1);
        if (rc == 1) {
            m_statsSamplePending = true;
            m_statsSampleTimer.start();
            m_statsState = m_statsEnabled ? StatsState::Reading : StatsState::Closing;
        } else if (rc < 0 && rc != LIBSSH2_ERROR_EAGAIN) {
            m_statsState = StatsState::Closing;
        }
        break;
    }
    case StatsState::Reading: {
        char buffer[256];
        for (int i = 0; i < 64; ++i) {
            int bytesRead = libssh2_channel_read(m_statsChannel, buffer, sizeof(buffer));
            if (bytesRead > 0) {
                m_activityProgress = true;
                m_statsBuffer.append(buffer, bytesRead);
                finishStats();
                if (m_statsBuffer.size() > 65536) {
                    m_statsState = StatsState::Closing;
                    break;
                }
            } else {
                if (bytesRead < 0 && bytesRead != LIBSSH2_ERROR_EAGAIN) {
                    m_statsState = StatsState::Closing;
                }
                break;
            }
        }
        // Drain errors separately; they are never parsed as numeric metrics.
        for (int i = 0; i < 64 && libssh2_channel_read_stderr(m_statsChannel, buffer, sizeof(buffer)) > 0; ++i) {
        }
        if (libssh2_channel_eof(m_statsChannel) != 0) {
            if (!m_statsReceivedSample && !m_remoteIsWindows) {
                m_remoteIsWindows = true;
                // Try the other collector immediately, even with an hourly interval.
                m_statsSampleTimer.invalidate();
            }
            m_statsState = StatsState::Closing;
        }
        break;
    }
    case StatsState::Closing: {
        if (m_statsChannel != nullptr) {
            int rc = libssh2_channel_send_eof(m_statsChannel);
            if (rc == LIBSSH2_ERROR_EAGAIN) {
                break;
            }
            char buffer[1024];
            for (int i = 0; i < 64 && libssh2_channel_read(m_statsChannel, buffer, sizeof(buffer)) > 0; ++i) {
            }
            for (int i = 0; i < 64 && libssh2_channel_read_stderr(m_statsChannel, buffer, sizeof(buffer)) > 0; ++i) {
            }
            if (libssh2_channel_eof(m_statsChannel) == 0) {
                break;
            }
        }
        m_statsState = StatsState::Freeing;
        break;
    }
    case StatsState::Freeing: {
        if ((m_statsChannel != nullptr) && libssh2_channel_free(m_statsChannel) == LIBSSH2_ERROR_EAGAIN) {
            break;
        }
        m_statsChannel = nullptr;
        m_statsCommand.clear();
        m_statsBuffer.clear();
        m_statsState = StatsState::Idle;
        if (!m_statsEnabled) {
            m_statsTimer->stop();
        }
        break;
    }
    }
}

void SshConnection::finishStats() {
    const QByteArray marker("##BanchoStats##\n");
    // Windows OpenSSH may return CRLF; normalize before looking for complete frames.
    m_statsBuffer.replace("\r\n", "\n");
    int end;
    while ((end = m_statsBuffer.indexOf(marker)) >= 0) {
        QStringList lines = QString::fromUtf8(m_statsBuffer.left(end)).trimmed().split('\n');
        m_statsBuffer.remove(0, end + marker.size());
        m_statsSamplePending = false;
        if (lines.size() != 4) {
            continue;
        }
        bool valid[4];
        double values[4];
        for (int i = 0; i < 4; ++i) {
            values[i] = lines[i].trimmed().toDouble(&valid[i]);
        }
        if (valid[0] && valid[1] && valid[2] && valid[3]) {
            m_statsReceivedSample = true;
            if (m_statsEnabled) {
                emit remoteStatsUpdated(values[0], values[1], values[2], values[3]);
            }
        }
    }
}

void SshConnection::closeStats() {
    if (m_statsChannel != nullptr) {
        libssh2_channel_close(m_statsChannel);
        libssh2_channel_free(m_statsChannel);
        m_statsChannel = nullptr;
    }
    m_statsState = StatsState::Idle;
    m_statsCommand.clear();
    m_statsBuffer.clear();
    m_statsSampleTimer.invalidate();
}

void SshConnection::setX11Forwarding(bool enabled) {
    m_x11Forwarding = enabled;
    if (!enabled) {
        return;
    }

#ifdef Q_OS_WIN
    // No DISPLAY/xauth on Windows. Assume a local X server (VcXsrv, X410, Xming)
    // listening on TCP 6000 with no access control. Probe it before enabling.
    m_x11Display = QStringLiteral("127.0.0.1:0");
    m_x11Screen = 0;
    m_x11Cookie.clear();

    int probe = static_cast<int>(::socket(AF_INET, SOCK_STREAM, 0));
    if (probe < 0) {
        m_x11Forwarding = false;
        return;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(6000);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    int rc = ::connect(probe, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
    closeSocketFd(probe);
    if (rc != 0)
        m_x11Forwarding = false;
    return;
#else
    m_x11Display = QString::fromLocal8Bit(qgetenv("DISPLAY"));
    if (m_x11Display.isEmpty()) {
        m_x11Forwarding = false;
        return;
    }

    // Parse screen number (default 0) and strip it from the display string.
    int dotIdx = m_x11Display.lastIndexOf('.');
    int colonIdx = m_x11Display.lastIndexOf(':');
    if (dotIdx > colonIdx && colonIdx >= 0) {
        bool ok = false;
        int screen = m_x11Display.mid(dotIdx + 1).toInt(&ok);
        if (ok) {
            m_x11Screen = screen;
        }
    }

    QProcess proc;
    proc.start("xauth", {"list", m_x11Display});
    if (!proc.waitForFinished(2000)) {
        m_x11Forwarding = false;
        return;
    }
    QString out = QString::fromLocal8Bit(proc.readAllStandardOutput());
    const QStringList lines = out.split('\n');
    for (const QString& line : lines) {
        if (line.contains("MIT-MAGIC-COOKIE-1")) {
            const QStringList parts = line.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
            if (parts.size() >= 3) {
                m_x11Cookie = parts.last().trimmed();
                return;
            }
        }
    }
    m_x11Forwarding = false;
#endif
}

int SshConnection::connectToXServer() {
    int colonIdx = m_x11Display.lastIndexOf(':');
    int dotIdx = m_x11Display.lastIndexOf('.');
    if (dotIdx < 0 || dotIdx < colonIdx) {
        dotIdx = m_x11Display.size();
    }

    QString hostPart = m_x11Display.left(colonIdx);
    int dispNum = m_x11Display.mid(colonIdx + 1, dotIdx - colonIdx - 1).toInt();

#ifndef Q_OS_WIN
    if (hostPart.isEmpty() || hostPart == "unix") {
        int sock = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (sock >= 0) {
            struct sockaddr_un addr;
            memset(&addr, 0, sizeof(addr));
            addr.sun_family = AF_UNIX;
            QString path = QString("/tmp/.X11-unix/X%1").arg(dispNum);
            strncpy(addr.sun_path, path.toLatin1().constData(), sizeof(addr.sun_path) - 1);
            if (::connect(sock, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
                setNonBlocking(sock);
                return sock;
            }
            ::close(sock);
        }
    }
#endif

    // TCP: host:6000+display
    int sock = ::socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        return -1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(6000 + dispNum);
    QString tcpHost = hostPart.isEmpty() ? QString("127.0.0.1") : hostPart;
    inet_pton(AF_INET, tcpHost.toLatin1().constData(), &addr.sin_addr);
    setNonBlocking(sock);
    if (::connect(sock, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
        return sock;
    }
    closeSocketFd(sock);
    return -1;
}

void SshConnection::x11OpenCallback(LIBSSH2_SESSION* session, LIBSSH2_CHANNEL* channel, const char* shost, int sport,
                                    void** abstract) {
    Q_UNUSED(session);
    SshConnection* self = static_cast<SshConnection*>(*abstract);
    if (self != nullptr) {
        self->handleX11Open(channel, shost, sport);
    }
}

void SshConnection::handleX11Open(LIBSSH2_CHANNEL* channel, const char* shost, int sport) {
    Q_UNUSED(shost);
    Q_UNUSED(sport);

    int xSock = connectToXServer();
    if (xSock < 0) {
        libssh2_channel_close(channel);
        libssh2_channel_free(channel);
        return;
    }

    auto* bridge = new X11Bridge();
    bridge->channel = channel;
    bridge->xSock = xSock;
    // Forward X server -> SSH channel direction on its own notifier; the
    // channel -> X server direction is handled from the SSH socket notifier.
    bridge->xNotifier = new QSocketNotifier(xSock, QSocketNotifier::Read, this);
    connect(bridge->xNotifier, &QSocketNotifier::activated, this, [this, bridge] {
        if (m_connected && m_x11Bridges.contains(bridge)) {
            pollX11Bridges();
        }
    });
    m_x11Bridges.append(bridge);
}

void SshConnection::pollX11Bridges() {
    for (auto it = m_x11Bridges.begin(); it != m_x11Bridges.end();) {
        X11Bridge* b = *it;

        char buf[8192];
        ssize_t n;
        while ((n = libssh2_channel_read(b->channel, buf, sizeof(buf))) > 0) {
            m_activityProgress = true;
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = sockWrite(b->xSock, buf + off, static_cast<size_t>(n - off));
                if (w <= 0) {
                    b->sockEof = true;
                    break;
                }
                off += w;
            }
        }
        if (n < 0 && n != LIBSSH2_ERROR_EAGAIN) {
            b->channelEof = true;
        }
        if (libssh2_channel_eof(b->channel) != 0) {
            b->channelEof = true;
        }

        while ((n = sockRead(b->xSock, buf, sizeof(buf))) > 0) {
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = libssh2_channel_write(b->channel, buf + off, static_cast<size_t>(n - off));
                if (w == LIBSSH2_ERROR_EAGAIN) {
                    if (!waitSocket(1000)) {
                        break;
                    }
                    continue;
                }
                if (w <= 0) {
                    break;
                }
                off += w;
            }
        }
        if (n == 0) {
            b->sockEof = true;
        }

        if (b->channelEof && b->sockEof) {
            libssh2_channel_close(b->channel);
            libssh2_channel_free(b->channel);
            if (b->xNotifier != nullptr) {
                b->xNotifier->setEnabled(false);
                delete b->xNotifier;
            }
            closeSocketFd(b->xSock);
            delete b;
            it = m_x11Bridges.erase(it);
        } else {
            ++it;
        }
    }
}

void SshConnection::disconnectFromHost() {
    delete m_transportTimer;
    m_transportTimer = nullptr;
    // Abort network I/O before channel/tunnel teardown, which can otherwise
    // wait for acknowledgements from an unreachable peer.
    const int socket = m_jumpSock >= 0 ? m_jumpSock : m_sock;
    if (socket >= 0) {
#ifdef Q_OS_WIN
        ::shutdown(socket, SD_BOTH);
#else
        ::shutdown(socket, SHUT_RDWR);
#endif
    }
    if (m_directoryTimer != nullptr) {
        delete m_directoryTimer;
        m_directoryTimer = nullptr;
    }
    m_remoteShellPid.clear();
    m_lastRemoteDirectory.clear();
    m_requestedRemoteDirectory.clear();
    m_directoryChangeInFlight.clear();
    m_directoryDiscoveryAttempts = 0;
    m_connected = false;

    for (SshTunnel* t : m_tunnels) {
        t->stop();
        delete t;
    }
    m_tunnels.clear();
    m_tunnelConfigs.clear();

    closeStats();

    for (X11Bridge* b : m_x11Bridges) {
        if (b->xNotifier != nullptr) {
            b->xNotifier->setEnabled(false);
            delete b->xNotifier;
        }
        if (b->channel != nullptr) {
            libssh2_channel_close(b->channel);
            libssh2_channel_free(b->channel);
        }
        if (b->xSock >= 0) {
            closeSocketFd(b->xSock);
        }
        delete b;
    }
    m_x11Bridges.clear();

    stopNotifiers();
    if (m_statsTimer != nullptr) {
        m_statsTimer->stop();
        delete m_statsTimer;
        m_statsTimer = nullptr;
    }
    if (m_keepAliveTimer != nullptr) {
        m_keepAliveTimer->stop();
        delete m_keepAliveTimer;
        m_keepAliveTimer = nullptr;
    }
    if (m_channel != nullptr) {
        libssh2_channel_close(m_channel);
        libssh2_channel_free(m_channel);
        m_channel = nullptr;
    }
    if (m_sftp != nullptr) {
        libssh2_sftp_shutdown(m_sftp);
        m_sftp = nullptr;
    }
    if ((m_session != nullptr) && m_session != m_jumpSession) {
        libssh2_session_disconnect(m_session, "Disconnecting");
        libssh2_session_free(m_session);
        m_session = nullptr;
    }
    if (m_session == m_jumpSession) {
        m_session = nullptr;
    }
    if (m_jumpChannel != nullptr) {
        libssh2_channel_close(m_jumpChannel);
        libssh2_channel_free(m_jumpChannel);
        m_jumpChannel = nullptr;
    }
    if (m_jumpSession != nullptr) {
        libssh2_session_disconnect(m_jumpSession, "Disconnecting");
        libssh2_session_free(m_jumpSession);
        m_jumpSession = nullptr;
    }
    if (m_jumpSock >= 0 && m_jumpSock != m_sock) {
        closeSocketFd(m_jumpSock);
    }
    m_jumpSock = -1;
    m_proxyTransport = false;
    closeSocket();
}
