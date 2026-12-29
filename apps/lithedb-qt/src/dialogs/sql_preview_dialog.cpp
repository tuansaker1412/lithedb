#include "sql_preview_dialog.h"

#include "../components/query/sql_editor.h"
#include "../components/query/sql_syntax_highlighter.h"

#include <QCheckBox>
#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

SqlPreviewDialog::SqlPreviewDialog(const QString& title, const QString& caption, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(title);
    setModal(true);
    resize(720, 480);

    layout_ = new QVBoxLayout(this);
    layout_->setContentsMargins(18, 18, 18, 18);
    layout_->setSpacing(12);

    auto* titleLabel = new QLabel(title, this);
    titleLabel->setObjectName("windowTitle");
    layout_->addWidget(titleLabel);
    auto* captionLabel = new QLabel(caption, this);
    captionLabel->setObjectName("dimCaption");
    captionLabel->setTextFormat(Qt::PlainText);
    captionLabel->setWordWrap(true);
    layout_->addWidget(captionLabel);

    const auto banner = [this](const QString& name) {
        auto* label = new QLabel(this);
        label->setObjectName("dangerBanner");
        label->setAccessibleName(name);
        label->setTextFormat(Qt::PlainText);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(true);
        label->hide();
        layout_->addWidget(label);
        return label;
    };
    warning_label_ = banner(tr("Warning"));

    editor_ = new SqlEditor(this);
    editor_->setObjectName("sqlEditor");
    editor_->setReadOnly(true);
    editor_->setAccessibleName(tr("SQL statements"));
    new SqlSyntaxHighlighter(editor_->document());
    layout_->addWidget(editor_, 1);
    error_label_ = banner(tr("Error"));

    auto* actions = new QHBoxLayout;
    actions->setSpacing(8);
    auto* copy = new QPushButton(tr("Copy"), this);
    copy->setObjectName("pillButton");
    copy->setAccessibleName(tr("Copy SQL"));
    edit_button_ = new QPushButton(tr("Open in SQL Editor"), this);
    edit_button_->setObjectName("pillButton");
    status_label_ = new QLabel(this);
    status_label_->setObjectName("dimCaption");
    close_button_ = new QPushButton(tr("Close"), this);
    close_button_->setObjectName("pillButton");
    run_button_ = new QPushButton(this);
    run_button_->hide();
    for (auto* button : {copy, edit_button_, close_button_, run_button_}) {
        button->setAutoDefault(false);
    }
    actions->addWidget(copy);
    actions->addWidget(edit_button_);
    actions->addWidget(status_label_, 1);
    actions->addWidget(close_button_);
    actions->addWidget(run_button_);
    layout_->addLayout(actions);

    connect(copy, &QPushButton::clicked, this, [this]() {
        QGuiApplication::clipboard()->setText(editor_->toPlainText());
        status_label_->setText(tr("Copied"));
    });
    connect(edit_button_, &QPushButton::clicked, this, [this]() { emit editRequested(editor_->toPlainText()); });
    connect(close_button_, &QPushButton::clicked, this, &SqlPreviewDialog::reject);
    connect(run_button_, &QPushButton::clicked, this, &SqlPreviewDialog::runRequested);
}

void SqlPreviewDialog::set_sql(const QString& sql)
{
    editor_->setPlainText(sql);
}

void SqlPreviewDialog::set_statements(const QStringList& statements)
{
    statements_ = statements;
    set_sql(statements.isEmpty() ? QString() : statements.join(";\n") + ";\n");
    run_button_->setEnabled(!statements.isEmpty());
}

QStringList SqlPreviewDialog::statements() const { return statements_; }

void SqlPreviewDialog::make_runnable(const QString& runText, bool destructive)
{
    run_button_->setText(runText);
    run_button_->setObjectName(destructive ? "dangerButton" : "accentPillButton");
    run_button_->style()->unpolish(run_button_);
    run_button_->style()->polish(run_button_);
    run_button_->show();
    close_button_->setText(tr("Cancel"));
}

void SqlPreviewDialog::show_warning(const QString& warning)
{
    warning_label_->setText(warning);
    warning_label_->setVisible(!warning.isEmpty());
}

void SqlPreviewDialog::show_error(const QString& error)
{
    error_label_->setText(error);
    error_label_->setVisible(!error.isEmpty());
}

QCheckBox* SqlPreviewDialog::add_option(const QString& text)
{
    option_ = new QCheckBox(text, this);
    layout_->insertWidget(layout_->indexOf(editor_) + 1, option_);
    connect(option_, &QCheckBox::toggled, run_button_, [this]() { run_button_->setEnabled(false); });
    return option_;
}

void SqlPreviewDialog::set_running(bool running)
{
    running_ = running;
    run_button_->setEnabled(!running);
    edit_button_->setEnabled(!running);
    if (option_) {
        option_->setEnabled(!running);
    }
    close_button_->setEnabled(true);
    close_button_->setText(running ? tr("Stop") : tr("Cancel"));
    status_label_->setText(running ? tr("Running...") : QString());
}

void SqlPreviewDialog::reject()
{
    if (running_) {
        close_button_->setEnabled(false);
        status_label_->setText(tr("Stopping..."));
        emit stopRequested();
        return;
    }
    QDialog::reject();
}
