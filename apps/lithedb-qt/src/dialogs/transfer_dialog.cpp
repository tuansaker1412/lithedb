#include "transfer_dialog.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>

TransferDialog::TransferDialog(
    const lith_models::TableTarget& target, const QString& title, const QString& startText, QWidget* parent)
    : QDialog(parent)
    , target_(target)
{
    setWindowTitle(title);
    setModal(true);
    setMinimumWidth(560);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);

    auto* titleLabel = new QLabel(title, this);
    titleLabel->setObjectName("windowTitle");
    layout->addWidget(titleLabel);
    QStringList parts{target.database, target.schema, target.table};
    parts.removeAll(QString());
    auto* pathLabel = new QLabel(parts.join(" / "), this);
    pathLabel->setObjectName("dimCaption");
    pathLabel->setTextFormat(Qt::PlainText);
    layout->addWidget(pathLabel);

    body_ = new QWidget(this);
    content_ = new QVBoxLayout(body_);
    content_->setContentsMargins(0, 0, 0, 0);
    content_->setSpacing(12);
    form_ = new QFormLayout;
    content_->addLayout(form_);
    layout->addWidget(body_, 1);

    auto* fileRow = new QHBoxLayout;
    path_edit_ = new QLineEdit(body_);
    path_edit_->setAccessibleName(tr("File"));
    auto* browse = new QPushButton(tr("Browse..."), body_);
    browse->setObjectName("pillButton");
    browse->setAutoDefault(false);
    fileRow->addWidget(path_edit_, 1);
    fileRow->addWidget(browse);
    form_->addRow(tr("File"), fileRow);

    error_label_ = new QLabel(this);
    error_label_->setObjectName("dangerBanner");
    error_label_->setAccessibleName(tr("Error"));
    error_label_->setTextFormat(Qt::PlainText);
    error_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error_label_->setWordWrap(true);
    error_label_->hide();
    layout->addWidget(error_label_);

    auto* actions = new QHBoxLayout;
    status_label_ = new QLabel(this);
    status_label_->setObjectName("dimCaption");
    close_button_ = new QPushButton(tr("Cancel"), this);
    close_button_->setObjectName("pillButton");
    close_button_->setAutoDefault(false);
    start_button_ = new QPushButton(startText, this);
    start_button_->setObjectName("accentPillButton");
    start_button_->setDefault(true);
    actions->addWidget(status_label_, 1);
    actions->addWidget(close_button_);
    actions->addWidget(start_button_);
    layout->addLayout(actions);

    connect(browse, &QPushButton::clicked, this, [this]() {
        const auto chosen = choose_file();
        if (!chosen.isEmpty()) {
            set_path(chosen);
        }
    });
    connect(path_edit_, &QLineEdit::textChanged, this, &TransferDialog::update_buttons);
    connect(path_edit_, &QLineEdit::editingFinished, this, [this]() { file_changed(); });
    connect(close_button_, &QPushButton::clicked, this, &TransferDialog::reject);
    connect(start_button_, &QPushButton::clicked, this, [this]() {
        show_error({});
        if (confirm_start()) {
            emit startRequested();
        }
    });
    update_buttons();
}

const lith_models::TableTarget& TransferDialog::target() const { return target_; }

bool TransferDialog::confirm_start() { return true; }

QString TransferDialog::path() const { return path_edit_->text().trimmed(); }

void TransferDialog::set_path(const QString& path)
{
    path_edit_->setText(path);
    file_changed();
}

QComboBox* TransferDialog::make_delimiter_combo()
{
    auto* combo = new QComboBox(this);
    combo->addItem(tr("Comma"), ",");
    combo->addItem(tr("Semicolon"), ";");
    combo->addItem(tr("Tab"), "\t");
    combo->addItem(tr("Vertical bar"), "|");
    return combo;
}

void TransferDialog::set_ready(bool ready)
{
    ready_ = ready;
    update_buttons();
}

void TransferDialog::update_buttons()
{
    start_button_->setEnabled(!running_ && ready_ && !path().isEmpty());
}

void TransferDialog::show_error(const QString& error)
{
    error_label_->setText(error);
    error_label_->setVisible(!error.isEmpty());
}

void TransferDialog::show_progress(qint64 rows)
{
    if (running_ && close_button_->isEnabled()) {
        status_label_->setText(tr("%1 rows...").arg(QLocale().toString(rows)));
    }
}

void TransferDialog::set_running(bool running)
{
    running_ = running;
    body_->setEnabled(!running);
    close_button_->setEnabled(true);
    close_button_->setText(running ? tr("Stop") : tr("Cancel"));
    status_label_->setText(running ? tr("Starting...") : QString());
    update_buttons();
}

void TransferDialog::reject()
{
    if (running_) {
        close_button_->setEnabled(false);
        status_label_->setText(tr("Stopping..."));
        emit stopRequested();
        return;
    }
    QDialog::reject();
}
