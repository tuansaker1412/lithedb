#include "connection_dialog.h"

#include "../bridge_client.h"
#include "../theme.h"
#include "../ui_helpers.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QUuid>
#include <QVBoxLayout>

namespace {

int default_port(const QString& driver)
{
    return driver == "MySQL" ? 3306 : 5432;
}

QLabel* make_note(const QString& text, QWidget* parent)
{
    auto* note = new QLabel(text, parent);
    note->setObjectName("dimCaption");
    note->setWordWrap(true);
    return note;
}

void select_data(QComboBox* combo, const QString& value)
{
    combo->setCurrentIndex(std::max(0, combo->findData(value)));
}

} // namespace

ConnectionDialog::ConnectionDialog(const QJsonObject& initial, const QStringList& folders, QWidget* parent)
    : QDialog(parent)
    , initial_(initial)
{
    const bool isEdit = initial.contains("id");
    const auto title = isEdit ? tr("Edit Connection") : tr("New Connection");
    setWindowTitle(title);
    setModal(true);
    resize(640, 640);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);
    auto* titleLabel = new QLabel(title, this);
    titleLabel->setObjectName("windowTitle");
    layout->addWidget(titleLabel);

    tabs_ = new QTabWidget(this);
    tabs_->tabBar()->setDrawBase(false);
    tabs_->addTab(build_general_page(), tr("General"));
    tabs_->addTab(build_ssh_page(), tr("SSH Tunnel"));
    tabs_->addTab(build_ssl_page(), tr("SSL"));
    layout->addWidget(tabs_, 1);
    folder_combo_->addItem(QString());
    folder_combo_->addItems(folders);
    folder_combo_->setCurrentText(initial.value("options").toObject().value("folder").toString());

    message_label_ = new QLabel(this);
    message_label_->setObjectName("dimCaption");
    message_label_->setAccessibleName(tr("Connection status"));
    message_label_->setTextFormat(Qt::PlainText);
    message_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    message_label_->setWordWrap(true);
    layout->addWidget(message_label_);

    auto* actions = new QHBoxLayout;
    test_button_ = new QPushButton(tr("Test"), this);
    test_button_->setAccessibleName(tr("Test connection"));
    test_button_->setAutoDefault(false);
    auto* cancel = new QPushButton(tr("Cancel"), this);
    cancel->setAutoDefault(false);
    save_button_ = new QPushButton(tr("Save"), this);
    save_button_->setObjectName("primaryButton");
    save_button_->setAccessibleName(tr("Save connection"));
    save_button_->setDefault(true);
    actions->addWidget(test_button_);
    actions->addStretch(1);
    actions->addWidget(cancel);
    actions->addWidget(save_button_);
    layout->addLayout(actions);

    connect(test_button_, &QPushButton::clicked, this, [this]() {
        if (pending_) {
            BridgeClient::instance()->send_command("cancel-connect", {objectName()}, nullptr);
        } else {
            test();
        }
    });
    connect(cancel, &QPushButton::clicked, this, &ConnectionDialog::reject);
    connect(save_button_, &QPushButton::clicked, this, &ConnectionDialog::save);
    // Names the running test, so it can be cancelled.
    setObjectName("test-" + QUuid::createUuid().toString(QUuid::WithoutBraces));

    BridgeClient::instance()->send_command("list-ssh-hosts", {},
        [page = QPointer<ConnectionDialog>(this)](const QJsonObject& response) {
            if (!page) {
                return;
            }
            const auto current = page->ssh_host_combo_->currentText();
            for (const auto& host : response.value("data").toArray()) {
                page->ssh_host_combo_->addItem(host.toString());
            }
            page->ssh_host_combo_->setCurrentText(current);
        });
    update_fields();
    name_edit_->setFocus();
}

QWidget* ConnectionDialog::build_general_page()
{
    const auto options = initial_.value("options").toObject();
    const bool isEdit = initial_.contains("id");
    auto* page = new QWidget(this);
    general_form_ = new QFormLayout(page);
    general_form_->setContentsMargins(6, 12, 6, 6);
    general_form_->setVerticalSpacing(10);

    name_edit_ = new QLineEdit(initial_.value("name").toString(), page);
    name_edit_->setPlaceholderText(tr("Production PostgreSQL"));
    driver_combo_ = new QComboBox(page);
    driver_combo_->addItems({"PostgreSQL", "MySQL", "SQLite"});
    driver_combo_->setCurrentText(initial_.value("driver").toString("PostgreSQL"));
    host_edit_ = new QLineEdit(initial_.value("host").toString(), page);
    host_edit_->setPlaceholderText("localhost");
    port_spin_ = new QSpinBox(page);
    port_spin_->setRange(1, 65535);
    port_spin_->setValue(initial_.value("port").toInt(default_port(driver_combo_->currentText())));
    username_edit_ = new QLineEdit(initial_.value("username").toString(), page);
    password_edit_ = new QLineEdit(page);
    password_edit_->setEchoMode(QLineEdit::Password);
    password_edit_->setPlaceholderText(
        isEdit ? tr("Leave empty to keep the current password") : tr("Stored in the system keyring"));
    database_edit_ = new QLineEdit(initial_.value("database").toString(), page);
    database_browse_ = new QPushButton(tr("Browse..."), page);
    database_browse_->setAutoDefault(false);
    auto* databaseRow = new QWidget(page);
    auto* databaseLayout = new QHBoxLayout(databaseRow);
    databaseLayout->setContentsMargins(0, 0, 0, 0);
    databaseLayout->addWidget(database_edit_, 1);
    databaseLayout->addWidget(database_browse_);
    database_label_ = new QLabel(page);
    read_only_check_ = new QCheckBox(tr("Read-only: refuse every change"), page);
    read_only_check_->setChecked(options.value("read_only").toBool());
    read_only_check_->setToolTip(
        tr("Protects against accidents. For real protection use a database account without write access."));
    folder_combo_ = new QComboBox(page);
    folder_combo_->setEditable(true);
    folder_combo_->setInsertPolicy(QComboBox::NoInsert);
    folder_combo_->lineEdit()->setPlaceholderText(tr("No folder"));
    color_combo_ = new QComboBox(page);
    color_combo_->addItem(tr("None"), QString());
    for (const auto& color : lith_theme::connection_colors()) {
        color_combo_->addItem(
            lith_theme::connection_mark(color), color.at(0).toUpper() + color.mid(1), color);
    }
    select_data(color_combo_, options.value("color").toString());

    const auto add = [this](const QString& caption, QWidget* field, QWidget* named) {
        named->setAccessibleName(caption);
        general_form_->addRow(caption, field);
    };
    add(tr("Name"), name_edit_, name_edit_);
    add(tr("Driver"), driver_combo_, driver_combo_);
    add(tr("Host"), host_edit_, host_edit_);
    add(tr("Port"), port_spin_, port_spin_);
    add(tr("Username"), username_edit_, username_edit_);
    add(tr("Password"), password_edit_, password_edit_);
    general_form_->addRow(database_label_, databaseRow);
    database_edit_->setAccessibleName(tr("Database"));
    general_form_->addRow(QString(), read_only_check_);
    add(tr("Folder"), folder_combo_, folder_combo_);
    add(tr("Color"), color_combo_, color_combo_);

    connect(driver_combo_, &QComboBox::currentTextChanged, this, [this](const QString& driver) {
        if (driver != "SQLite" && (port_spin_->value() == 5432 || port_spin_->value() == 3306 || port_spin_->value() == 1)) {
            port_spin_->setValue(default_port(driver));
        }
        update_fields();
    });
    connect(database_browse_, &QPushButton::clicked, this, [this]() {
        const auto path = QFileDialog::getOpenFileName(this, tr("Choose SQLite Database"), database_edit_->text(),
            tr("SQLite Files (*.db *.sqlite *.sqlite3);;All Files (*)"));
        if (!path.isEmpty()) {
            database_edit_->setText(path);
        }
    });
    return page;
}

QLineEdit* ConnectionDialog::add_file_field(QFormLayout* form, const QString& caption, const QString& path)
{
    auto* row = new QWidget(form->parentWidget());
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* edit = new QLineEdit(path, row);
    edit->setAccessibleName(caption);
    auto* browse = new QPushButton(tr("Browse..."), row);
    browse->setAutoDefault(false);
    browse->setAccessibleName(tr("Browse for %1").arg(caption));
    layout->addWidget(edit, 1);
    layout->addWidget(browse);
    form->addRow(caption, row);
    connect(browse, &QPushButton::clicked, this, [this, edit, caption]() {
        const auto chosen = QFileDialog::getOpenFileName(this, caption, edit->text());
        if (!chosen.isEmpty()) {
            edit->setText(chosen);
        }
    });
    return edit;
}

QWidget* ConnectionDialog::build_ssh_page()
{
    const auto ssh = initial_.value("options").toObject().value("ssh").toObject();
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 12, 6, 6);
    layout->setSpacing(10);
    ssh_check_ = new QCheckBox(tr("Connect through an SSH server"), page);
    ssh_check_->setChecked(!ssh.isEmpty());
    layout->addWidget(ssh_check_);
    ssh_fields_ = new QWidget(page);
    ssh_form_ = new QFormLayout(ssh_fields_);
    ssh_form_->setContentsMargins(0, 0, 0, 0);
    ssh_form_->setVerticalSpacing(10);
    layout->addWidget(ssh_fields_);
    layout->addStretch(1);

    ssh_host_combo_ = new QComboBox(ssh_fields_);
    ssh_host_combo_->setEditable(true);
    ssh_host_combo_->setInsertPolicy(QComboBox::NoInsert);
    ssh_host_combo_->setAccessibleName(tr("SSH host"));
    ssh_host_combo_->lineEdit()->setPlaceholderText(tr("Host name, or a name from ~/.ssh/config"));
    ssh_host_combo_->setCurrentText(ssh.value("host").toString());
    ssh_port_spin_ = new QSpinBox(ssh_fields_);
    ssh_port_spin_->setRange(0, 65535);
    ssh_port_spin_->setSpecialValueText(tr("Default"));
    ssh_port_spin_->setValue(ssh.value("port").toInt());
    ssh_port_spin_->setAccessibleName(tr("SSH port"));
    ssh_username_edit_ = new QLineEdit(ssh.value("username").toString(), ssh_fields_);
    ssh_username_edit_->setPlaceholderText(tr("From the SSH configuration"));
    ssh_username_edit_->setAccessibleName(tr("SSH username"));
    ssh_auth_combo_ = new QComboBox(ssh_fields_);
    ssh_auth_combo_->addItem(tr("SSH agent and default keys"), "default");
    ssh_auth_combo_->addItem(tr("Private key file"), "key");
    ssh_auth_combo_->addItem(tr("Password"), "password");
    ssh_auth_combo_->setAccessibleName(tr("SSH login"));
    select_data(ssh_auth_combo_, ssh.value("auth").toString("default"));
    ssh_form_->addRow(tr("Host"), ssh_host_combo_);
    ssh_form_->addRow(tr("Port"), ssh_port_spin_);
    ssh_form_->addRow(tr("Username"), ssh_username_edit_);
    ssh_form_->addRow(tr("Login"), ssh_auth_combo_);
    ssh_key_edit_ = add_file_field(ssh_form_, tr("Private key"), ssh.value("key_file").toString());
    ssh_key_row_ = ssh_key_edit_->parentWidget();
    ssh_secret_label_ = new QLabel(ssh_fields_);
    ssh_secret_edit_ = new QLineEdit(ssh_fields_);
    ssh_secret_edit_->setEchoMode(QLineEdit::Password);
    ssh_secret_edit_->setAccessibleName(tr("SSH password or key passphrase"));
    ssh_secret_edit_->setPlaceholderText(
        ssh.isEmpty() ? tr("Stored in the system keyring") : tr("Leave empty to keep the current one"));
    ssh_form_->addRow(ssh_secret_label_, ssh_secret_edit_);
    ssh_form_->addRow(make_note(
        tr("The host on the General page is looked up from the SSH server. Use localhost when the database runs on "
           "that server. The ssh program of your system is used, with its keys and known hosts."),
        ssh_fields_));

    connect(ssh_check_, &QCheckBox::toggled, this, &ConnectionDialog::update_fields);
    connect(ssh_auth_combo_, &QComboBox::currentIndexChanged, this, &ConnectionDialog::update_fields);
    return page;
}

QWidget* ConnectionDialog::build_ssl_page()
{
    const auto options = initial_.value("options").toObject();
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(6, 12, 6, 6);
    layout->setSpacing(10);
    auto* modeForm = new QFormLayout;
    ssl_mode_combo_ = new QComboBox(page);
    ssl_mode_combo_->addItem(tr("Off"), "disable");
    ssl_mode_combo_->addItem(tr("Encrypt without checking the server"), "require");
    ssl_mode_combo_->addItem(tr("Check the certificate authority"), "verify_ca");
    ssl_mode_combo_->addItem(tr("Check the authority and the host name"), "verify_full");
    ssl_mode_combo_->setAccessibleName(tr("SSL mode"));
    const auto older = initial_.value("ssl").toBool() ? "require" : "disable";
    select_data(ssl_mode_combo_, options.value("ssl_mode").toString(older));
    modeForm->addRow(tr("Mode"), ssl_mode_combo_);
    layout->addLayout(modeForm);
    ssl_note_ = make_note(QString(), page);
    layout->addWidget(ssl_note_);
    ssl_files_ = new QWidget(page);
    auto* files = new QFormLayout(ssl_files_);
    files->setContentsMargins(0, 0, 0, 0);
    files->setVerticalSpacing(10);
    ssl_ca_edit_ = add_file_field(files, tr("CA certificate"), options.value("ssl_ca_file").toString());
    ssl_ca_edit_->setPlaceholderText(tr("Authorities of the system"));
    ssl_certificate_edit_ =
        add_file_field(files, tr("Client certificate"), options.value("ssl_certificate_file").toString());
    ssl_certificate_edit_->setPlaceholderText(tr("Only if the server asks for one"));
    ssl_key_edit_ = add_file_field(files, tr("Client key"), options.value("ssl_key_file").toString());
    layout->addWidget(ssl_files_);
    layout->addStretch(1);
    connect(ssl_mode_combo_, &QComboBox::currentIndexChanged, this, &ConnectionDialog::update_fields);
    return page;
}

bool ConnectionDialog::is_sqlite() const
{
    return driver_combo_->currentText() == "SQLite";
}

void ConnectionDialog::update_fields()
{
    // The pages are built one after the other and update the fields of all of them.
    if (!ssl_note_) {
        return;
    }
    const bool sqlite = is_sqlite();
    for (QWidget* field : QList<QWidget*>{host_edit_, port_spin_, username_edit_, password_edit_}) {
        general_form_->setRowVisible(field, !sqlite);
    }
    database_browse_->setVisible(sqlite);
    database_label_->setText(sqlite ? tr("SQLite file") : tr("Database"));
    database_edit_->setPlaceholderText(
        sqlite ? tr("Choose a .db or .sqlite file") : tr("Leave empty to browse all databases"));
    username_edit_->setPlaceholderText(driver_combo_->currentText() == "MySQL" ? "root" : "postgres");
    tabs_->setTabEnabled(1, !sqlite);
    tabs_->setTabEnabled(2, !sqlite);

    const bool ssh = ssh_check_->isChecked();
    const auto auth = ssh_auth_combo_->currentData().toString();
    ssh_fields_->setEnabled(ssh);
    ssh_form_->setRowVisible(ssh_key_row_, auth == "key");
    ssh_form_->setRowVisible(ssh_secret_edit_, auth != "default");
    ssh_secret_label_->setText(auth == "password" ? tr("Password") : tr("Passphrase"));

    const auto mode = ssl_mode_combo_->currentData().toString();
    ssl_files_->setEnabled(mode != "disable");
    ssl_note_->setText(mode == "disable" ? tr("Data and passwords are sent unencrypted, unless an SSH tunnel is used.")
            : mode == "require"
            ? tr("Nobody can read along, but the app does not notice when another server answers.")
            : mode == "verify_full" && ssh
            ? tr("Not possible through an SSH tunnel. Check only the certificate authority instead.")
            : tr("The connection fails when the certificate of the server cannot be verified."));
}

void ConnectionDialog::show_message(const QString& message, const QString& tone)
{
    message_label_->setText(message);
    message_label_->setProperty("statusTone", tone);
    lith_ui::set_role(message_label_, message_label_->objectName());
}

QJsonObject ConnectionDialog::settings()
{
    const auto complain = [this](int tab, QWidget* field, const QString& message) {
        tabs_->setCurrentIndex(tab);
        field->setFocus();
        show_message(message, "error");
        return QJsonObject();
    };
    const bool sqlite = is_sqlite();
    const auto text = [](const QLineEdit* edit) { return edit->text().trimmed(); };
    if (text(name_edit_).isEmpty()) {
        return complain(0, name_edit_, tr("Name is required."));
    }
    if (sqlite && text(database_edit_).isEmpty()) {
        return complain(0, database_edit_, tr("Choose a SQLite database file."));
    }
    if (!sqlite && text(host_edit_).isEmpty()) {
        return complain(0, host_edit_, tr("Host is required."));
    }
    if (!sqlite && text(username_edit_).isEmpty()) {
        return complain(0, username_edit_, tr("Username is required."));
    }
    const bool ssh = !sqlite && ssh_check_->isChecked();
    const auto auth = ssh_auth_combo_->currentData().toString();
    if (ssh && ssh_host_combo_->currentText().trimmed().isEmpty()) {
        return complain(1, ssh_host_combo_, tr("Enter the host of the SSH server."));
    }
    if (ssh && auth == "key" && text(ssh_key_edit_).isEmpty()) {
        return complain(1, ssh_key_edit_, tr("Choose the private key for the SSH server."));
    }

    QJsonObject options{
        {"read_only", read_only_check_->isChecked()},
        {"color", color_combo_->currentData().toString()},
        {"folder", folder_combo_->currentText().trimmed()},
    };
    const auto mode = sqlite ? QString("disable") : ssl_mode_combo_->currentData().toString();
    options.insert("ssl_mode", mode);
    if (mode != "disable") {
        options.insert("ssl_ca_file", text(ssl_ca_edit_));
        options.insert("ssl_certificate_file", text(ssl_certificate_edit_));
        options.insert("ssl_key_file", text(ssl_key_edit_));
    }
    if (ssh) {
        options.insert("ssh", QJsonObject{
            {"host", ssh_host_combo_->currentText().trimmed()},
            {"port", ssh_port_spin_->value()},
            {"username", text(ssh_username_edit_)},
            {"auth", auth},
            {"key_file", auth == "key" ? text(ssh_key_edit_) : QString()},
        });
    }
    QJsonObject result{
        {"name", text(name_edit_)},
        {"driver", driver_combo_->currentText()},
        {"host", sqlite ? QString() : text(host_edit_)},
        {"port", sqlite ? 1 : port_spin_->value()},
        {"username", sqlite ? QString() : text(username_edit_)},
        {"password", sqlite ? QString() : password_edit_->text()},
        {"database", text(database_edit_)},
        {"ssl", mode != "disable"},
        {"save_password", !password_edit_->text().isEmpty()},
        {"ssh_secret", ssh && auth != "default" ? ssh_secret_edit_->text() : QString()},
        {"options", options},
    };
    if (initial_.contains("id")) {
        result.insert("id", initial_.value("id"));
    }
    return result;
}

void ConnectionDialog::set_pending(bool pending, const QString& message)
{
    pending_ = pending;
    tabs_->setEnabled(!pending);
    save_button_->setEnabled(!pending);
    test_button_->setText(pending ? tr("Stop") : tr("Test"));
    show_message(message);
}

void ConnectionDialog::test(const QString& trustedFingerprint)
{
    const auto input = settings();
    if (input.isEmpty()) {
        return;
    }
    set_pending(true, tr("Testing connection..."));
    const auto json = QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact));
    BridgeClient::instance()->send_command("test-connection", {json, objectName(), trustedFingerprint},
        [page = QPointer<ConnectionDialog>(this)](const QJsonObject& response) {
            if (!page) {
                return;
            }
            const auto error = response.value("error").toString();
            page->set_pending(false);
            if (response.contains("error")) {
                page->show_message(error, "error");
            } else {
                page->show_message(tr("Connection successful."), "success");
            }
            const auto hostKey = response.value("host_key").toObject();
            if (!hostKey.isEmpty() && confirm_host_key(page, hostKey) && page) {
                page->test(hostKey.value("fingerprint").toString());
            }
        });
}

void ConnectionDialog::save()
{
    const auto input = settings();
    if (input.isEmpty()) {
        return;
    }
    set_pending(true, tr("Saving connection..."));
    test_button_->setEnabled(false);
    const auto json = QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact));
    BridgeClient::instance()->send_command("save-connection", {json},
        [page = QPointer<ConnectionDialog>(this)](const QJsonObject& response) {
            if (!page) {
                return;
            }
            page->test_button_->setEnabled(true);
            page->set_pending(false);
            page->show_message(response.value("error").toString(), "error");
            if (!response.contains("error")) {
                page->saved_ = response.value("data").toObject();
                page->accept();
            }
        });
}

QJsonObject ConnectionDialog::saved() const { return saved_; }

void ConnectionDialog::reject()
{
    if (pending_ && !test_button_->isEnabled()) {
        // Saving takes a moment and cannot be taken back.
        return;
    }
    if (pending_) {
        BridgeClient::instance()->send_command("cancel-connect", {objectName()}, nullptr);
    }
    QDialog::reject();
}

bool ConnectionDialog::confirm_host_key(QWidget* parent, const QJsonObject& hostKey)
{
    auto question = hostKey.value("prompt").toString();
    // The last line asks for a typed answer.
    question = question.left(question.lastIndexOf('\n')).trimmed();
    QMessageBox box(QMessageBox::Warning, tr("Unknown SSH Server"), question, QMessageBox::NoButton, parent);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(tr("Trust it only if this fingerprint is the one of your server. It is then added to your "
                              "known hosts."));
    auto* trust = box.addButton(tr("Trust"), QMessageBox::AcceptRole);
    box.setDefaultButton(box.addButton(QMessageBox::Cancel));
    box.exec();
    return box.clickedButton() == trust;
}
