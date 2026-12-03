#include <functional>
#include <QJsonDocument>
#include <QSettings>
#include "sessiontags.h"
#include <QPlainTextEdit>
#include "sessiondialog.h"
#include "terminalappearance.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QComboBox>
#include <QAbstractItemView>
#include <QLineEdit>
#include <QSpinBox>
#include <QPushButton>
#include <QLabel>
#include <QStackedWidget>
#include <QScrollArea>
#include <QFileDialog>
#include <QFontDialog>
#include <QCheckBox>
#include <QUuid>
#include "keyring.h"
#include <QTableWidget>
#include <QHeaderView>
#include <QTabWidget>
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QTreeWidget>
#include <QGroupBox>
#include <QSerialPortInfo>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <qtermwidget.h>

class TunnelEditDialog : public QDialog {
public:
    explicit TunnelEditDialog(QWidget* parent = nullptr) : QDialog(parent) {
        setWindowTitle(tr("Add SSH Tunnel"));
        setMinimumWidth(320);

        auto* layout = new QFormLayout(this);

        m_typeCombo = new QComboBox(this);
        m_typeCombo->addItem(tr("Local (Forward local port to remote)"), static_cast<int>(TunnelConfig::Type::Local));
        m_typeCombo->addItem(tr("Remote (Forward remote port to local)"), static_cast<int>(TunnelConfig::Type::Remote));
        m_typeCombo->addItem(tr("Dynamic (SOCKS5 proxy)"), static_cast<int>(TunnelConfig::Type::Dynamic));

        m_localPortSpin = new QSpinBox(this);
        m_localPortSpin->setRange(1, 65535);
        m_localPortSpin->setValue(8080);

        m_remoteHostEdit = new QLineEdit(this);
        m_remoteHostEdit->setPlaceholderText("e.g. localhost or 192.168.1.50");

        m_remotePortSpin = new QSpinBox(this);
        m_remotePortSpin->setRange(1, 65535);
        m_remotePortSpin->setValue(80);

        m_socksUsernameEdit = new QLineEdit(this);
        m_socksUsernameEdit->setPlaceholderText(tr("Optional SOCKS5 username"));
        m_socksPasswordEdit = new QLineEdit(this);
        m_socksPasswordEdit->setEchoMode(QLineEdit::Password);
        m_socksPasswordEdit->setPlaceholderText(tr("Optional SOCKS5 password"));

        layout->addRow(tr("Tunnel Type:"), m_typeCombo);
        layout->addRow(tr("Local Port:"), m_localPortSpin);
        layout->addRow(tr("Remote Host:"), m_remoteHostEdit);
        layout->addRow(tr("Remote Port:"), m_remotePortSpin);
        layout->addRow(tr("SOCKS5 Username:"), m_socksUsernameEdit);
        layout->addRow(tr("SOCKS5 Password:"), m_socksPasswordEdit);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        buttons->button(QDialogButtonBox::Ok)->setIcon(QIcon(QStringLiteral(":/icons/check.svg")));
        buttons->button(QDialogButtonBox::Cancel)->setIcon(QIcon(QStringLiteral(":/icons/close.svg")));
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            const bool dynamic = m_typeCombo->currentData().toInt() == static_cast<int>(TunnelConfig::Type::Dynamic);
            const QString host = m_remoteHostEdit->text().trimmed();
            if (!dynamic && host.isEmpty()) {
                QMessageBox::warning(this, tr("Invalid Tunnel"), tr("A remote host is required for this tunnel."));
                m_remoteHostEdit->setFocus();
                return;
            }
            if (!dynamic && host.contains(QRegularExpression(QStringLiteral("\\s")))) {
                QMessageBox::warning(this, tr("Invalid Tunnel"), tr("The remote host cannot contain whitespace."));
                m_remoteHostEdit->setFocus();
                return;
            }
            accept();
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addRow(buttons);

        connect(m_typeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            bool isDynamic = (m_typeCombo->currentData().toInt() == static_cast<int>(TunnelConfig::Type::Dynamic));
            m_remoteHostEdit->setDisabled(isDynamic);
            m_remotePortSpin->setDisabled(isDynamic);
        });
    }

    TunnelConfig getTunnelConfig() const {
        TunnelConfig c;
        c.type = static_cast<TunnelConfig::Type>(m_typeCombo->currentData().toInt());
        c.localPort = m_localPortSpin->value();
        c.remoteHost = m_remoteHostEdit->text().trimmed();
        c.remotePort = m_remotePortSpin->value();
        c.socksUsername = m_socksUsernameEdit->text();
        c.socksPassword = m_socksPasswordEdit->text();
        return c;
    }

private:
    QComboBox* m_typeCombo;
    QSpinBox* m_localPortSpin;
    QLineEdit* m_remoteHostEdit;
    QSpinBox* m_remotePortSpin;
    QLineEdit* m_socksUsernameEdit;
    QLineEdit* m_socksPasswordEdit;
};

SessionDialog::SessionDialog(QWidget* parent) : QDialog(parent) {
    m_id = QUuid::createUuid().toString();
    setupUi();
    setWindowTitle(tr("New Session"));
}

SessionDialog::SessionDialog(const Session& session, QWidget* parent) : QDialog(parent) {
    m_id = session.id;
    setupUi();
    loadSession(session);
    setWindowTitle(tr("Edit Session"));
}

void SessionDialog::setupUi() {
    setObjectName("sessionDialog");
    setMinimumSize(680, 560);
    resize(760, 700);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(24, 20, 24, 18);
    mainLayout->setSpacing(12);

    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    auto* contentWidget = new QWidget(scrollArea);
    auto* contentLayout = new QVBoxLayout(contentWidget);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(12);
    // Preserve the forms' minimum heights when the window or Windows DPI
    // scaling leaves less space than the complete session editor requires.
    contentLayout->setSizeConstraint(QLayout::SetMinimumSize);
    scrollArea->setWidget(contentWidget);
    mainLayout->addWidget(scrollArea, 1);

    auto* identityPanel = new QWidget(this);
    identityPanel->setObjectName("sessionIdentityPanel");
    auto* identityLayout = new QVBoxLayout(identityPanel);
    identityLayout->setContentsMargins(14, 12, 14, 12);
    identityLayout->setSpacing(8);

    auto* typeLayout = new QHBoxLayout();
    auto* typeLabel = new QLabel(tr("Session Type:"), this);
    m_typeCombo = new QComboBox(this);
    m_typeCombo->addItem(tr("SSH Session"), static_cast<int>(SessionType::SSH));
    m_typeCombo->addItem(tr("Local Terminal"), static_cast<int>(SessionType::Local));
    m_typeCombo->addItem(tr("Telnet Session"), static_cast<int>(SessionType::Telnet));
    m_typeCombo->addItem(tr("RDP Session"), static_cast<int>(SessionType::RDP));
    m_typeCombo->addItem(tr("VNC Session"), static_cast<int>(SessionType::VNC));
    m_typeCombo->addItem(tr("Serial Connection"), static_cast<int>(SessionType::Serial));
    m_typeCombo->addItem(tr("FTP Connection"), static_cast<int>(SessionType::FTP));
    typeLayout->addWidget(typeLabel);
    typeLayout->addWidget(m_typeCombo);
    identityLayout->addLayout(typeLayout);

    auto* nameLayout = new QHBoxLayout();
    auto* nameLabel = new QLabel(tr("Session Name:"), this);
    m_nameEdit = new QLineEdit(this);
    m_nameEdit->setPlaceholderText(tr("My Server"));
    nameLayout->addWidget(nameLabel);
    nameLayout->addWidget(m_nameEdit);
    identityLayout->addLayout(nameLayout);

    auto* groupLayout = new QHBoxLayout();
    auto* groupLabel = new QLabel(tr("Group:"), this);
    m_groupEdit = new QLineEdit(this);
    m_groupEdit->setPlaceholderText(tr("Optional (e.g. Production/Databases)"));
    groupLayout->addWidget(groupLabel);
    m_groupEdit->setObjectName("sessionGroupPath");
    groupLayout->addWidget(m_groupEdit);
    auto* chooseGroup = new QPushButton(tr("Choose group…"), this);
    chooseGroup->setObjectName("chooseSessionGroup");
    groupLayout->addWidget(chooseGroup);
    connect(chooseGroup, &QPushButton::clicked, this, &SessionDialog::chooseSessionGroup);
    identityLayout->addLayout(groupLayout);
    m_saveSessionCheck = new QCheckBox(tr("Save this session"), this);
    m_saveSessionCheck->setObjectName("saveSessionCheck");
    identityLayout->addWidget(m_saveSessionCheck);
    m_tagsEdit = new QPlainTextEdit(this);
    m_tagsEdit->setObjectName("sessionTagsEdit");
    m_tagsEdit->setPlaceholderText(tr("One key:value per line, e.g. App:MiApp\nApp:OtherApp"));
    m_tagsEdit->setMaximumHeight(70);
    identityLayout->addWidget(new QLabel(tr("Tags (key: values):"), this));
    identityLayout->addWidget(m_tagsEdit);
    auto* groupTagChoices = new QComboBox(this);
    groupTagChoices->setObjectName("groupTagChoices");
    groupTagChoices->setToolTip(tr("Choose a tag defined in this group"));
    identityLayout->addWidget(groupTagChoices);
    auto updateGroupTags = [this, groupTagChoices] {
        groupTagChoices->clear();
        groupTagChoices->addItem(tr("Add a group tag…"), QString());
        const auto metadata = QSettings().value("sessions/groupMetadata").toMap();
        QString group = m_groupEdit->text().trimmed();
        QStringList choices;
        while (!group.isEmpty()) {
            const auto tags =
                QJsonDocument::fromJson(metadata.value(group).toMap().value("tags").toByteArray()).object();
            choices.append(formatSessionTags(tags).split('\n', Qt::SkipEmptyParts));
            const int slash = group.lastIndexOf('/');
            group = slash < 0 ? QString() : group.left(slash);
        }
        choices.removeDuplicates();
        for (const QString& choice : choices) {
            groupTagChoices->addItem(choice, choice);
        }
        groupTagChoices->setEnabled(!choices.isEmpty());
    };
    connect(m_groupEdit, &QLineEdit::textChanged, this, updateGroupTags);
    connect(groupTagChoices, &QComboBox::activated, this, [this, groupTagChoices](int index) {
        const QString tag = groupTagChoices->itemData(index).toString();
        if (!tag.isEmpty()) {
            auto tags = parseSessionTags(m_tagsEdit->toPlainText());
            const auto added = parseSessionTags(tag);
            for (auto it = added.begin(); it != added.end(); ++it) {
                auto values = tags.value(it.key()).toArray();
                for (const auto& value : it.value().toArray()) {
                    if (!values.contains(value)) {
                        values.append(value);
                    }
                }
                tags.insert(it.key(), values);
            }
            m_tagsEdit->setPlainText(formatSessionTags(tags));
        }
        groupTagChoices->setCurrentIndex(0);
    });
    updateGroupTags();
    m_notesEdit = new QPlainTextEdit(this);
    m_notesEdit->setObjectName("sessionNotesEdit");
    m_notesEdit->setMaximumHeight(90);
    identityLayout->addWidget(new QLabel(tr("Notes:"), this));
    identityLayout->addWidget(m_notesEdit);
    contentLayout->addWidget(identityPanel);

    m_stackedWidget = new QStackedWidget(this);

    // ── SSH page ──
    auto* sshWidget = new QWidget(this);
    auto* sshLayout = new QVBoxLayout(sshWidget);
    sshLayout->setContentsMargins(0, 5, 0, 5);
    sshLayout->setSpacing(10);

    auto* sshTabs = new QTabWidget(sshWidget);
    sshLayout->addWidget(sshTabs);

    // Tab 1: Connection Info
    auto* connTab = new QWidget(sshTabs);
    auto* sshForm = new QFormLayout(connTab);
    connTab->setLayout(sshForm);
    sshForm->setContentsMargins(10, 10, 10, 10);
    sshForm->setSpacing(10);

    m_hostEdit = new QLineEdit(connTab);
    m_hostEdit->setPlaceholderText(tr("192.168.1.100 or example.com"));
    sshForm->addRow(tr("Host / IP:"), m_hostEdit);

    m_portSpin = new QSpinBox(connTab);
    m_portSpin->setRange(1, 65535);
    m_portSpin->setValue(22);
    sshForm->addRow(tr("Port:"), m_portSpin);

    m_userEdit = new QLineEdit(connTab);
    m_userEdit->setPlaceholderText(tr("root / username"));
    sshForm->addRow(tr("Username:"), m_userEdit);

    m_passwordEdit = new QLineEdit(connTab);
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    m_passwordEdit->setPlaceholderText(tr("Optional (stored in Keyring)"));
    sshForm->addRow(tr("Password:"), m_passwordEdit);

    m_savePasswordCheck = new QCheckBox(tr("Save securely in system keyring"), connTab);
    sshForm->addRow("", m_savePasswordCheck);

    m_x11ForwardCheck = new QCheckBox(tr("Enable X11 Forwarding (-Y)"), connTab);
    sshForm->addRow("", m_x11ForwardCheck);

    m_autoReconnectCheck = new QCheckBox(tr("Auto-reconnect on disconnect"), connTab);
    sshForm->addRow("", m_autoReconnectCheck);

    auto* keyLayout = new QHBoxLayout();
    m_keyEdit = new QLineEdit(connTab);
    m_keyEdit->setPlaceholderText(tr("Optional (uses agent if empty)"));
    auto* keyBrowseBtn = new QPushButton(tr("Browse..."), connTab);
    keyLayout->addWidget(m_keyEdit);
    keyLayout->addWidget(keyBrowseBtn);
    sshForm->addRow(tr("Private Key:"), keyLayout);

    connect(keyBrowseBtn, &QPushButton::clicked, this, [this] {
        QString path =
            QFileDialog::getOpenFileName(this, tr("Select Private Key"), QDir::homePath(), tr("All Files (*)"));
        if (!path.isEmpty()) {
            m_keyEdit->setText(path);
        }
    });

    auto* jumpLabel = new QLabel(tr("Optional SSH bastion (ProxyJump)"), connTab);
    sshForm->addRow(QString(), jumpLabel);

    m_jumpSessionCombo = new QComboBox(connTab);
    m_jumpSessionCombo->setObjectName("jumpSessionCombo");
    m_jumpSessionCombo->setMaxVisibleItems(8);
    m_jumpSessionCombo->addItem(tr("Manual bastion configuration"), QString());
    for (const Session& saved : SessionManager::loadSessions()) {
        if (saved.id != m_id && saved.type == SessionType::SSH && saved.jumpHost.trimmed().isEmpty() &&
            saved.jumpSessionId.isEmpty()) {
            m_jumpSessionCombo->addItem(
                QStringLiteral("%1 (%2@%3:%4)").arg(saved.name, saved.user, saved.host).arg(saved.port), saved.id);
        }
    }
    const int jumpRows = qMin(8, m_jumpSessionCombo->count());
    const int jumpRowHeight = qMax(28, m_jumpSessionCombo->fontMetrics().height() + 10);
    m_jumpSessionCombo->view()->setMinimumHeight((jumpRows * jumpRowHeight) + 2);
    sshForm->addRow(tr("Use saved SSH session:"), m_jumpSessionCombo);

    m_jumpHostEdit = new QLineEdit(connTab);
    m_jumpHostEdit->setPlaceholderText(tr("bastion.example.com (empty = direct)"));
    sshForm->addRow(tr("Jump host:"), m_jumpHostEdit);

    m_jumpPortSpin = new QSpinBox(connTab);
    m_jumpPortSpin->setRange(1, 65535);
    m_jumpPortSpin->setValue(22);
    sshForm->addRow(tr("Jump port:"), m_jumpPortSpin);

    m_jumpUserEdit = new QLineEdit(connTab);
    m_jumpUserEdit->setPlaceholderText(tr("Optional (uses target user)"));
    sshForm->addRow(tr("Jump user:"), m_jumpUserEdit);

    auto* jumpKeyLayout = new QHBoxLayout();
    m_jumpKeyEdit = new QLineEdit(connTab);
    m_jumpKeyEdit->setPlaceholderText(tr("Optional (uses target key or agent)"));
    auto* jumpKeyBrowseBtn = new QPushButton(tr("Browse..."), connTab);
    jumpKeyLayout->addWidget(m_jumpKeyEdit);
    jumpKeyLayout->addWidget(jumpKeyBrowseBtn);
    sshForm->addRow(tr("Jump private key:"), jumpKeyLayout);

    m_jumpPasswordEdit = new QLineEdit(connTab);
    m_jumpPasswordEdit->setEchoMode(QLineEdit::Password);
    m_jumpPasswordEdit->setPlaceholderText(tr("Optional (stored in Keyring)"));
    sshForm->addRow(tr("Jump password:"), m_jumpPasswordEdit);
    m_saveJumpPasswordCheck = new QCheckBox(tr("Save bastion password securely in system keyring"), connTab);
    sshForm->addRow("", m_saveJumpPasswordCheck);
    m_jumpPasswordEdit->setEnabled(false);
    connect(m_saveJumpPasswordCheck, &QCheckBox::toggled, m_jumpPasswordEdit, &QWidget::setEnabled);
    connect(m_jumpSessionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this, jumpKeyBrowseBtn](int) {
                const QString id = m_jumpSessionCombo->currentData().toString();
                const bool manual = id.isEmpty();
                if (!manual) {
                    for (const Session& saved : SessionManager::loadSessions()) {
                        if (saved.id != id) {
                            continue;
                        }
                        m_jumpHostEdit->setText(saved.host);
                        m_jumpPortSpin->setValue(saved.port);
                        m_jumpUserEdit->setText(saved.user);
                        m_jumpKeyEdit->setText(saved.keyPath);
                        break;
                    }
                }
                m_jumpHostEdit->setEnabled(manual);
                m_jumpPortSpin->setEnabled(manual);
                m_jumpUserEdit->setEnabled(manual);
                m_jumpKeyEdit->setEnabled(manual);
                jumpKeyBrowseBtn->setEnabled(manual);
                m_saveJumpPasswordCheck->setEnabled(manual);
                m_jumpPasswordEdit->setEnabled(manual && m_saveJumpPasswordCheck->isChecked());
            });

    connect(jumpKeyBrowseBtn, &QPushButton::clicked, this, [this] {
        const QString path =
            QFileDialog::getOpenFileName(this, tr("Select Jump Private Key"), QDir::homePath(), tr("All Files (*)"));
        if (!path.isEmpty()) {
            m_jumpKeyEdit->setText(path);
        }
    });

    sshTabs->addTab(connTab, tr("SSH Connection"));

    // Tab 2: Tunnels Config
    auto* tunnelsTab = new QWidget(sshTabs);
    auto* tunnelsLayout = new QVBoxLayout(tunnelsTab);
    tunnelsTab->setLayout(tunnelsLayout);
    tunnelsLayout->setContentsMargins(10, 10, 10, 10);
    tunnelsLayout->setSpacing(10);

    m_tunnelsTable = new QTableWidget(tunnelsTab);
    m_tunnelsTable->setColumnCount(4);
    m_tunnelsTable->setHorizontalHeaderLabels({tr("Type"), tr("Local Port"), tr("Remote Host"), tr("Remote Port")});
    m_tunnelsTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_tunnelsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tunnelsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    tunnelsLayout->addWidget(m_tunnelsTable);

    auto* tbtnLayout = new QHBoxLayout();
    m_addTunnelBtn = new QPushButton(tr("Add Tunnel"), tunnelsTab);
    m_deleteTunnelBtn = new QPushButton(tr("Delete Tunnel"), tunnelsTab);
    tbtnLayout->addWidget(m_addTunnelBtn);
    tbtnLayout->addWidget(m_deleteTunnelBtn);
    tunnelsLayout->addLayout(tbtnLayout);

    connect(m_addTunnelBtn, &QPushButton::clicked, this, [this] {
        TunnelEditDialog dialog(this);
        if (dialog.exec() == QDialog::Accepted) {
            TunnelConfig config = dialog.getTunnelConfig();
            m_tunnels.append(config);

            int row = m_tunnelsTable->rowCount();
            m_tunnelsTable->insertRow(row);

            QString typeStr = (config.type == TunnelConfig::Type::Local)    ? tr("Local (L)")
                              : (config.type == TunnelConfig::Type::Remote) ? tr("Remote (R)")
                                                                            : tr("Dynamic (D)");
            m_tunnelsTable->setItem(row, 0, new QTableWidgetItem(typeStr));
            m_tunnelsTable->setItem(row, 1, new QTableWidgetItem(QString::number(config.localPort)));
            m_tunnelsTable->setItem(row, 2, new QTableWidgetItem(config.remoteHost));
            m_tunnelsTable->setItem(row, 3,
                                    new QTableWidgetItem(config.type == TunnelConfig::Type::Dynamic
                                                             ? "-"
                                                             : QString::number(config.remotePort)));
        }
    });

    connect(m_deleteTunnelBtn, &QPushButton::clicked, this, [this] {
        int row = m_tunnelsTable->currentRow();
        if (row >= 0 && row < m_tunnels.size()) {
            m_tunnels.removeAt(row);
            m_tunnelsTable->removeRow(row);
        }
    });

    sshTabs->addTab(tunnelsTab, tr("Port Forwarding"));

    // Tab 3: Advanced (SSH options and shared terminal settings)
    auto* advancedTab = new QWidget(sshTabs);
    auto* advancedLayout = new QVBoxLayout(advancedTab);
    advancedLayout->setContentsMargins(10, 10, 10, 10);
    advancedLayout->setSpacing(12);
    auto* advancedForm = new QFormLayout();
    advancedLayout->addLayout(advancedForm);
    advancedForm->setSpacing(10);

    m_sshAttemptsSpin = new QSpinBox(advancedTab);
    m_sshAttemptsSpin->setObjectName("sshConnectionAttempts");
    m_sshAttemptsSpin->setRange(1, Session::MaxSshConnectionAttempts);
    m_sshAttemptsSpin->setValue(Session::DefaultSshConnectionAttempts);
    m_sshAttemptsSpin->setToolTip(tr("Maximum SSH connection attempts, including the first attempt."));
    advancedForm->addRow(tr("SSH connection attempts:"), m_sshAttemptsSpin);

    m_keepAliveSpin = new QSpinBox(advancedTab);
    m_keepAliveSpin->setRange(0, 3600);
    m_keepAliveSpin->setValue(0);
    m_keepAliveSpin->setToolTip(tr("Seconds between SSH keep-alive probes. 0 disables it."));
    advancedForm->addRow(tr("Keep-alive (sec, 0=off):"), m_keepAliveSpin);

    m_cipherEdit = new QLineEdit(advancedTab);
    m_cipherEdit->setPlaceholderText(tr("Default"));
    m_cipherEdit->setToolTip(tr("Comma-separated, e.g. aes128-ctr,aes256-ctr"));
    advancedForm->addRow(tr("Encryption ciphers:"), m_cipherEdit);

    m_kexEdit = new QLineEdit(advancedTab);
    m_kexEdit->setPlaceholderText(tr("Default"));
    m_kexEdit->setToolTip(tr("Comma-separated, e.g. curve25519-sha256,diffie-hellman-group14-sha256"));
    advancedForm->addRow(tr("Key exchange:"), m_kexEdit);

    m_macEdit = new QLineEdit(advancedTab);
    m_macEdit->setPlaceholderText(tr("Default"));
    m_macEdit->setToolTip(tr("Comma-separated, e.g. hmac-sha2-256,hmac-sha2-512"));
    advancedForm->addRow(tr("MAC algorithms:"), m_macEdit);

    advancedForm->addRow(new QLabel(tr("Leave a field empty to use libssh2 defaults."), advancedTab));

    sshTabs->addTab(advancedTab, tr("Advanced"));

    m_stackedWidget->addWidget(sshWidget); // index 0

    // ── Local page ──
    auto* localWidget = new QWidget(this);
    auto* localForm = new QFormLayout(localWidget);
    localForm->setContentsMargins(0, 10, 0, 10);
    localForm->setSpacing(10);

    m_shellEdit = new QLineEdit(localWidget);
#ifdef Q_OS_WIN
    m_shellEdit->setText("cmd.exe");
#else
    m_shellEdit->setText("/bin/bash");
#endif
    localForm->addRow(tr("Shell Path:"), m_shellEdit);

    m_stackedWidget->addWidget(localWidget); // index 1

    // ── Telnet page ──
    auto* telnetWidget = new QWidget(this);
    auto* telnetForm = new QFormLayout(telnetWidget);
    telnetForm->setContentsMargins(0, 10, 0, 10);
    telnetForm->setSpacing(10);

    m_telnetHostEdit = new QLineEdit(telnetWidget);
    m_telnetHostEdit->setPlaceholderText(tr("192.168.1.100 or example.com"));
    telnetForm->addRow(tr("Host / IP:"), m_telnetHostEdit);

    m_telnetPortSpin = new QSpinBox(telnetWidget);
    m_telnetPortSpin->setRange(1, 65535);
    m_telnetPortSpin->setValue(23);
    telnetForm->addRow(tr("Port:"), m_telnetPortSpin);

    m_stackedWidget->addWidget(telnetWidget); // index 2

    // ── RDP page ──
    auto* rdpWidget = new QWidget(this);
    auto* rdpForm = new QFormLayout(rdpWidget);
    rdpForm->setContentsMargins(0, 10, 0, 10);
    rdpForm->setSpacing(10);

    m_rdpHostEdit = new QLineEdit(rdpWidget);
    m_rdpHostEdit->setPlaceholderText(tr("192.168.1.100 or example.com"));
    rdpForm->addRow(tr("Host / IP:"), m_rdpHostEdit);

    m_rdpPortSpin = new QSpinBox(rdpWidget);
    m_rdpPortSpin->setRange(1, 65535);
    m_rdpPortSpin->setValue(3389);
    rdpForm->addRow(tr("Port:"), m_rdpPortSpin);

    m_rdpUserEdit = new QLineEdit(rdpWidget);
    m_rdpUserEdit->setPlaceholderText(tr("username or DOMAIN\\username"));
    rdpForm->addRow(tr("Username:"), m_rdpUserEdit);
    m_rdpPasswordEdit = new QLineEdit(rdpWidget);
    m_rdpPasswordEdit->setEchoMode(QLineEdit::Password);
    m_rdpPasswordEdit->setPlaceholderText(tr("Optional (stored in Keyring)"));
    rdpForm->addRow(tr("Password:"), m_rdpPasswordEdit);
    m_rdpSavePasswordCheck = new QCheckBox(tr("Save securely in system keyring"), rdpWidget);
    rdpForm->addRow("", m_rdpSavePasswordCheck);

    m_stackedWidget->addWidget(rdpWidget); // index 3

    // ── VNC page ──
    auto* vncWidget = new QWidget(this);
    auto* vncForm = new QFormLayout(vncWidget);
    vncForm->setContentsMargins(0, 10, 0, 10);
    vncForm->setSpacing(10);

    m_vncHostEdit = new QLineEdit(vncWidget);
    m_vncHostEdit->setPlaceholderText(tr("192.168.1.100 or example.com"));
    vncForm->addRow(tr("Host / IP:"), m_vncHostEdit);

    m_vncPortSpin = new QSpinBox(vncWidget);
    m_vncPortSpin->setRange(1, 65535);
    m_vncPortSpin->setValue(5900);
    vncForm->addRow(tr("Port:"), m_vncPortSpin);

    m_vncPasswordEdit = new QLineEdit(vncWidget);
    m_vncPasswordEdit->setEchoMode(QLineEdit::Password);
    m_vncPasswordEdit->setPlaceholderText(tr("Optional (stored in Keyring)"));
    vncForm->addRow(tr("Password:"), m_vncPasswordEdit);

    m_stackedWidget->addWidget(vncWidget); // index 4

    // ── Serial page ──
    auto* serialWidget = new QWidget(this);
    auto* serialForm = new QFormLayout(serialWidget);
    serialForm->setContentsMargins(0, 10, 0, 10);
    serialForm->setSpacing(10);

    m_serialPortCombo = new QComboBox(serialWidget);
    m_serialPortCombo->setEditable(true);
    m_serialPortCombo->setInsertPolicy(QComboBox::NoInsert);
    m_serialPortCombo->setPlaceholderText(tr("Select or enter a port (e.g. COM3 or /dev/ttyUSB0)"));
    for (const QSerialPortInfo& info : QSerialPortInfo::availablePorts()) {
        const QString name = info.portName();
        QString label = name;
        if (!info.description().isEmpty()) {
            label += QStringLiteral(" — ") + info.description();
        }
        m_serialPortCombo->addItem(label, name);
    }
    if (m_serialPortCombo->count() == 0) {
        m_serialPortCombo->setCurrentText(QStringLiteral("COM3"));
    }
    serialForm->addRow(tr("Serial Port:"), m_serialPortCombo);

    m_serialBaudCombo = new QComboBox(serialWidget);
    m_serialBaudCombo->addItems({"9600", "19200", "38400", "57600", "115200"});
    m_serialBaudCombo->setCurrentText("115200");
    serialForm->addRow(tr("Baud Rate:"), m_serialBaudCombo);

    m_serialDataBitsCombo = new QComboBox(serialWidget);
    m_serialDataBitsCombo->addItem("5", 5);
    m_serialDataBitsCombo->addItem("6", 6);
    m_serialDataBitsCombo->addItem("7", 7);
    m_serialDataBitsCombo->addItem("8", 8);
    m_serialDataBitsCombo->setCurrentText("8");
    serialForm->addRow(tr("Data Bits:"), m_serialDataBitsCombo);

    m_serialParityCombo = new QComboBox(serialWidget);
    m_serialParityCombo->addItem(tr("None"), 0);
    m_serialParityCombo->addItem(tr("Even"), 2);
    m_serialParityCombo->addItem(tr("Odd"), 3);
    serialForm->addRow(tr("Parity:"), m_serialParityCombo);

    m_serialStopBitsCombo = new QComboBox(serialWidget);
    m_serialStopBitsCombo->addItem("1", 1);
    m_serialStopBitsCombo->addItem("1.5", 3);
    m_serialStopBitsCombo->addItem("2", 2);
    serialForm->addRow(tr("Stop Bits:"), m_serialStopBitsCombo);

    m_serialFlowCombo = new QComboBox(serialWidget);
    m_serialFlowCombo->addItem(tr("None"), 0);
    m_serialFlowCombo->addItem(tr("RTS/CTS"), 1);
    m_serialFlowCombo->addItem(tr("XON/XOFF"), 2);
    serialForm->addRow(tr("Flow Control:"), m_serialFlowCombo);

    m_serialDtrCheck = new QCheckBox(tr("Assert DTR"), serialWidget);
    m_serialDtrCheck->setChecked(true);
    serialForm->addRow(tr("DTR:"), m_serialDtrCheck);

    m_serialRtsCheck = new QCheckBox(tr("Assert RTS"), serialWidget);
    m_serialRtsCheck->setChecked(true);
    serialForm->addRow(tr("RTS:"), m_serialRtsCheck);

    m_serialCmdCombo = new QComboBox(serialWidget);
    m_serialCmdCombo->addItems({"picocom", "screen", "minicom"});
    serialForm->addRow(tr("Serial Tool:"), m_serialCmdCombo);

    m_stackedWidget->addWidget(serialWidget); // index 5

    // ── FTP page ──
    auto* ftpWidget = new QWidget(this);
    auto* ftpForm = new QFormLayout(ftpWidget);
    ftpForm->setContentsMargins(0, 10, 0, 10);
    ftpForm->setSpacing(10);

    m_ftpHostEdit = new QLineEdit(ftpWidget);
    m_ftpHostEdit->setPlaceholderText(tr("192.168.1.100 or example.com"));
    ftpForm->addRow(tr("Host / IP:"), m_ftpHostEdit);

    m_ftpPortSpin = new QSpinBox(ftpWidget);
    m_ftpPortSpin->setRange(1, 65535);
    m_ftpPortSpin->setValue(21);
    ftpForm->addRow(tr("Port:"), m_ftpPortSpin);

    m_ftpUserEdit = new QLineEdit(ftpWidget);
    m_ftpUserEdit->setPlaceholderText(tr("anonymous / username"));
    ftpForm->addRow(tr("Username:"), m_ftpUserEdit);

    m_ftpPasswordEdit = new QLineEdit(ftpWidget);
    m_ftpPasswordEdit->setEchoMode(QLineEdit::Password);
    m_ftpPasswordEdit->setPlaceholderText(tr("Optional (stored in Keyring)"));
    ftpForm->addRow(tr("Password:"), m_ftpPasswordEdit);

    m_ftpTlsCheck = new QCheckBox(tr("Use explicit FTPS (TLS certificate validation)"), ftpWidget);
    m_ftpTlsCheck->setChecked(true);
    ftpForm->addRow(QString(), m_ftpTlsCheck);

    m_ftpTlsVersionCombo = new QComboBox(ftpWidget);
    m_ftpTlsVersionCombo->addItem(tr("TLS 1.2 or newer"), 12);
    m_ftpTlsVersionCombo->addItem(tr("TLS 1.3 only"), 13);
    ftpForm->addRow(tr("Minimum TLS version:"), m_ftpTlsVersionCombo);

    auto* caFileWidget = new QWidget(ftpWidget);
    auto* caFileLayout = new QHBoxLayout(caFileWidget);
    caFileLayout->setContentsMargins(0, 0, 0, 0);
    m_ftpTlsCaFileEdit = new QLineEdit(caFileWidget);
    m_ftpTlsCaFileEdit->setPlaceholderText(tr("Use the system CA store"));
    auto* caFileButton = new QPushButton(tr("Browse..."), caFileWidget);
    caFileLayout->addWidget(m_ftpTlsCaFileEdit);
    caFileLayout->addWidget(caFileButton);
    connect(caFileButton, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Select CA certificate bundle"));
        if (!path.isEmpty()) {
            m_ftpTlsCaFileEdit->setText(path);
        }
    });
    ftpForm->addRow(tr("Custom CA bundle:"), caFileWidget);

    m_ftpTlsAllowInvalidCheck = new QCheckBox(tr("Allow invalid certificates (unsafe)"), ftpWidget);
    ftpForm->addRow(QString(), m_ftpTlsAllowInvalidCheck);

    auto updateTlsControls = [this] {
        const bool enabled = m_ftpTlsCheck && m_ftpTlsCheck->isChecked();
        if (m_ftpTlsVersionCombo) {
            m_ftpTlsVersionCombo->setEnabled(enabled);
        }
        if (m_ftpTlsCaFileEdit) {
            m_ftpTlsCaFileEdit->setEnabled(enabled);
        }
        if (m_ftpTlsAllowInvalidCheck) {
            m_ftpTlsAllowInvalidCheck->setEnabled(enabled);
        }
    };
    connect(m_ftpTlsCheck, &QCheckBox::toggled, this, updateTlsControls);
    updateTlsControls();

    m_stackedWidget->addWidget(ftpWidget); // index 6

    contentLayout->addWidget(m_stackedWidget);

    // ── Shared terminal settings (scrollback, font) ──
    // Applies to SSH / Local / Telnet / Serial; hidden for RDP / VNC / FTP.
    m_terminalSettingsWidget = new QWidget(this);
    auto* termForm = new QFormLayout(m_terminalSettingsWidget);
    termForm->setContentsMargins(0, 0, 0, 0);
    termForm->setSpacing(8);

    m_scrollbackSpin = new QSpinBox(m_terminalSettingsWidget);
    m_scrollbackSpin->setRange(0, 1000000);
    m_scrollbackSpin->setSingleStep(1000);
    m_scrollbackSpin->setValue(5000);
    m_scrollbackSpin->setToolTip(tr("Lines of scrollback history. 0 disables scrollback."));
    termForm->addRow(tr("Scrollback (lines):"), m_scrollbackSpin);

    m_colorSchemeCombo = new QComboBox(m_terminalSettingsWidget);
    m_colorSchemeCombo->addItem(tr("Use global setting"), QString());
    for (const QString& scheme : QTermWidget::availableColorSchemes()) {
        m_colorSchemeCombo->addItem(scheme, scheme);
    }
    termForm->addRow(tr("Color scheme:"), m_colorSchemeCombo);

    m_terminalTypeEdit = new QLineEdit(m_terminalSettingsWidget);
    m_terminalTypeEdit->setText(QStringLiteral("xterm-256color"));
    m_terminalTypeEdit->setPlaceholderText(tr("e.g. xterm-256color, vt100"));
    termForm->addRow(tr("TERM:"), m_terminalTypeEdit);

    m_languageEdit = new QLineEdit(m_terminalSettingsWidget);
    m_languageEdit->setPlaceholderText(tr("Optional, e.g. en_US.UTF-8"));
    termForm->addRow(tr("LANG:"), m_languageEdit);

    m_promptPatternEdit = new QLineEdit(m_terminalSettingsWidget);
    m_promptPatternEdit->setPlaceholderText(tr("Optional regular expression, e.g. [#$>]\\s*$"));
    m_promptPatternEdit->setToolTip(tr("A matching prompt is recorded in session diagnostics."));
    termForm->addRow(tr("Prompt regex:"), m_promptPatternEdit);

    m_encodingCombo = new QComboBox(m_terminalSettingsWidget);
    m_encodingCombo->addItem(QStringLiteral("UTF-8"), QStringLiteral("UTF-8"));
    m_encodingCombo->addItem(tr("System locale"), QStringLiteral("Locale"));
    termForm->addRow(tr("Encoding:"), m_encodingCombo);

    m_readOnlyCheck = new QCheckBox(tr("Read-only session (block input)"), m_terminalSettingsWidget);
    m_readOnlyCheck->setToolTip(
        tr("Keep terminal output visible but prevent commands and special characters from being sent."));
    termForm->addRow(QString(), m_readOnlyCheck);

    m_backspaceCombo = new QComboBox(m_terminalSettingsWidget);
    m_backspaceCombo->addItem(tr("Delete (0x7F)"), QString(QChar(0x7f)));
    m_backspaceCombo->addItem(tr("Ctrl-H (0x08)"), QString(QChar(0x08)));
    termForm->addRow(tr("Backspace sends:"), m_backspaceCombo);

    m_enterCombo = new QComboBox(m_terminalSettingsWidget);
    m_enterCombo->addItem(tr("Carriage return (CR, 0x0D)"), QString(QChar('\r')));
    m_enterCombo->addItem(tr("Line feed (LF, 0x0A)"), QString(QChar('\n')));
    m_enterCombo->addItem(tr("CR followed by LF (0x0D 0x0A)"), QString(QChar('\r')) + QChar('\n'));
    termForm->addRow(tr("Enter sends:"), m_enterCombo);

    m_ciscoBreakEdit = new QLineEdit(m_terminalSettingsWidget);
    m_ciscoBreakEdit->setText(QStringLiteral("1E"));
    m_ciscoBreakEdit->setPlaceholderText(tr("Hex bytes, e.g. 1E"));
    m_ciscoBreakEdit->setToolTip(tr("Cisco escape sequence (Ctrl+^ by default), written as hexadecimal bytes. This is "
                                    "separate from the protocol Break signal."));
    termForm->addRow(tr("Cisco escape sequence (hex):"), m_ciscoBreakEdit);

    m_manufacturerCombo = new QComboBox(m_terminalSettingsWidget);
    m_manufacturerCombo->addItem(tr("Generic"), QStringLiteral("generic"));
    m_manufacturerCombo->addItem(tr("Cisco IOS"), QStringLiteral("cisco"));
    m_manufacturerCombo->addItem(tr("Juniper Junos"), QStringLiteral("juniper"));
    m_manufacturerCombo->addItem(tr("MikroTik RouterOS"), QStringLiteral("mikrotik"));
    m_manufacturerCombo->addItem(tr("FortiOS"), QStringLiteral("fortios"));
    m_manufacturerCombo->setToolTip(tr("Applies common terminal defaults; individual values remain editable."));
    termForm->addRow(tr("Manufacturer profile:"), m_manufacturerCombo);
    connect(m_manufacturerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        const QString profile = m_manufacturerCombo->itemData(index).toString();
        if (profile == QStringLiteral("cisco")) {
            m_terminalTypeEdit->setText(QStringLiteral("xterm-256color"));
            m_ciscoBreakEdit->setText(QStringLiteral("1E"));
        } else if (profile == QStringLiteral("juniper")) {
            m_terminalTypeEdit->setText(QStringLiteral("vt100"));
            m_ciscoBreakEdit->setText(QStringLiteral("1E"));
        } else if (profile == QStringLiteral("mikrotik")) {
            m_terminalTypeEdit->setText(QStringLiteral("xterm"));
            m_ciscoBreakEdit->setText(QStringLiteral("1E"));
        } else if (profile == QStringLiteral("fortios")) {
            m_terminalTypeEdit->setText(QStringLiteral("xterm-256color"));
            m_ciscoBreakEdit->setText(QStringLiteral("1E"));
        }
    });

    m_initialRowsSpin = new QSpinBox(m_terminalSettingsWidget);
    m_initialRowsSpin->setRange(1, 200);
    m_initialRowsSpin->setValue(24);
    termForm->addRow(tr("Initial rows:"), m_initialRowsSpin);

    m_initialColumnsSpin = new QSpinBox(m_terminalSettingsWidget);
    m_initialColumnsSpin->setRange(1, 400);
    m_initialColumnsSpin->setValue(80);
    termForm->addRow(tr("Initial columns:"), m_initialColumnsSpin);

    auto* fontRow = new QHBoxLayout();
    m_fontLabel = new QLabel(m_terminalSettingsWidget);
    m_font = TerminalAppearance::globalFont();
    m_fontLabel->setText(tr("Global default"));
    fontRow->addWidget(m_fontLabel, 1);
    auto* chooseFontBtn = new QPushButton(tr("Choose Font..."), m_terminalSettingsWidget);
    fontRow->addWidget(chooseFontBtn);
    termForm->addRow(tr("Font:"), fontRow);

    connect(chooseFontBtn, &QPushButton::clicked, this, [this] {
        QFontDialog dialog(m_font, this);
        dialog.setWindowTitle(tr("Select Terminal Font"));
        dialog.setOption(QFontDialog::MonospacedFonts, true);
        if (dialog.exec() == QDialog::Accepted) {
            m_font = dialog.selectedFont();
            m_font.setFixedPitch(true);
            m_fontLabel->setText(QString("%1, %2pt").arg(m_font.family()).arg(m_font.pointSize()));
            m_fontChosen = true;
        }
    });

    contentLayout->addWidget(m_terminalSettingsWidget);
    contentLayout->addStretch();

    auto updateTerminalSettingsVisibility = [this, advancedLayout, contentLayout](int index) {
        // SSH(0), Local(1), Telnet(2), Serial(5) use a terminal emulator.
        const bool visible = (index == 0 || index == 1 || index == 2 || index == 5);
        // Reuse the same controls so switching session types preserves edits.
        advancedLayout->removeWidget(m_terminalSettingsWidget);
        contentLayout->removeWidget(m_terminalSettingsWidget);
        if (index == 0) {
            advancedLayout->addWidget(m_terminalSettingsWidget);
        } else {
            contentLayout->insertWidget(contentLayout->count() - 1, m_terminalSettingsWidget);
        }
        m_terminalSettingsWidget->setVisible(visible);
    };
    updateTerminalSettingsVisibility(0);
    connect(m_typeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, updateTerminalSettingsVisibility);

    connect(m_typeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) { m_stackedWidget->setCurrentIndex(index); });

    auto* btnLayout = new QHBoxLayout();
    btnLayout->addStretch();
    auto* cancelBtn = new QPushButton(tr("Cancel"), this);
    cancelBtn->setObjectName("cancelButton");
    auto* saveBtn = new QPushButton(tr("Connect"), this);
    saveBtn->setObjectName("primaryButton");

    btnLayout->addWidget(cancelBtn);
    auto updateAction = [this, saveBtn] {
        saveBtn->setText(!m_saveSessionCheck->isEnabled()  ? tr("Save")
                         : m_saveSessionCheck->isChecked() ? tr("Save and connect")
                                                           : tr("Connect"));
    };
    connect(m_saveSessionCheck, &QCheckBox::toggled, this, updateAction);
    updateAction();
    btnLayout->addWidget(saveBtn);
    mainLayout->addLayout(btnLayout);

    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(saveBtn, &QPushButton::clicked, this, &QDialog::accept);
}

void SessionDialog::loadSession(const Session& session) {
    m_nameEdit->setText(session.name);
    m_groupEdit->setText(session.group);
    m_favorite = session.favorite;
    m_tagsEdit->setPlainText(formatSessionTags(session.tags));
    m_notesEdit->setPlainText(session.notes);
    setSaveSession(true, false);

    switch (session.type) {
    case SessionType::SSH:
        m_typeCombo->setCurrentIndex(0);
        m_hostEdit->setText(session.host);
        m_portSpin->setValue(session.port);
        m_userEdit->setText(session.user);
        m_keyEdit->setText(session.keyPath);
        if (m_jumpHostEdit != nullptr) {
            m_jumpHostEdit->setText(session.jumpHost);
        }
        if (m_jumpPortSpin != nullptr) {
            m_jumpPortSpin->setValue(session.jumpPort > 0 ? session.jumpPort : 22);
        }
        if (m_jumpUserEdit != nullptr) {
            m_jumpUserEdit->setText(session.jumpUser);
        }
        if (m_jumpKeyEdit != nullptr) {
            m_jumpKeyEdit->setText(session.jumpKeyPath);
        }
        if (!session.jumpSessionId.isEmpty()) {
            int index = m_jumpSessionCombo->findData(session.jumpSessionId);
            if (index < 0) {
                m_jumpSessionCombo->addItem(tr("Unavailable bastion session"), session.jumpSessionId);
                index = m_jumpSessionCombo->count() - 1;
            }
            m_jumpSessionCombo->setCurrentIndex(index);
        }
        if (m_x11ForwardCheck != nullptr) {
            m_x11ForwardCheck->setChecked(session.x11Forwarding);
        }
        if (m_autoReconnectCheck != nullptr) {
            m_autoReconnectCheck->setChecked(session.autoReconnect);
            m_sshAttemptsSpin->setValue(session.sshConnectionAttempts);
        }

        m_tunnels = session.tunnels;
        m_tunnelsTable->setRowCount(0);
        for (const TunnelConfig& config : m_tunnels) {
            int row = m_tunnelsTable->rowCount();
            m_tunnelsTable->insertRow(row);

            QString typeStr = (config.type == TunnelConfig::Type::Local)    ? tr("Local (L)")
                              : (config.type == TunnelConfig::Type::Remote) ? tr("Remote (R)")
                                                                            : tr("Dynamic (D)");
            m_tunnelsTable->setItem(row, 0, new QTableWidgetItem(typeStr));
            m_tunnelsTable->setItem(row, 1, new QTableWidgetItem(QString::number(config.localPort)));
            m_tunnelsTable->setItem(row, 2, new QTableWidgetItem(config.remoteHost));
            m_tunnelsTable->setItem(row, 3,
                                    new QTableWidgetItem(config.type == TunnelConfig::Type::Dynamic
                                                             ? "-"
                                                             : QString::number(config.remotePort)));
        }

        {
            const QString jumpPassword = Keyring::lookupPassword(session.id + QStringLiteral(":jump"));
            m_jumpPasswordEdit->setText(jumpPassword);
            m_saveJumpPasswordCheck->setChecked(!jumpPassword.isEmpty());
            m_jumpPasswordEdit->setEnabled(m_jumpSessionCombo->currentIndex() == 0 && !jumpPassword.isEmpty());
            QString password = Keyring::lookupPassword(session.id);
            if (!password.isEmpty()) {
                m_passwordEdit->setText(password);
                m_savePasswordCheck->setChecked(true);
            }
        }
        break;
    case SessionType::Local:
        m_typeCombo->setCurrentIndex(1);
        m_shellEdit->setText(session.shellPath);
        break;
    case SessionType::Telnet:
        m_typeCombo->setCurrentIndex(2);
        m_telnetHostEdit->setText(session.host);
        m_telnetPortSpin->setValue(session.port);
        break;
    case SessionType::RDP:
        m_typeCombo->setCurrentIndex(3);
        m_rdpHostEdit->setText(session.host);
        m_rdpPortSpin->setValue(session.port > 0 ? session.port : 3389);
        m_rdpUserEdit->setText(session.user);
        {
            const QString password = Keyring::lookupPassword(session.id);
            m_rdpPasswordEdit->setText(password);
            m_rdpSavePasswordCheck->setChecked(!password.isEmpty());
        }
        break;
    case SessionType::VNC:
        m_typeCombo->setCurrentIndex(4);
        m_vncHostEdit->setText(session.host);
        m_vncPortSpin->setValue(session.port > 0 ? session.port : 5900);
        {
            QString password = Keyring::lookupPassword(session.id);
            if ((m_vncPasswordEdit != nullptr) && !password.isEmpty()) {
                m_vncPasswordEdit->setText(password);
            }
        }
        break;
    case SessionType::Serial: {
        m_typeCombo->setCurrentIndex(5);
        const int portIndex = m_serialPortCombo->findData(session.serialPort);
        if (portIndex >= 0) {
            m_serialPortCombo->setCurrentIndex(portIndex);
        } else {
            m_serialPortCombo->setCurrentText(session.serialPort);
        }
        m_serialBaudCombo->setCurrentText(QString::number(session.baudRate));
        m_serialCmdCombo->setCurrentText(session.serialCmd);
        m_serialDataBitsCombo->setCurrentText(QString::number(session.serialDataBits));
        m_serialParityCombo->setCurrentIndex(m_serialParityCombo->findData(session.serialParity));
        m_serialStopBitsCombo->setCurrentIndex(m_serialStopBitsCombo->findData(session.serialStopBits));
        m_serialFlowCombo->setCurrentIndex(m_serialFlowCombo->findData(session.serialFlowControl));
        m_serialDtrCheck->setChecked(session.serialDtr);
        m_serialRtsCheck->setChecked(session.serialRts);
        break;
    }
    case SessionType::FTP:
        m_typeCombo->setCurrentIndex(6);
        m_ftpHostEdit->setText(session.host);
        m_ftpPortSpin->setValue(session.port > 0 ? session.port : 21);
        m_ftpUserEdit->setText(session.user);
        m_ftpTlsCheck->setChecked(session.ftpTls);
        if (m_ftpTlsVersionCombo != nullptr) {
            const int versionIndex = m_ftpTlsVersionCombo->findData(session.ftpTlsMinimumVersion);
            m_ftpTlsVersionCombo->setCurrentIndex(versionIndex >= 0 ? versionIndex : 0);
        }
        if (m_ftpTlsCaFileEdit != nullptr) {
            m_ftpTlsCaFileEdit->setText(session.ftpTlsCaFile);
        }
        if (m_ftpTlsAllowInvalidCheck != nullptr) {
            m_ftpTlsAllowInvalidCheck->setChecked(session.ftpTlsAllowInvalidCertificates);
        }
        {
            QString password = Keyring::lookupPassword(session.id);
            if ((m_ftpPasswordEdit != nullptr) && !password.isEmpty()) {
                m_ftpPasswordEdit->setText(password);
            }
        }
        break;
    }

    // Shared terminal settings
    m_scrollbackSpin->setValue(session.scrollback > 0 ? session.scrollback : 5000);
    m_fontChosen = !session.fontFamily.isEmpty();
    if (m_fontChosen) {
        m_font = QFont(session.fontFamily, session.fontSize > 0 ? session.fontSize : 11);
        m_font.setFixedPitch(true);
        m_font.setStyleHint(QFont::Monospace);
        m_fontLabel->setText(QString("%1, %2pt").arg(m_font.family()).arg(m_font.pointSize()));
    } else {
        m_fontLabel->setText(tr("Global default"));
    }
    const int schemeIndex = m_colorSchemeCombo->findData(session.colorScheme);
    m_colorSchemeCombo->setCurrentIndex(schemeIndex >= 0 ? schemeIndex : 0);
    m_terminalTypeEdit->setText(session.terminalType.isEmpty() ? QStringLiteral("xterm-256color")
                                                               : session.terminalType);
    m_languageEdit->setText(session.language);
    m_promptPatternEdit->setText(session.promptPattern);
    const int encodingIndex =
        m_encodingCombo->findData(session.encoding.isEmpty() ? QStringLiteral("UTF-8") : session.encoding);
    m_encodingCombo->setCurrentIndex(encodingIndex >= 0 ? encodingIndex : 0);
    if (m_readOnlyCheck != nullptr) {
        m_readOnlyCheck->setChecked(session.readOnly);
    }
    const int backspaceIndex = m_backspaceCombo->findData(session.backspaceSequence);
    m_backspaceCombo->setCurrentIndex(backspaceIndex >= 0 ? backspaceIndex : 0);
    const int enterIndex = m_enterCombo->findData(session.enterSequence);
    m_enterCombo->setCurrentIndex(enterIndex >= 0 ? enterIndex : 0);
    m_ciscoBreakEdit->setText(session.ciscoBreakSequence.isEmpty() ? QStringLiteral("1E") : session.ciscoBreakSequence);
    if (m_manufacturerCombo != nullptr) {
        const QSignalBlocker blocker(m_manufacturerCombo);
        const int profileIndex = m_manufacturerCombo->findData(session.manufacturerProfile);
        m_manufacturerCombo->setCurrentIndex(profileIndex >= 0 ? profileIndex : 0);
    }
    m_initialRowsSpin->setValue(session.initialRows > 0 ? session.initialRows : 24);
    m_initialColumnsSpin->setValue(session.initialColumns > 0 ? session.initialColumns : 80);

    // SSH advanced options
    if (m_keepAliveSpin != nullptr) {
        m_keepAliveSpin->setValue(qMax(0, session.keepAliveSeconds));
        m_cipherEdit->setText(session.cryptCipher);
        m_kexEdit->setText(session.kexAlgo);
        m_macEdit->setText(session.macAlgo);
    }
}

Session SessionDialog::getSession() const {
    Session s;
    s.id = m_id;
    s.name = m_nameEdit->text().trimmed();
    s.group = m_groupEdit->text().trimmed();
    s.favorite = m_favorite;
    s.tags = parseSessionTags(m_tagsEdit->toPlainText());
    s.notes = m_notesEdit->toPlainText();

    int index = m_typeCombo->currentIndex();
    if (s.name.isEmpty()) {
        switch (index) {
        case 0:
            s.name = QString("SSH: %1").arg(m_hostEdit->text());
            break;
        case 1:
            s.name = tr("Local Shell");
            break;
        case 2:
            s.name = QString("Telnet: %1").arg(m_telnetHostEdit->text());
            break;
        case 3:
            s.name = QString("RDP: %1").arg(m_rdpHostEdit->text());
            break;
        case 4:
            s.name = QString("VNC: %1").arg(m_vncHostEdit->text());
            break;
        case 5:
            s.name = QString("Serial: %1").arg(m_serialPortCombo->currentText());
            break;
        case 6:
            s.name = QString("FTP: %1").arg(m_ftpHostEdit->text());
            break;
        default:
            break;
        }
    }

    switch (index) {
    case 0:
        s.type = SessionType::SSH;
        s.host = m_hostEdit->text().trimmed();
        s.port = m_portSpin->value();
        s.user = m_userEdit->text().trimmed();
        s.keyPath = m_keyEdit->text().trimmed();
        s.jumpHost = (m_jumpHostEdit != nullptr) ? m_jumpHostEdit->text().trimmed() : QString();
        s.jumpPort = (m_jumpPortSpin != nullptr) ? m_jumpPortSpin->value() : 22;
        s.jumpUser = (m_jumpUserEdit != nullptr) ? m_jumpUserEdit->text().trimmed() : QString();
        s.jumpKeyPath = (m_jumpKeyEdit != nullptr) ? m_jumpKeyEdit->text().trimmed() : QString();
        s.jumpSessionId = m_jumpSessionCombo->currentData().toString();
        s.x11Forwarding = (m_x11ForwardCheck != nullptr) ? m_x11ForwardCheck->isChecked() : false;
        s.autoReconnect = (m_autoReconnectCheck != nullptr) ? m_autoReconnectCheck->isChecked() : false;
        s.sshConnectionAttempts = m_sshAttemptsSpin->value();
        s.tunnels = m_tunnels;
        break;
    case 1:
        s.type = SessionType::Local;
        s.shellPath = m_shellEdit->text().trimmed();
        break;
    case 2:
        s.type = SessionType::Telnet;
        s.host = m_telnetHostEdit->text().trimmed();
        s.port = m_telnetPortSpin->value();
        break;
    case 3:
        s.type = SessionType::RDP;
        s.host = m_rdpHostEdit->text().trimmed();
        s.port = m_rdpPortSpin->value();
        s.user = m_rdpUserEdit->text().trimmed();
        break;
    case 4:
        s.type = SessionType::VNC;
        s.host = m_vncHostEdit->text().trimmed();
        s.port = m_vncPortSpin->value();
        break;
    case 5: {
        s.type = SessionType::Serial;
        const QString visiblePort = m_serialPortCombo->currentText().trimmed();
        const int selectedPort = m_serialPortCombo->currentIndex();
        if (selectedPort >= 0 && m_serialPortCombo->itemText(selectedPort) == visiblePort) {
            s.serialPort = m_serialPortCombo->itemData(selectedPort).toString().trimmed();
        }
        if (s.serialPort.isEmpty()) {
            s.serialPort = visiblePort;
        }
        s.baudRate = m_serialBaudCombo->currentText().toInt();
        s.serialCmd = m_serialCmdCombo->currentText();
        s.serialDataBits = m_serialDataBitsCombo->currentData().toInt();
        s.serialParity = m_serialParityCombo->currentData().toInt();
        s.serialStopBits = m_serialStopBitsCombo->currentData().toInt();
        s.serialFlowControl = m_serialFlowCombo->currentData().toInt();
        s.serialDtr = m_serialDtrCheck->isChecked();
        s.serialRts = m_serialRtsCheck->isChecked();
        break;
    }
    case 6:
        s.type = SessionType::FTP;
        s.host = m_ftpHostEdit->text().trimmed();
        s.port = m_ftpPortSpin->value();
        s.user = m_ftpUserEdit->text().trimmed();
        s.ftpTls = (m_ftpTlsCheck != nullptr) && m_ftpTlsCheck->isChecked();
        s.ftpTlsMinimumVersion = (m_ftpTlsVersionCombo != nullptr) ? m_ftpTlsVersionCombo->currentData().toInt() : 12;
        s.ftpTlsCaFile = (m_ftpTlsCaFileEdit != nullptr) ? m_ftpTlsCaFileEdit->text().trimmed() : QString();
        s.ftpTlsAllowInvalidCertificates =
            (m_ftpTlsAllowInvalidCheck != nullptr) && m_ftpTlsAllowInvalidCheck->isChecked();
        break;
    default:
        break;
    }

    // Shared terminal settings
    s.scrollback = m_scrollbackSpin->value();
    if (m_fontChosen) {
        s.fontFamily = m_font.family();
        s.fontSize = m_font.pointSize();
    } else {
        s.fontFamily.clear();
        s.fontSize = 0;
    }
    s.colorScheme = m_colorSchemeCombo->currentData().toString();
    s.terminalType = m_terminalTypeEdit->text().trimmed();
    if (s.terminalType.isEmpty()) {
        s.terminalType = QStringLiteral("xterm-256color");
    }
    s.language = m_languageEdit->text().trimmed();
    s.promptPattern = m_promptPatternEdit->text().trimmed();
    s.encoding = m_encodingCombo->currentData().toString();
    s.readOnly = (m_readOnlyCheck != nullptr) && m_readOnlyCheck->isChecked();
    s.backspaceSequence = m_backspaceCombo->currentData().toString();
    s.enterSequence = m_enterCombo->currentData().toString();
    s.ciscoBreakSequence = m_ciscoBreakEdit->text().remove(' ').trimmed().toUpper();
    s.initialRows = m_initialRowsSpin->value();
    s.initialColumns = m_initialColumnsSpin->value();
    s.manufacturerProfile =
        (m_manufacturerCombo != nullptr) ? m_manufacturerCombo->currentData().toString() : QStringLiteral("generic");

    // SSH advanced options
    if (m_keepAliveSpin != nullptr) {
        s.keepAliveSeconds = m_keepAliveSpin->value();
        s.cryptCipher = m_cipherEdit->text().trimmed();
        s.kexAlgo = m_kexEdit->text().trimmed();
        s.macAlgo = m_macEdit->text().trimmed();
    }
    return s;
}

bool SessionDialog::savesSession() const {
    return m_saveSessionCheck->isChecked();
}

void SessionDialog::setSaveSession(bool save, bool editable) {
    m_saveSessionCheck->setEnabled(editable);
    m_saveSessionCheck->setChecked(save);
}

void SessionDialog::accept() {
    bool validTags = false;
    parseSessionTags(m_tagsEdit->toPlainText(), &validTags);
    if (!validTags) {
        QMessageBox::warning(this, tr("Invalid tags"),
                             tr("Enter one key:value pair per line. Repeat a key to add more values."));
        return;
    }
    const QString breakSequence = m_ciscoBreakEdit->text().remove(' ').trimmed();
    static const QRegularExpression hexBytes(QStringLiteral("^[0-9A-Fa-f]{2,64}$"));
    if (!hexBytes.match(breakSequence).hasMatch() || (breakSequence.size() % 2) != 0) {
        QMessageBox::warning(this, tr("Invalid Cisco Break sequence"),
                             tr("Enter an even number of hexadecimal digits, for example 1E."));
        m_ciscoBreakEdit->setFocus();
        return;
    }
    if (m_typeCombo->currentIndex() == 0) {
        const QString jumpPasswordKey = m_id + QStringLiteral(":jump");
        // The linked session owns its credentials; do not copy or overwrite them.
        if (m_jumpSessionCombo->currentIndex() == 0) {
            if (m_saveJumpPasswordCheck->isChecked() && !m_jumpPasswordEdit->text().isEmpty()) {
                if (!Keyring::storePassword(jumpPasswordKey, m_jumpPasswordEdit->text())) {
                    QMessageBox::warning(this, tr("SSH Authentication"), tr("Could not save the bastion password."));
                    return;
                }
            } else {
                Keyring::deletePassword(jumpPasswordKey);
            }
        }
        if (m_savePasswordCheck->isChecked()) {
            QString pwd = m_passwordEdit->text();
            if (!pwd.isEmpty()) {
                Keyring::storePassword(m_id, pwd);
            }
        } else {
            Keyring::deletePassword(m_id);
        }
        for (int i = 0; i < m_tunnels.size(); ++i) {
            const QString key = QStringLiteral("%1:socks:%2").arg(m_id).arg(i);
            if (!m_tunnels.at(i).socksPassword.isEmpty()) {
                Keyring::storePassword(key, m_tunnels.at(i).socksPassword);
            } else {
                Keyring::deletePassword(key);
            }
        }
    } else if (m_typeCombo->currentIndex() == 3) {
        if (m_rdpSavePasswordCheck->isChecked() && !m_rdpPasswordEdit->text().isEmpty()) {
            Keyring::storePassword(m_id, m_rdpPasswordEdit->text());
        } else {
            Keyring::deletePassword(m_id);
        }
    } else if (m_typeCombo->currentIndex() == 4) {
        QString pwd = (m_vncPasswordEdit != nullptr) ? m_vncPasswordEdit->text() : QString();
        if (!pwd.isEmpty()) {
            Keyring::storePassword(m_id, pwd);
        } else {
            Keyring::deletePassword(m_id);
        }
    } else if (m_typeCombo->currentIndex() == 6) {
        QString pwd = (m_ftpPasswordEdit != nullptr) ? m_ftpPasswordEdit->text() : QString();
        if (!pwd.isEmpty()) {
            Keyring::storePassword(m_id, pwd);
        } else {
            Keyring::deletePassword(m_id);
        }
    }
    if (m_saveSessionCheck->isChecked()) {
        auto sessions = SessionManager::loadSessions();
        const Session session = getSession();
        bool found = false;
        for (Session& saved : sessions) {
            if (saved.id == session.id) {
                saved = session;
                found = true;
                break;
            }
        }
        if (!found) {
            sessions.append(session);
        }
        SessionManager::saveSessions(sessions);
    }
    QDialog::accept();
}

void SessionDialog::chooseSessionGroup() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Choose session group"));
    dialog.resize(440, 360);
    auto* layout = new QVBoxLayout(&dialog);
    auto* tree = new QTreeWidget(&dialog);
    tree->setObjectName("sessionGroupTree");
    tree->setHeaderHidden(true);
    layout->addWidget(tree);

    QMap<QString, QTreeWidgetItem*> items;
    std::function<QTreeWidgetItem*(const QString&)> addGroup = [&](const QString& path) -> QTreeWidgetItem* {
        if (path.isEmpty()) {
            return nullptr;
        }
        if (auto* item = items.value(path)) {
            return item;
        }
        const int slash = path.lastIndexOf('/');
        auto* parent = slash >= 0 ? addGroup(path.left(slash)) : nullptr;
        auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
        item->setText(0, path.mid(slash + 1));
        item->setIcon(0, QIcon(":/icons/folder.svg"));
        item->setData(0, Qt::UserRole, path);
        items.insert(path, item);
        return item;
    };

    for (const auto& group : QSettings().value("sessions/groups").toStringList()) {
        addGroup(group);
    }
    for (const auto& session : SessionManager::loadSessions()) {
        addGroup(session.group);
    }
    tree->sortItems(0, Qt::AscendingOrder);
    tree->expandAll();
    tree->setCurrentItem(items.value(m_groupEdit->text().trimmed()));

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* choose = buttons->button(QDialogButtonBox::Ok);
    auto* add = buttons->addButton(tr("New group"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    choose->setEnabled(tree->currentItem() != nullptr);
    connect(tree, &QTreeWidget::currentItemChanged, &dialog,
            [choose](QTreeWidgetItem* item) { choose->setEnabled(item != nullptr); });
    connect(tree, &QTreeWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(add, &QPushButton::clicked, &dialog, [&] {
        bool accepted = false;
        const auto* selected = tree->currentItem();
        const QString prefix = selected ? selected->data(0, Qt::UserRole).toString() + '/' : QString();
        const QString path =
            QInputDialog::getText(&dialog, tr("New group"), tr("Group path:"), QLineEdit::Normal, prefix, &accepted)
                .trimmed();
        if (!accepted) {
            return;
        }
        QStringList parts;
        for (const auto& part : path.split('/', Qt::SkipEmptyParts)) {
            if (!part.trimmed().isEmpty()) {
                parts.append(part.trimmed());
            }
        }
        if (auto* item = addGroup(parts.join('/'))) {
            tree->expandAll();
            tree->setCurrentItem(item);
        }
    });
    if (dialog.exec() == QDialog::Accepted && tree->currentItem()) {
        m_groupEdit->setText(tree->currentItem()->data(0, Qt::UserRole).toString());
    }
}
