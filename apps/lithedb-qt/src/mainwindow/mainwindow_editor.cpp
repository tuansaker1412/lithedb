#include "../mainwindow.h"

#include "../bridge_client.h"
#include "../components/query/find_replace_bar.h"
#include "../components/query/query_editor_tab_widget.h"
#include "../components/query/sql_editor.h"
#include "../dialogs/history_dialog.h"
#include "../models/connection_tree_roles.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSplitter>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QStringDecoder>
#include <QTabWidget>
#include <QTimer>

using namespace lith_models;

namespace {

constexpr qint64 MaxSqlFileSize = 20 * 1024 * 1024;
constexpr int WorkspaceSaveDelay = 2000;

QString completion_key(const QString& connectionId, const QString& database)
{
    return connectionId + '\n' + database;
}

struct SqlFile {
    QString text;
    QString error;
    bool crlf = false;
};

SqlFile read_sql_file(const QString& path)
{
    SqlFile result;
    QFile file(path);
    if (file.size() > MaxSqlFileSize) {
        result.error = QObject::tr("The file is larger than 20 MB.");
        return result;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = file.errorString();
        return result;
    }
    const auto bytes = file.readAll();
    QStringDecoder decoder(QStringDecoder::Utf8);
    result.text = decoder(bytes);
    if (decoder.hasError()) {
        result.error = QObject::tr("The file is not UTF-8 text.");
        return result;
    }
    result.crlf = result.text.contains("\r\n");
    result.text.replace("\r\n", "\n");
    return result;
}

} // namespace

void MainWindow::build_query_menu()
{
    auto* menu = menuBar()->addMenu("&Query");
    const auto add = [this, menu](const QString& text, const QKeySequence& shortcut, auto&& handler) {
        auto* action = menu->addAction(text);
        action->setShortcut(shortcut);
        action->setShortcutContext(Qt::WindowShortcut);
        connect(action, &QAction::triggered, this, [this, handler]() {
            if (auto* tab = current_query_tab()) {
                handler(tab);
            }
        });
    };
    add("Run", QKeySequence(Qt::CTRL | Qt::Key_Return), [this](auto* tab) { run_query(tab, RunMode::Current); });
    add("Run Script", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Return), [this](auto* tab) { run_query(tab, RunMode::Script); });
    add("Stop", QKeySequence(Qt::CTRL | Qt::Key_Period), [this](auto* tab) { stop_query_for_page(tab); });
    menu->addSeparator();
    add("Commit", QKeySequence(), [this](auto* tab) { end_transaction(tab, "COMMIT"); });
    add("Roll Back", QKeySequence(), [this](auto* tab) { end_transaction(tab, "ROLLBACK"); });
    menu->addSeparator();
    add("Find and Replace...", QKeySequence(Qt::CTRL | Qt::Key_H), [](auto* tab) { tab->find_bar()->open(true); });
    add("Find Next", QKeySequence(Qt::Key_F3), [](auto* tab) { tab->find_bar()->find_next(); });
    add("Find Previous", QKeySequence(Qt::SHIFT | Qt::Key_F3), [](auto* tab) { tab->find_bar()->find_previous(); });
    add("Format SQL", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F), [this](auto* tab) { format_query(tab); });
    menu->addSeparator();
    auto* open = menu->addAction("Open SQL File...");
    open->setShortcut(QKeySequence::Open);
    connect(open, &QAction::triggered, this, [this]() { open_sql_file(); });
    add("Save SQL File", QKeySequence::Save, [this](auto* tab) { save_query_tab(tab, false); });
    add("Save SQL File As...", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), [this](auto* tab) { save_query_tab(tab, true); });
    menu->addSeparator();
    auto* history = menu->addAction("Query History...");
    history->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H));
    connect(history, &QAction::triggered, this, [this]() { show_history_dialog(); });
}

QString MainWindow::connection_driver(const QString& connectionId) const
{
    for (int row = 0; row < connection_model_->rowCount(); ++row) {
        const auto* item = connection_model_->item(row);
        if (item->data(RoleConnectionId).toString() == connectionId) {
            return item->data(RoleDriver).toString();
        }
    }
    return {};
}

void MainWindow::update_query_tab_title(QueryEditorTabWidget* tab)
{
    const int index = query_tabs_->indexOf(tab);
    const auto path = tab->file_path();
    auto title = tab->property("baseTitle").toString();
    if (!path.isEmpty()) {
        title = QFileInfo(path).fileName();
        tab->setProperty("baseTitle", title);
        if (tab->editor()->document()->isModified()) {
            title += " *";
        }
    }
    query_tabs_->setTabText(index, title);
    query_tabs_->setTabToolTip(index, path);
}

void MainWindow::open_sql_file()
{
    const auto path = QFileDialog::getOpenFileName(
        this, tr("Open SQL File"), QString(), tr("SQL Files (*.sql);;All Files (*)"));
    if (!path.isEmpty()) {
        open_sql_path(QFileInfo(path).absoluteFilePath());
    }
}

void MainWindow::open_sql_path(const QString& path)
{
    for (const auto& state : query_tab_states_) {
        if (state.widget->file_path() == path) {
            query_tabs_->setCurrentWidget(state.widget);
            return;
        }
    }
    const auto file = read_sql_file(path);
    if (!file.error.isEmpty()) {
        QMessageBox::warning(this, tr("Open Failed"), file.error);
        return;
    }
    auto* tab = current_query_tab();
    if (!tab || !tab->file_path().isEmpty() || !tab->editor()->toPlainText().isEmpty()) {
        tab = create_query_tab();
    }
    tab->set_file_path(path);
    tab->set_uses_crlf(file.crlf);
    tab->editor()->setPlainText(file.text);
    tab->editor()->document()->setModified(false);
    update_query_tab_title(tab);
}

bool MainWindow::save_query_tab(QueryEditorTabWidget* tab, bool chooseName)
{
    auto path = tab->file_path();
    if (chooseName || path.isEmpty()) {
        QFileDialog dialog(this, tr("Save SQL File"), path, tr("SQL Files (*.sql);;All Files (*)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix("sql");
        if (path.isEmpty()) {
            dialog.selectFile(tab->property("baseTitle").toString() + ".sql");
        }
        if (dialog.exec() != QDialog::Accepted) {
            return false;
        }
        path = QFileInfo(dialog.selectedFiles().constFirst()).absoluteFilePath();
    }
    auto text = tab->editor()->toPlainText();
    if (tab->uses_crlf()) {
        text.replace("\n", "\r\n");
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(text.toUtf8()) < 0 || !file.commit()) {
        QMessageBox::warning(this, tr("Save Failed"), file.errorString());
        return false;
    }
    tab->set_file_path(path);
    tab->editor()->document()->setModified(false);
    update_query_tab_title(tab);
    schedule_workspace_save();
    status_label_->setText(tr("Saved %1").arg(path));
    return true;
}

void MainWindow::format_query(QueryEditorTabWidget* tab)
{
    auto* editor = tab->editor();
    const auto cursor = editor->textCursor();
    const int start = cursor.hasSelection() ? cursor.selectionStart() : 0;
    const auto text = editor->toPlainText();
    const int end = cursor.hasSelection() ? cursor.selectionEnd() : static_cast<int>(text.size());
    const auto source = text.mid(start, end - start);
    auto driver = connection_driver(tab->connection_combo()->currentData().toString());
    if (driver.isEmpty()) {
        driver = "PostgreSQL";
    }
    BridgeClient::instance()->send_command("format-sql", {driver, source},
        [this, page = QPointer<QueryEditorTabWidget>(tab), start, end, source](const QJsonObject& response) {
            if (!page) {
                return;
            }
            if (response.contains("error")) {
                status_label_->setText(tr("Format failed"));
                return;
            }
            const auto formatted = response.value("data").toString();
            if (page->editor()->toPlainText().mid(start, end - start) != source) {
                status_label_->setText(tr("The text changed while formatting. Try again."));
            } else if (formatted == source) {
                status_label_->setText(tr("Nothing to format"));
            } else {
                page->editor()->replace_range(start, end, formatted);
                status_label_->setText(tr("SQL formatted"));
            }
        });
}

void MainWindow::show_history_dialog()
{
    auto* dialog = new HistoryDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    const auto load = [this, page = QPointer<HistoryDialog>(dialog)](const QString& search) {
        BridgeClient::instance()->send_command("list-history", {search, 500},
            [this, page](const QJsonObject& response) {
                if (!page) {
                    return;
                }
                page->set_entries(response.value("data").toArray(), [this](const QString& connectionId) {
                    for (int row = 0; row < connection_model_->rowCount(); ++row) {
                        const auto* item = connection_model_->item(row);
                        if (item->data(RoleConnectionId).toString() == connectionId) {
                            return item->data(RoleBaseName).toString();
                        }
                    }
                    return tr("Deleted connection");
                });
            });
    };
    connect(dialog, &HistoryDialog::searchRequested, this, load);
    connect(dialog, &HistoryDialog::clearRequested, this, [this, dialog, load]() {
        const auto answer = QMessageBox::question(
            dialog, tr("Clear History"), tr("Delete all saved queries from the history? This cannot be undone."));
        if (answer == QMessageBox::Yes) {
            BridgeClient::instance()->send_command("clear-history", {}, [load](const QJsonObject&) { load(QString()); });
        }
    });
    connect(dialog, &HistoryDialog::openRequested, this, [this](const QJsonObject& entry) {
        auto* tab = create_query_tab();
        tab->set_preferred_target(entry.value("connection_id").toString(), entry.value("database").toString());
        tab->editor()->setPlainText(entry.value("sql").toString());
        refresh_query_connection_dropdowns();
        refresh_query_database_dropdowns();
    });
    load(QString());
    dialog->open();
}

void MainWindow::refresh_completions(QueryEditorTabWidget* tab)
{
    const auto connectionId = tab->connection_combo()->currentData().toString();
    const auto database = tab->database_combo()->currentText();
    if (!connected_connection_ids_.contains(connectionId) || !tab->database_combo()->property("hasDatabases").toBool()) {
        tab->editor()->set_completion_schema(nullptr);
        return;
    }
    const auto key = completion_key(connectionId, database);
    const auto known = completion_schemas_.constFind(key);
    if (known != completion_schemas_.constEnd()) {
        tab->editor()->set_completion_schema(*known);
        return;
    }
    // The empty schema marks the request as pending and still carries the driver for quoting.
    auto pending = std::make_shared<SqlCompletionSchema>();
    pending->driver = connection_driver(connectionId);
    completion_schemas_.insert(key, pending);
    tab->editor()->set_completion_schema(pending);
    BridgeClient::instance()->send_command("list-completions", {connectionId, database},
        [this, key, pending](const QJsonObject& response) {
            // A schema refresh in the meantime has already asked again.
            if (completion_schemas_.value(key) != pending || response.contains("error")) {
                return;
            }
            auto schema = std::make_shared<SqlCompletionSchema>();
            schema->driver = pending->driver;
            for (const auto& value : response.value("data").toArray()) {
                const auto object = value.toObject();
                SqlTable table{
                    object.value("schema").toString(), object.value("name").toString(),
                    object.value("visible").toBool(true), {}};
                for (const auto& column : object.value("columns").toArray()) {
                    table.columns.append(column.toString());
                }
                schema->tables.append(table);
            }
            completion_schemas_.insert(key, schema);
            for (const auto& state : query_tab_states_) {
                auto* page = state.widget;
                if (completion_key(page->connection_combo()->currentData().toString(), page->database_combo()->currentText()) == key) {
                    page->editor()->set_completion_schema(schema);
                }
            }
        });
}

void MainWindow::invalidate_completions(const QString& connectionId)
{
    completion_schemas_.removeIf([&](const auto& entry) { return entry.key().startsWith(connectionId + '\n'); });
}

void MainWindow::restore_workspace()
{
    workspace_timer_ = new QTimer(this);
    workspace_timer_->setSingleShot(true);
    workspace_timer_->setInterval(WorkspaceSaveDelay);
    connect(workspace_timer_, &QTimer::timeout, this, &MainWindow::save_workspace);
    connect(query_tabs_, &QTabWidget::currentChanged, this, [this]() { schedule_workspace_save(); });

    BridgeClient::instance()->send_command("load-workspace", {}, [this](const QJsonObject& response) {
        // Saving stays off after a failed load, so the stored tabs are not overwritten.
        if (response.contains("error")) {
            return;
        }
        const auto workspace = response.value("data").toObject();
        QueryEditorTabWidget* active = nullptr;
        for (const auto& value : workspace.value("tabs").toArray()) {
            const auto object = value.toObject();
            const auto path = object.value("file").toString();
            auto text = object.value("sql").toString();
            bool modified = object.value("modified").toBool();
            bool crlf = object.value("crlf").toBool();
            if (!path.isEmpty() && !modified) {
                const auto file = read_sql_file(path);
                if (file.error.isEmpty()) {
                    text = file.text;
                    crlf = file.crlf;
                } else {
                    modified = true;
                }
            }
            auto* tab = create_query_tab(object.value("title").toString());
            tab->set_preferred_target(object.value("connection").toString(), object.value("database").toString());
            tab->set_file_path(path);
            tab->set_uses_crlf(crlf);
            tab->autocommit_check()->setChecked(object.value("autocommit").toBool(true));
            tab->editor()->setPlainText(text);
            tab->editor()->document()->setModified(modified);
            update_query_tab_title(tab);
            if (object.value("active").toBool()) {
                active = tab;
            }
        }
        next_query_number_ = std::max(next_query_number_, workspace.value("next_number").toInt());
        if (active) {
            query_tabs_->setCurrentWidget(active);
        }
        refresh_query_connection_dropdowns();
        refresh_query_database_dropdowns();
        // Opening the tabs gave the splitter its default sizes.
        const auto splitter = QSettings().value("window/queryResultSplitter").toByteArray();
        if (active && !splitter.isEmpty()) {
            query_result_splitter_->restoreState(splitter);
        }
        workspace_timer_->stop();
        workspace_loaded_ = true;
    });
}

void MainWindow::schedule_workspace_save()
{
    if (workspace_loaded_) {
        workspace_timer_->start();
    }
}

void MainWindow::save_workspace()
{
    if (!workspace_loaded_) {
        return;
    }
    workspace_timer_->stop();
    QJsonArray tabs;
    for (int index = 0; index < query_tabs_->count(); ++index) {
        const auto* tab = query_tab_for_page(query_tabs_->widget(index));
        if (!tab) {
            continue;
        }
        const auto selected = tab->connection_combo()->currentData().toString();
        const bool hasDatabase = tab->database_combo()->property("hasDatabases").toBool();
        tabs.append(QJsonObject{
            {"title", tab->property("baseTitle").toString()},
            {"sql", tab->editor()->toPlainText()},
            {"file", tab->file_path()},
            {"modified", tab->editor()->document()->isModified()},
            {"crlf", tab->uses_crlf()},
            {"connection", selected.isEmpty() ? tab->preferred_connection() : selected},
            {"database", hasDatabase ? tab->database_combo()->currentText() : tab->preferred_database()},
            {"autocommit", tab->autocommit_check()->isChecked()},
            {"active", index == query_tabs_->currentIndex()},
        });
    }
    BridgeClient::instance()->send_command(
        "save-workspace", {QJsonObject{{"tabs", tabs}, {"next_number", next_query_number_}}},
        [this](const QJsonObject& response) {
            if (response.contains("error") && !response.value("cancelled").toBool()) {
                status_label_->setText(tr("Could not save open tabs: %1").arg(response.value("error").toString()));
            }
        });
}
