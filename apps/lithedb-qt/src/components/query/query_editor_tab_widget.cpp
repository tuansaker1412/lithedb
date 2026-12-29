#include "query_editor_tab_widget.h"
#include "find_replace_bar.h"
#include "sql_editor.h"
#include "sql_syntax_highlighter.h"
#include "../../theme.h"

#include "../../ui_helpers.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QUuid>
#include <QVBoxLayout>

QueryEditorTabWidget::QueryEditorTabWidget(QWidget* parent)
    : QWidget(parent)
    , session_id_(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    auto* toolbar = new QWidget(this);
    toolbar->setObjectName("panelToolbar");
    toolbar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* toolbarLayout = new QVBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(12, 8, 12, 8);
    toolbarLayout->setSpacing(6);

    const auto make_button = [](const QString& text, const QString& icon, QStyle::StandardPixmap fallback,
                                 const QString& objectName, const QString& tooltip, const QString& help) {
        auto* button = lith_ui::make_pill_button(text, icon, fallback, objectName, tooltip);
        button->setAccessibleName(text);
        button->setWhatsThis(help);
        return button;
    };
    run_button_ = make_button(
        tr("Run"), "media-playback-start-symbolic", QStyle::SP_MediaPlay, "accentPillButton",
        tr("Run the selection or the statement at the cursor (Ctrl+Enter)"),
        tr("Run the selected SQL, or the statement the cursor is in when nothing is selected. Shortcut: Ctrl+Enter"));
    run_script_button_ = make_button(
        tr("Run Script"), "media-seek-forward-symbolic", QStyle::SP_MediaSeekForward, "pillButton",
        tr("Run every statement in this tab (Ctrl+Shift+Enter)"),
        tr("Run all statements in this tab in order and stop at the first error. Shortcut: Ctrl+Shift+Enter"));
    // The fallback icon is black, which disappears on the dark theme.
    run_script_button_->setIcon(QIcon());
    stop_button_ = make_button(
        tr("Stop"), "media-playback-stop-symbolic", QStyle::SP_MediaStop, "pillButton",
        tr("Stop the running query (Ctrl+.)"),
        tr("Cancel the query that is running in this tab. Other tabs and connections are not affected. Shortcut: Ctrl+."));
    autocommit_check_ = new QCheckBox(tr("Auto-commit"), toolbar);
    autocommit_check_->setChecked(true);
    autocommit_check_->setToolTip(tr("Save every change immediately. Turn off to commit or roll back yourself."));
    commit_button_ = make_button(
        tr("Commit"), "object-select-symbolic", QStyle::SP_DialogApplyButton, "pillButton",
        tr("Save the changes of the open transaction"),
        tr("Save all changes made since the transaction started."));
    rollback_button_ = make_button(
        tr("Roll Back"), "edit-undo-symbolic", QStyle::SP_DialogResetButton, "pillButton",
        tr("Undo the changes of the open transaction"),
        tr("Undo all changes made since the transaction started."));
    transaction_label_ = new QLabel(toolbar);
    transaction_label_->setObjectName("dimCaption");

    status_label_ = new QLabel(tr("Ready to run"), toolbar);
    status_label_->setObjectName("dimCaption");
    spinner_ = new QProgressBar(toolbar);
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedWidth(88);
    spinner_->hide();

    auto* actionRow = new QHBoxLayout;
    actionRow->setSpacing(8);
    actionRow->addWidget(run_button_);
    actionRow->addWidget(run_script_button_);
    actionRow->addWidget(stop_button_);
    actionRow->addStretch(1);
    actionRow->addWidget(spinner_);
    actionRow->addWidget(status_label_);
    toolbarLayout->addLayout(actionRow);

    auto* connectionLabel = new QLabel(tr("Connection"), toolbar);
    connectionLabel->setObjectName("fieldCaption");
    connection_combo_ = new QComboBox(toolbar);
    connection_combo_->setMinimumWidth(130);
    connection_combo_->setAccessibleName(tr("Connection"));
    connection_combo_->setToolTip(tr("Select the database connection to use for this query"));
    connection_combo_->setWhatsThis(tr("Choose which saved database connection will be used to execute this query. You must be connected to run queries."));

    auto* databaseLabel = new QLabel(tr("Database"), toolbar);
    databaseLabel->setObjectName("fieldCaption");
    database_combo_ = new QComboBox(toolbar);
    database_combo_->setMinimumWidth(130);
    database_combo_->setEnabled(false);
    database_combo_->setAccessibleName(tr("Database"));
    database_combo_->setToolTip(tr("Select the target database (connect first to enable)"));
    database_combo_->setWhatsThis(tr("Select which database to query against. This dropdown is populated after you connect to a server."));

    auto* targetRow = new QHBoxLayout;
    targetRow->setSpacing(8);
    targetRow->addWidget(connectionLabel);
    targetRow->addWidget(connection_combo_);
    targetRow->addWidget(databaseLabel);
    targetRow->addWidget(database_combo_);
    targetRow->addStretch(1);
    targetRow->addWidget(transaction_label_);
    targetRow->addWidget(commit_button_);
    targetRow->addWidget(rollback_button_);
    targetRow->addWidget(autocommit_check_);
    toolbarLayout->addLayout(targetRow);

    editor_ = new SqlEditor(this);
    editor_->setObjectName("sqlEditor");
    editor_->setMinimumHeight(80);
    editor_->setPlaceholderText(tr("Write SQL here"));
    editor_->setAccessibleName(tr("SQL query editor"));
    editor_->setWhatsThis(tr("Write SQL here. Ctrl+Enter runs the statement at the cursor, Ctrl+Space shows completions, and Ctrl+F finds text."));
    highlighter_ = new SqlSyntaxHighlighter(editor_->document());
    find_bar_ = new FindReplaceBar(editor_, this);

    layout->addWidget(toolbar);
    layout->addWidget(find_bar_);
    layout->addWidget(editor_, 1);

    connect(editor_, &SqlEditor::findRequested, this, [this]() { find_bar_->open(false); });
    connect(autocommit_check_, &QCheckBox::toggled, this, &QueryEditorTabWidget::update_controls);

    auto* themeWatcher = new lith_theme::ThemeWatcher(this);
    connect(themeWatcher, &lith_theme::ThemeWatcher::themeChanged, this, [this](bool) {
        // The highlighter reads theme colors only once. Rehighlighting must not mark the text as edited.
        const bool modified = editor_->document()->isModified();
        delete highlighter_;
        highlighter_ = new SqlSyntaxHighlighter(editor_->document());
        editor_->document()->setModified(modified);
    });
    update_controls();
}

QComboBox* QueryEditorTabWidget::connection_combo() const { return connection_combo_; }
QComboBox* QueryEditorTabWidget::database_combo() const { return database_combo_; }
SqlEditor* QueryEditorTabWidget::editor() const { return editor_; }
FindReplaceBar* QueryEditorTabWidget::find_bar() const { return find_bar_; }
QPushButton* QueryEditorTabWidget::run_button() const { return run_button_; }
QPushButton* QueryEditorTabWidget::run_script_button() const { return run_script_button_; }
QPushButton* QueryEditorTabWidget::stop_button() const { return stop_button_; }
QPushButton* QueryEditorTabWidget::commit_button() const { return commit_button_; }
QPushButton* QueryEditorTabWidget::rollback_button() const { return rollback_button_; }
QCheckBox* QueryEditorTabWidget::autocommit_check() const { return autocommit_check_; }
QProgressBar* QueryEditorTabWidget::spinner() const { return spinner_; }
QLabel* QueryEditorTabWidget::status_label() const { return status_label_; }
QString QueryEditorTabWidget::session_id() const { return session_id_; }
bool QueryEditorTabWidget::is_running() const { return running_; }
bool QueryEditorTabWidget::stop_requested() const { return stop_requested_; }
bool QueryEditorTabWidget::has_open_transaction() const { return transaction_ != "none"; }
bool QueryEditorTabWidget::can_switch_database() const { return !running_ && !has_open_transaction(); }
QString QueryEditorTabWidget::preferred_connection() const { return preferred_connection_; }
QString QueryEditorTabWidget::preferred_database() const { return preferred_database_; }
QString QueryEditorTabWidget::file_path() const { return file_path_; }
bool QueryEditorTabWidget::uses_crlf() const { return uses_crlf_; }
void QueryEditorTabWidget::set_file_path(const QString& path) { file_path_ = path; }
void QueryEditorTabWidget::set_uses_crlf(bool crlf) { uses_crlf_ = crlf; }

void QueryEditorTabWidget::set_preferred_target(const QString& connectionId, const QString& database)
{
    preferred_connection_ = connectionId;
    preferred_database_ = database;
}

void QueryEditorTabWidget::set_running(bool running)
{
    running_ = running;
    stop_requested_ = false;
    update_controls();
}

void QueryEditorTabWidget::request_stop()
{
    stop_requested_ = true;
    status_label_->setText(tr("Stopping..."));
    update_controls();
}

void QueryEditorTabWidget::set_transaction(const QString& state)
{
    transaction_ = state;
    update_controls();
}

void QueryEditorTabWidget::update_controls()
{
    const bool open = has_open_transaction();
    const bool failed = transaction_ == "failed";
    run_button_->setEnabled(!running_);
    run_script_button_->setEnabled(!running_);
    stop_button_->setEnabled(running_ && !stop_requested_);
    spinner_->setVisible(running_);
    autocommit_check_->setEnabled(!running_);
    commit_button_->setVisible(open || !autocommit_check_->isChecked());
    rollback_button_->setVisible(open || !autocommit_check_->isChecked());
    commit_button_->setEnabled(open && !failed && !running_);
    rollback_button_->setEnabled(open && !running_);
    transaction_label_->setText(failed ? tr("Transaction failed, roll back to continue")
                                       : (open ? tr("Uncommitted changes") : QString()));
    connection_combo_->setEnabled(can_switch_database());
    const bool hasDatabases = database_combo_->property("hasDatabases").toBool();
    database_combo_->setEnabled(hasDatabases && can_switch_database());
}
