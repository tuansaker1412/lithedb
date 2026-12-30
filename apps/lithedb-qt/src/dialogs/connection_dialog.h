#pragma once

#include <QDialog>
#include <QJsonObject>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;

/// Creates a connection, or edits `initial` when it has an id.
class ConnectionDialog : public QDialog
{
    Q_OBJECT

public:
    ConnectionDialog(const QJsonObject& initial, const QStringList& folders, QWidget* parent = nullptr);

    /// The saved connection as the bridge describes it. `reconnect` tells whether open
    /// connections were closed because the settings changed.
    QJsonObject saved() const;
    void reject() override;

    /// Shows the key of an SSH server that is not known yet and asks whether to trust it.
    static bool confirm_host_key(QWidget* parent, const QJsonObject& hostKey);

private:
    QWidget* build_general_page();
    QWidget* build_ssh_page();
    QWidget* build_ssl_page();
    QLineEdit* add_file_field(QFormLayout* form, const QString& caption, const QString& path);
    void update_fields();
    void show_message(const QString& message, const QString& tone = QString());
    bool is_sqlite() const;
    /// Returns an empty object after pointing at the field that needs attention.
    QJsonObject settings();
    void test(const QString& trustedFingerprint = QString());
    void save();
    void set_pending(bool pending, const QString& message = QString());

    QJsonObject initial_;
    QJsonObject saved_;
    bool pending_ = false;

    QTabWidget* tabs_ = nullptr;
    QFormLayout* general_form_ = nullptr;
    QLineEdit* name_edit_ = nullptr;
    QComboBox* folder_combo_ = nullptr;
    QComboBox* color_combo_ = nullptr;
    QComboBox* driver_combo_ = nullptr;
    QLineEdit* host_edit_ = nullptr;
    QSpinBox* port_spin_ = nullptr;
    QLineEdit* username_edit_ = nullptr;
    QLineEdit* password_edit_ = nullptr;
    QLabel* database_label_ = nullptr;
    QLineEdit* database_edit_ = nullptr;
    QPushButton* database_browse_ = nullptr;
    QCheckBox* read_only_check_ = nullptr;

    QCheckBox* ssh_check_ = nullptr;
    QWidget* ssh_fields_ = nullptr;
    QFormLayout* ssh_form_ = nullptr;
    QComboBox* ssh_host_combo_ = nullptr;
    QSpinBox* ssh_port_spin_ = nullptr;
    QLineEdit* ssh_username_edit_ = nullptr;
    QComboBox* ssh_auth_combo_ = nullptr;
    QWidget* ssh_key_row_ = nullptr;
    QLineEdit* ssh_key_edit_ = nullptr;
    QLabel* ssh_secret_label_ = nullptr;
    QLineEdit* ssh_secret_edit_ = nullptr;

    QComboBox* ssl_mode_combo_ = nullptr;
    QWidget* ssl_files_ = nullptr;
    QLineEdit* ssl_ca_edit_ = nullptr;
    QLineEdit* ssl_certificate_edit_ = nullptr;
    QLineEdit* ssl_key_edit_ = nullptr;
    QLabel* ssl_note_ = nullptr;

    QLabel* message_label_ = nullptr;
    QPushButton* test_button_ = nullptr;
    QPushButton* save_button_ = nullptr;
};
