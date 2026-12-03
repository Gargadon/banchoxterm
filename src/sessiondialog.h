#pragma once
#include <QDialog>
#include "session.h"

class QComboBox;
class QLineEdit;
class QSpinBox;
class QStackedWidget;
class QCheckBox;
class QTableWidget;
class QPushButton;
class QLabel;
class QFont;
class QPlainTextEdit;

class SessionDialog : public QDialog {
    Q_OBJECT
public:
    explicit SessionDialog(QWidget* parent = nullptr);
    explicit SessionDialog(const Session& session, QWidget* parent = nullptr);

    Session getSession() const;
    void accept() override;
    void setSaveSession(bool save, bool editable = true);
    bool savesSession() const;

private:
    void setupUi();
    void loadSession(const Session& session);

    QLineEdit* m_nameEdit;
    QLineEdit* m_groupEdit;
    void chooseSessionGroup();
    QPlainTextEdit* m_tagsEdit;
    QPlainTextEdit* m_notesEdit;
    QCheckBox* m_saveSessionCheck;
    bool m_favorite = false;
    QComboBox* m_typeCombo;
    QStackedWidget* m_stackedWidget;
    QWidget* m_terminalSettingsWidget = nullptr;

    // Shared terminal settings (SSH / Local / Telnet / Serial)
    QSpinBox* m_scrollbackSpin = nullptr;
    QLabel* m_fontLabel = nullptr;
    QFont m_font;
    bool m_fontChosen = false;
    QComboBox* m_colorSchemeCombo = nullptr;
    QLineEdit* m_terminalTypeEdit = nullptr;
    QComboBox* m_manufacturerCombo = nullptr;
    QLineEdit* m_languageEdit = nullptr;
    QLineEdit* m_promptPatternEdit = nullptr;
    QComboBox* m_encodingCombo = nullptr;
    QComboBox* m_backspaceCombo = nullptr;
    QComboBox* m_enterCombo = nullptr;
    QLineEdit* m_ciscoBreakEdit = nullptr;
    QSpinBox* m_initialRowsSpin = nullptr;
    QSpinBox* m_initialColumnsSpin = nullptr;

    // SSH advanced
    QSpinBox* m_keepAliveSpin = nullptr;
    QLineEdit* m_cipherEdit = nullptr;
    QLineEdit* m_kexEdit = nullptr;
    QLineEdit* m_macEdit = nullptr;

    // SSH
    QLineEdit* m_hostEdit;
    QSpinBox* m_portSpin;
    QLineEdit* m_userEdit;
    QLineEdit* m_passwordEdit;
    QCheckBox* m_savePasswordCheck;
    QCheckBox* m_x11ForwardCheck = nullptr;
    QCheckBox* m_autoReconnectCheck = nullptr;
    QSpinBox* m_sshAttemptsSpin = nullptr;
    QCheckBox* m_readOnlyCheck = nullptr;
    QLineEdit* m_keyEdit;
    QLineEdit* m_jumpHostEdit = nullptr;
    QComboBox* m_jumpSessionCombo = nullptr;
    QSpinBox* m_jumpPortSpin = nullptr;
    QLineEdit* m_jumpUserEdit = nullptr;
    QLineEdit* m_jumpKeyEdit = nullptr;
    QLineEdit* m_jumpPasswordEdit = nullptr;
    QCheckBox* m_saveJumpPasswordCheck = nullptr;

    // Local
    QLineEdit* m_shellEdit;

    // Telnet
    QLineEdit* m_telnetHostEdit;
    QSpinBox* m_telnetPortSpin;

    // RDP
    QLineEdit* m_rdpHostEdit;
    QSpinBox* m_rdpPortSpin;
    QLineEdit* m_rdpUserEdit;
    QLineEdit* m_rdpPasswordEdit;
    QCheckBox* m_rdpSavePasswordCheck;

    // VNC
    QLineEdit* m_vncHostEdit;
    QSpinBox* m_vncPortSpin;
    QLineEdit* m_vncPasswordEdit = nullptr;

    // Serial
    QComboBox* m_serialPortCombo;
    QComboBox* m_serialBaudCombo;
    QComboBox* m_serialCmdCombo;
    QComboBox* m_serialDataBitsCombo;
    QComboBox* m_serialParityCombo;
    QComboBox* m_serialStopBitsCombo;
    QComboBox* m_serialFlowCombo;
    QCheckBox* m_serialDtrCheck;
    QCheckBox* m_serialRtsCheck;

    // FTP
    QLineEdit* m_ftpHostEdit = nullptr;
    QSpinBox* m_ftpPortSpin = nullptr;
    QLineEdit* m_ftpUserEdit = nullptr;
    QLineEdit* m_ftpPasswordEdit = nullptr;
    QCheckBox* m_ftpTlsCheck = nullptr;
    QComboBox* m_ftpTlsVersionCombo = nullptr;
    QLineEdit* m_ftpTlsCaFileEdit = nullptr;
    QCheckBox* m_ftpTlsAllowInvalidCheck = nullptr;

    // Tunnels
    QTableWidget* m_tunnelsTable;
    QPushButton* m_addTunnelBtn;
    QPushButton* m_deleteTunnelBtn;
    QList<TunnelConfig> m_tunnels;

    QString m_id;
};
