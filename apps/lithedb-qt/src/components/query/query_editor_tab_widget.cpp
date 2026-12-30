#include "query_editor_tab_widget.h"
#include "find_replace_bar.h"
#include "query_results_pane.h"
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
#include <QSplitter>
#include <QUuid>
#include <QVBoxLayout>

namespace {

constexpr int MinResultsHeight = 120;
/// Below this width a button gives up its text to keep the others readable.
constexpr int CompactWidth = 760;

} // namespace

QueryEditorTabWidget::QueryEditorTabWidget(QWidget* parent)
    : QWidget(parent)
    , session_id_(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(build_run_row());
    transaction_row_ = build_transaction_row();
    layout->addWidget(transaction_row_);

    editor_ = new SqlEditor(this);
    editor_->setObjectName("sqlEditor");
    editor_->setMinimumHeight(80);
    editor_->setPlaceholderText(tr("Write SQL here"));
    editor_->setAccessibleName(tr("SQL query editor"));
    editor_->setWhatsThis(tr("Write SQL here. Ctrl+Enter runs the statement at the cursor, Ctrl+Space shows completions, and Ctrl+F finds text."));
    highlighter_ = new SqlSyntaxHighlighter(editor_->document());
    find_bar_ = new FindReplaceBar(editor_, this);

    auto* editorPane = new QWidget(this);
    auto* editorLayout = new QVBoxLayout(editorPane);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(0);
    editorLayout->addWidget(find_bar_);
    editorLayout->addWidget(editor_, 1);
    results_ = new QueryResultsPane(this);
    results_->setMinimumHeight(MinResultsHeight);
    splitter_ = new QSplitter(Qt::Vertical, this);
    splitter_->addWidget(editorPane);
    splitter_->addWidget(results_);
    splitter_->setChildrenCollapsible(false);
    splitter_->setStretchFactor(0, 2);
    splitter_->setStretchFactor(1, 3);
    splitter_->setSizes({280, 420});
    layout->addWidget(splitter_, 1);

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

QWidget* QueryEditorTabWidget::build_run_row()
{
    QHBoxLayout* row = nullptr;
    auto* bar = lith_ui::make_row("toolRow", row, this);
    run_button_ = lith_ui::make_primary_button(tr("Run"), "play", bar);
    run_button_->setToolTip(tr("Run the selection or the statement at the cursor (Ctrl+Enter)"));
    run_script_button_ = lith_ui::make_button(tr("Run Script"), QString(), bar);
    run_script_button_->setToolTip(tr("Run every statement in this tab, up to the first error (Ctrl+Shift+Enter)"));
    stop_button_ = lith_ui::make_button(tr("Stop"), "stop", bar);
    stop_button_->setToolTip(tr("Stop the query that is running in this tab (Ctrl+.)"));
    format_button_ = lith_ui::make_flat_button(tr("Format"), "code", bar);
    format_button_->setAccessibleName(tr("Format"));
    format_button_->setToolTip(tr("Format the selection or the whole text (Ctrl+Shift+F)"));

    read_only_chip_ = lith_ui::make_read_only_chip(bar);
    read_only_chip_->hide();
    const auto make_combo = [bar](const QString& name, const QString& tooltip) {
        auto* combo = new QComboBox(bar);
        combo->setAccessibleName(name);
        combo->setToolTip(tooltip);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        combo->setMinimumContentsLength(4);
        combo->setMaximumWidth(200);
        return combo;
    };
    connection_combo_ = make_combo(tr("Connection"), tr("The connection this query runs on"));
    database_combo_ = make_combo(tr("Database"), tr("The database this query runs on"));
    database_combo_->setEnabled(false);
    autocommit_check_ = new QCheckBox(tr("Auto-commit"), bar);
    autocommit_check_->setChecked(true);
    autocommit_check_->setToolTip(tr("Save every change immediately. Turn off to commit or roll back yourself."));

    row->addWidget(run_button_);
    row->addWidget(run_script_button_);
    row->addWidget(stop_button_);
    row->addWidget(format_button_);
    row->addStretch(1);
    row->addWidget(read_only_chip_);
    row->addWidget(connection_combo_);
    row->addWidget(database_combo_);
    row->addWidget(autocommit_check_);
    return bar;
}

QWidget* QueryEditorTabWidget::build_transaction_row()
{
    QHBoxLayout* row = nullptr;
    auto* bar = lith_ui::make_row("toolRow", row, this);
    transaction_label_ = new QLabel(bar);
    commit_button_ = lith_ui::make_button(tr("Commit"), "check", bar);
    commit_button_->setToolTip(tr("Save the changes of the open transaction"));
    rollback_button_ = lith_ui::make_button(tr("Roll Back"), QString(), bar);
    rollback_button_->setToolTip(tr("Undo the changes of the open transaction"));
    row->addWidget(transaction_label_);
    row->addStretch(1);
    row->addWidget(rollback_button_);
    row->addWidget(commit_button_);
    return bar;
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
QPushButton* QueryEditorTabWidget::format_button() const { return format_button_; }
QLabel* QueryEditorTabWidget::status_label() const { return results_->status_label(); }
QueryResultsPane* QueryEditorTabWidget::results() const { return results_; }
QSplitter* QueryEditorTabWidget::splitter() const { return splitter_; }
void QueryEditorTabWidget::set_read_only(bool readOnly) { read_only_chip_->setVisible(readOnly); }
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
    status_label()->setText(tr("Stopping..."));
    update_controls();
}

void QueryEditorTabWidget::set_transaction(const QString& state)
{
    transaction_ = state;
    update_controls();
}

void QueryEditorTabWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    format_button_->setText(width() < CompactWidth ? QString() : tr("Format"));
}

void QueryEditorTabWidget::update_controls()
{
    const bool open = has_open_transaction();
    const bool failed = transaction_ == "failed";
    run_button_->setEnabled(!running_);
    run_script_button_->setEnabled(!running_);
    stop_button_->setEnabled(running_ && !stop_requested_);
    results_->spinner()->setVisible(running_);
    autocommit_check_->setEnabled(!running_);
    transaction_row_->setVisible(open || !autocommit_check_->isChecked());
    commit_button_->setEnabled(open && !failed && !running_);
    rollback_button_->setEnabled(open && !running_);
    transaction_label_->setText(failed ? tr("Transaction failed, roll back to continue")
                                       : (open ? tr("Uncommitted changes") : tr("Nothing to commit")));
    connection_combo_->setEnabled(can_switch_database());
    const bool hasDatabases = database_combo_->property("hasDatabases").toBool();
    database_combo_->setEnabled(hasDatabases && can_switch_database());
}
