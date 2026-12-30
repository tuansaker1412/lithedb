#include "../mainwindow.h"

#include "../components/query/query_editor_tab_widget.h"
#include "../components/query/query_result_widget.h"
#include "../components/query/script_log_widget.h"
#include "../components/query/sql_editor.h"
#include "../components/table/table_data_widget.h"
#include "../components/table/table_page_widget.h"
#include "mainwindow_shared.h"
#include "../models/query_tab_state.h"
#include "../table_model_utils.h"

#include "../bridge_client.h"
#include "../models/result_table_model.h"

#include <QCheckBox>
#include <QAbstractItemView>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QCryptographicHash>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTextStream>

using namespace lith_mainwindow;
using namespace lith_models;

namespace {

QString row_count_text(qint64 count)
{
    return count == 1 ? QStringLiteral("1 row") : QStringLiteral("%1 rows").arg(count);
}

QString duration_text(qint64 milliseconds)
{
    return milliseconds < 1000
        ? QStringLiteral("%1 ms").arg(milliseconds)
        : QStringLiteral("%1 s").arg(milliseconds / 1000.0, 0, 'f', 2);
}

constexpr int MaxScriptResultTabs = 20;

} // namespace

/// State of one run: the statement at the cursor, or a whole script.
struct StatementRun {
    QPointer<QueryEditorTabWidget> tab;
    QPointer<ScriptLogWidget> log;
    QString connection_id;
    QString database;
    QString session_id;
    QStringList statements;
    int index = 0;
    int result_tabs = 0;
    qint64 duration_ms = 0;
};

QueryEditorTabWidget* MainWindow::create_query_tab(const QString& title)
{
    const int number = next_query_number_++;
    const auto resolvedTitle = title.isEmpty() ? QString("Query %1").arg(number) : title;

    auto* page = new QueryEditorTabWidget(query_tabs_);
    page->setProperty("baseTitle", resolvedTitle);
    query_tab_states_.push_back({QString("query-tab-%1").arg(number), page});
    query_tabs_->addTab(page, resolvedTitle);
    query_tabs_->setCurrentWidget(page);

    connect(page->run_button(), &QPushButton::clicked, this, [this, page]() { run_query(page, RunMode::Current); });
    connect(page->run_script_button(), &QPushButton::clicked, this, [this, page]() { run_query(page, RunMode::Script); });
    connect(page->stop_button(), &QPushButton::clicked, this, [this, page]() { stop_query_for_page(page); });
    connect(page->commit_button(), &QPushButton::clicked, this, [this, page]() { end_transaction(page, "COMMIT"); });
    connect(page->rollback_button(), &QPushButton::clicked, this, [this, page]() { end_transaction(page, "ROLLBACK"); });
    connect(page->autocommit_check(), &QCheckBox::clicked, this, [this, page](bool enabled) { toggle_autocommit(page, enabled); });
    connect(page->connection_combo(), &QComboBox::activated, this, [this, page](int) {
        page->set_preferred_target(page->connection_combo()->currentData().toString(), QString());
        refresh_query_database_dropdowns();
        show_connection_colors();
        schedule_workspace_save();
    });
    connect(page->database_combo(), &QComboBox::activated, this, [this, page](int) {
        page->set_preferred_target(
            page->connection_combo()->currentData().toString(), page->database_combo()->currentText());
        refresh_completions(page);
        schedule_workspace_save();
    });
    connect(page->editor(), &SqlEditor::runRequested, this, [this, page](bool script) {
        run_query(page, script ? RunMode::Script : RunMode::Current);
    });
    connect(page->editor(), &QPlainTextEdit::textChanged, this, [this]() { schedule_workspace_save(); });
    connect(page->editor()->document(), &QTextDocument::modificationChanged, this, [this, page](bool) {
        update_query_tab_title(page);
    });

    update_query_editor_visibility();
    refresh_query_connection_dropdowns();
    refresh_query_database_dropdowns();
    page->editor()->setFocus();
    return page;
}

void MainWindow::close_active_query_tab()
{
    remove_query_tab_page(query_tabs_->currentWidget());
}

void MainWindow::update_query_editor_visibility()
{
    const bool hasTabs = query_tabs_->count() > 0;
    const bool changed = query_stack_ && query_stack_->isVisibleTo(query_result_splitter_) != hasTabs;
    if (query_stack_) {
        query_stack_->setCurrentIndex(hasTabs ? 1 : 0);
        query_stack_->setVisible(hasTabs);
    }

    if (query_result_splitter_ && changed) {
        query_result_splitter_->setSizes(hasTabs ? QList<int>{360, 440} : QList<int>{180, 620});
    }
}

QueryEditorTabWidget* MainWindow::current_query_tab()
{
    return query_tab_for_page(query_tabs_->currentWidget());
}

QueryEditorTabWidget* MainWindow::query_tab_for_page(QWidget* page)
{
    return qobject_cast<QueryEditorTabWidget*>(page);
}

void MainWindow::remove_query_tab_page(QWidget* page)
{
    if (!page) {
        return;
    }
    
    auto* queryTab = query_tab_for_page(page);
    if (queryTab) {
        const bool unsaved = queryTab->file_path().isEmpty()
            ? !queryTab->editor()->toPlainText().trimmed().isEmpty()
            : queryTab->editor()->document()->isModified();
        QStringList reasons;
        if (queryTab->has_open_transaction()) {
            reasons.append(tr("Its open transaction will be rolled back."));
        }
        if (unsaved) {
            reasons.append(tr("It contains SQL that is not saved to a file."));
        }
        if (!reasons.isEmpty()) {
            const auto answer = QMessageBox::question(
                this, tr("Close Query Tab"),
                tr("Close \"%1\"?").arg(queryTab->property("baseTitle").toString()) + "\n\n" + reasons.join('\n'),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes) {
                return;
            }
        }
    }

    if (queryTab) {
        BridgeClient::instance()->send_command("close-session", {queryTab->session_id()}, nullptr);
    }

    const auto it = std::find_if(
        query_tab_states_.begin(),
        query_tab_states_.end(),
        [page](const QueryTabState& state) { return state.widget == page; }
    );
    if (it != query_tab_states_.end()) {
        query_tab_states_.erase(it);
    }
    const int index = query_tabs_->indexOf(page);
    if (index >= 0) {
        query_tabs_->removeTab(index);
    }
    page->deleteLater();
    update_query_editor_visibility();
    schedule_workspace_save();
}

void MainWindow::reorder_query_tabs(int from, int to)
{
    if (from < 0 || to < 0 || from >= static_cast<int>(query_tab_states_.size()) || to >= static_cast<int>(query_tab_states_.size()) || from == to) {
        return;
    }
    auto state = query_tab_states_[from];
    query_tab_states_.erase(query_tab_states_.begin() + from);
    query_tab_states_.insert(query_tab_states_.begin() + to, state);
}

void MainWindow::run_query(QWidget* page, RunMode mode)
{
    auto* tab = query_tab_for_page(page);
    if (!tab || tab->is_running()) {
        return;
    }
    tab->editor()->completer()->popup()->hide();
    const auto report = [this, tab](const QString& message) {
        status_label_->setText(message);
        tab->status_label()->setText(message);
    };

    auto run = std::make_shared<StatementRun>();
    run->tab = tab;
    run->session_id = tab->session_id();
    run->connection_id = tab->connection_combo()->currentData().toString();
    run->database = tab->database_combo()->currentText().trimmed();

    const auto cursor = tab->editor()->textCursor();
    const bool selection = mode == RunMode::Current && cursor.hasSelection();
    const auto sql = selection
        ? cursor.selectedText().replace(QChar::ParagraphSeparator, '\n').replace(QChar::LineSeparator, '\n')
        : tab->editor()->toPlainText();
    if (sql.trimmed().isEmpty()) {
        report("Write a query to run");
        return;
    }
    if (run->connection_id.isEmpty()) {
        report("Pick a connection first");
        return;
    }
    if (!connected_connection_ids_.contains(run->connection_id)) {
        report("Connect the selected connection first");
        return;
    }
    if (!tab->database_combo()->property("hasDatabases").toBool() || run->database.isEmpty()) {
        report("Pick a database first");
        return;
    }

    if (++running_query_count_ == 1 && status_progress_) {
        status_progress_->show();
    }
    tab->set_running(true);
    report("Running...");
    const bool atCursor = mode == RunMode::Current && !selection;
    const QJsonValue position = atCursor ? QJsonValue(cursor.position()) : QJsonValue();
    BridgeClient::instance()->send_command(
        "split-sql", {connection_driver(run->connection_id), sql, position},
        [this, run](const QJsonObject& response) {
            for (const auto& statement : response.value("data").toArray()) {
                run->statements.append(statement.toObject().value("text").toString());
            }
            if (response.contains("error") || run->statements.isEmpty()) {
                finish_statement_run(run, response.value("error").toString("No SQL statement to run"));
                return;
            }
            if (run->statements.size() > 1) {
                const auto key = QString("script:%1").arg(run->session_id);
                ScriptLogWidget* log = nullptr;
                for (int i = 0; i < data_tabs_->count() && !log; ++i) {
                    auto* widget = qobject_cast<ScriptLogWidget*>(data_tabs_->widget(i));
                    log = widget && widget->property("tabKey").toString() == key ? widget : nullptr;
                }
                if (!log) {
                    log = new ScriptLogWidget;
                    log->setProperty("tabKey", key);
                    log->setProperty("tabKind", "query");
                    connect(log, &ScriptLogWidget::resultRequested, this, [this](QWidget* resultPage) {
                        data_tabs_->setCurrentWidget(resultPage);
                    });
                    install_resize_tracking(log);
                    data_tabs_->addTab(log, tr("Script"));
                }
                log->setProperty("connectionId", run->connection_id);
                show_connection_colors();
                log->start(static_cast<int>(run->statements.size()));
                run->log = log;
                data_tabs_->setCurrentWidget(log);
                data_stack_->setCurrentIndex(1);
            }
            run_next_statement(run);
        });
}

QueryResultWidget* MainWindow::query_result_page(const StatementRun& run, const QString& sql)
{
    const auto key = QString("query:%1:%2:%3:%4")
        .arg(run.session_id, run.connection_id, run.database,
            QString::fromUtf8(QCryptographicHash::hash(sql.toUtf8(), QCryptographicHash::Sha1).toHex()));
    for (int i = 0; i < data_tabs_->count(); ++i) {
        auto* widget = qobject_cast<QueryResultWidget*>(data_tabs_->widget(i));
        if (widget && widget->property("tabKey").toString() == key) {
            return widget;
        }
    }
    auto* resultPage = new QueryResultWidget;
    resultPage->setProperty("tabKey", key);
    resultPage->setProperty("tabKind", "query");
    resultPage->setProperty("connectionId", run.connection_id);
    connect(resultPage, &QueryResultWidget::copyCellRequested, this, [this, resultPage]() { copy_query_result_cell(resultPage); });
    connect(resultPage, &QueryResultWidget::copyRowJsonRequested, this, [this, resultPage]() { copy_query_result_row_json(resultPage); });
    connect(resultPage, &QueryResultWidget::copyRowCsvRequested, this, [this, resultPage]() { copy_query_result_row_csv(resultPage); });
    connect(resultPage, &QueryResultWidget::exportCsvRequested, this, [this, resultPage]() { export_query_result_csv(resultPage); });
    connect(resultPage, &QueryResultWidget::openCellRequested, this, [this, resultPage](const QModelIndex& index) {
        open_cell_value_dialog(resultPage->grid(), resultPage->model(), index, false);
    });
    install_resize_tracking(resultPage);
    data_tabs_->addTab(resultPage, query_result_title(sql));
    show_connection_colors();
    return resultPage;
}

void MainWindow::run_next_statement(const std::shared_ptr<StatementRun>& run)
{
    const int total = static_cast<int>(run->statements.size());
    if (!run->tab) {
        finish_statement_run(run, "Query stopped");
        return;
    }
    if (run->index >= total) {
        const auto summary = tr("%1 statements completed in %2").arg(total).arg(duration_text(run->duration_ms));
        finish_statement_run(run, summary);
        return;
    }
    if (run->tab->stop_requested()) {
        finish_statement_run(run, tr("Stopped after %1 of %2 statements").arg(run->index).arg(total));
        return;
    }

    const auto sql = run->statements.at(run->index);
    const bool script = total > 1;
    // Either tab may be closed while the query is still running.
    QPointer<QueryResultWidget> resultTab;
    if (!script) {
        resultTab = query_result_page(*run, sql);
        resultTab->show_loading();
        data_tabs_->setCurrentWidget(resultTab);
        data_stack_->setCurrentIndex(1);
    }

    const QJsonArray args{
        run->connection_id, run->database, sql, run->session_id, run->tab->autocommit_check()->isChecked()};
    BridgeClient::instance()->send_command("execute-query", args,
        [this, run, sql, script, total, resultTab](const QJsonObject& response) {
            if (run->tab) {
                run->tab->set_transaction(response.value("transaction").toString("none"));
            }
            static const QRegularExpression changesSchema(
                "^\\s*(create|alter|drop|rename)\\b", QRegularExpression::CaseInsensitiveOption);
            if (changesSchema.match(sql).hasMatch()) {
                invalidate_completions(run->connection_id);
                if (run->tab) {
                    refresh_completions(run->tab);
                }
            }

            if (response.contains("error")) {
                const bool cancelled = response.value("cancelled").toBool();
                const auto error = response.value("error").toString();
                auto summary = cancelled ? tr("Query stopped") : tr("Query failed");
                if (resultTab) {
                    resultTab->show_message(
                        summary, cancelled ? tr("The query was stopped before it finished.") : error, summary);
                } else if (run->log) {
                    run->log->add_entry(sql, cancelled ? summary : error, true, nullptr);
                } else if (!cancelled && run->tab) {
                    QMessageBox::warning(this, "Query Failed", error);
                }
                if (script) {
                    summary = tr("%1 at statement %2 of %3. Later statements were not run.")
                        .arg(cancelled ? tr("Stopped") : tr("Failed")).arg(run->index + 1).arg(total);
                }
                finish_statement_run(run, summary);
                return;
            }

            const auto data = response.value("data").toObject();
            const auto columns = data.value("columns").toArray();
            const auto rows = data.value("rows").toArray();
            const bool truncated = data.value("truncated").toBool();
            const auto milliseconds = data.value("execution_time_ms").toInteger();
            const bool returnsRows = !columns.isEmpty();
            const auto count = returnsRows
                ? (truncated ? tr("First %1").arg(row_count_text(rows.size())) : row_count_text(rows.size()))
                : tr("%1 affected").arg(row_count_text(data.value("rows_affected").toInteger()));
            const auto summary = tr("%1 in %2").arg(count, duration_text(milliseconds));
            run->duration_ms += milliseconds;

            QPointer<QueryResultWidget> page = resultTab;
            const bool showInScript = script && returnsRows && run->tab && run->result_tabs < MaxScriptResultTabs;
            if (showInScript) {
                page = query_result_page(*run, sql);
                ++run->result_tabs;
            }
            if (page) {
                page->model()->setFromQueryPayload(columns, rows, true);
                if (returnsRows) {
                    page->show_rows(static_cast<int>(rows.size()), summary, truncated);
                } else {
                    page->show_message(tr("Statement completed"), summary, summary);
                }
            }
            if (!script) {
                finish_statement_run(run, summary);
                return;
            }
            if (run->log) {
                const bool hidden = returnsRows && !showInScript;
                run->log->add_entry(
                    sql, hidden ? tr("%1 (not opened, too many results)").arg(summary) : summary, false, page);
            }
            ++run->index;
            run_next_statement(run);
        });
}

void MainWindow::finish_statement_run(const std::shared_ptr<StatementRun>& run, const QString& summary)
{
    if (--running_query_count_ == 0 && status_progress_) {
        status_progress_->hide();
    }
    status_label_->setText(summary);
    if (run->tab) {
        run->tab->set_running(false);
        run->tab->status_label()->setText(run->log ? tr("Script finished, see results") : summary);
        run->tab->status_label()->setToolTip(summary);
    }
    if (run->log) {
        run->log->finish(summary);
    }
}

void MainWindow::stop_query_for_page(QWidget* page)
{
    auto* tab = query_tab_for_page(page);
    if (!tab || !tab->is_running() || tab->stop_requested()) {
        return;
    }
    tab->request_stop();
    status_label_->setText("Stopping query...");
    BridgeClient::instance()->send_command("cancel-query", {tab->session_id()}, nullptr);
}

void MainWindow::end_transaction(QueryEditorTabWidget* tab, const QString& command, std::function<void()> done)
{
    if (!tab || tab->is_running() || !tab->has_open_transaction()) {
        return;
    }
    tab->set_running(true);
    const QJsonArray args{
        tab->connection_combo()->currentData().toString(), tab->database_combo()->currentText(), command,
        tab->session_id(), tab->autocommit_check()->isChecked()};
    BridgeClient::instance()->send_command("execute-query", args,
        [this, page = QPointer<QueryEditorTabWidget>(tab), command, done](const QJsonObject& response) {
            if (!page) {
                return;
            }
            page->set_running(false);
            page->set_transaction(response.value("transaction").toString("none"));
            const bool failed = response.contains("error");
            const auto message = failed
                ? tr("%1 failed").arg(command == "COMMIT" ? tr("Commit") : tr("Rollback"))
                : (command == "COMMIT" ? tr("Changes committed") : tr("Changes rolled back"));
            page->status_label()->setText(message);
            status_label_->setText(message);
            if (failed) {
                QMessageBox::warning(this, message, response.value("error").toString());
            } else if (done) {
                done();
            }
        });
}

void MainWindow::toggle_autocommit(QueryEditorTabWidget* tab, bool enabled)
{
    schedule_workspace_save();
    if (!enabled || !tab->has_open_transaction()) {
        return;
    }
    auto* check = tab->autocommit_check();
    check->setChecked(false);
    QMessageBox question(
        QMessageBox::Question, tr("Turn On Auto-commit"),
        tr("This tab has uncommitted changes. What should happen to them?"), QMessageBox::Cancel, this);
    auto* commit = question.addButton(tr("Commit"), QMessageBox::AcceptRole);
    auto* rollback = question.addButton(tr("Roll Back"), QMessageBox::DestructiveRole);
    question.exec();
    if (question.clickedButton() == commit) {
        end_transaction(tab, "COMMIT", [check]() { check->setChecked(true); });
    } else if (question.clickedButton() == rollback) {
        end_transaction(tab, "ROLLBACK", [check]() { check->setChecked(true); });
    }
}

bool MainWindow::confirm_discard_transactions(const QString& connectionId, const QString& action)
{
    QStringList titles;
    for (const auto& state : query_tab_states_) {
        auto* tab = state.widget;
        const bool affected = connectionId.isEmpty() || tab->connection_combo()->currentData().toString() == connectionId;
        if (affected && tab->has_open_transaction()) {
            titles.append(tab->property("baseTitle").toString());
        }
    }
    QStringList tables;
    for (auto* page : table_pages(connectionId)) {
        if (page->data_widget()->has_changes()) {
            tables.append(page->target().display_name());
        }
    }
    if (titles.isEmpty() && tables.isEmpty()) {
        return true;
    }
    QStringList losses;
    if (!titles.isEmpty()) {
        losses.append(tr("%1 will roll back the uncommitted changes in: %2.").arg(action, titles.join(", ")));
    }
    if (!tables.isEmpty()) {
        losses.append(tr("%1 will discard the unsaved rows in: %2.").arg(action, tables.join(", ")));
    }
    return QMessageBox::warning(
               this, tr("Uncommitted Changes"), losses.join("\n\n") + "\n\n" + tr("Continue?"),
               QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        == QMessageBox::Yes;
}

void MainWindow::reset_transactions(const QString& connectionId)
{
    for (const auto& state : query_tab_states_) {
        if (state.widget->connection_combo()->currentData().toString() == connectionId) {
            state.widget->set_transaction("none");
        }
    }
}

void MainWindow::copy_query_result_cell(QueryResultWidget* widget)
{
    const auto index = widget ? widget->grid()->currentIndex() : QModelIndex();
    if (!index.isValid()) {
        status_label_->setText("No cell selected");
        return;
    }
    QGuiApplication::clipboard()->setText(index.data().toString());
    status_label_->setText("Cell copied to clipboard");
}

void MainWindow::copy_query_result_row_json(QueryResultWidget* widget)
{
    if (!widget || !widget->grid()->selectionModel() || !widget->grid()->selectionModel()->hasSelection()) {
        status_label_->setText("No row selected");
        return;
    }
    const auto row = widget->grid()->selectionModel()->selectedRows().first().row();
    QJsonObject object;
    for (int column = 0; column < widget->model()->columnCount(); ++column) {
        object.insert(
            widget->model()->headerData(column, Qt::Horizontal).toString(),
            widget->model()->cellIsNull(row, column) ? QJsonValue() : QJsonValue(widget->model()->cellText(row, column)));
    }
    QGuiApplication::clipboard()->setText(QJsonDocument(object).toJson(QJsonDocument::Compact));
    status_label_->setText("Row copied as JSON");
}

void MainWindow::copy_query_result_row_csv(QueryResultWidget* widget)
{
    if (!widget || !widget->grid()->selectionModel() || !widget->grid()->selectionModel()->hasSelection()) {
        status_label_->setText("No row selected");
        return;
    }
    const auto row = widget->grid()->selectionModel()->selectedRows().first().row();
    QStringList values;
    for (int column = 0; column < widget->model()->columnCount(); ++column) {
        values.append(widget->model()->cellIsNull(row, column)
                ? QString()
                : lith_table::escape_csv_field(widget->model()->cellText(row, column)));
    }
    QGuiApplication::clipboard()->setText(values.join(","));
    status_label_->setText("Row copied as CSV");
}

void MainWindow::export_query_result_csv(QueryResultWidget* widget)
{
    if (!widget) {
        return;
    }
    const auto path = QFileDialog::getSaveFileName(this, "Export Query Result CSV", QString(), "CSV Files (*.csv)");
    if (path.isEmpty()) {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, "Export Failed", "Could not open file for writing.");
        return;
    }
    QTextStream stream(&file);
    QStringList headers;
    for (int column = 0; column < widget->model()->columnCount(); ++column) {
        headers.append(lith_table::escape_csv_field(widget->model()->headerData(column, Qt::Horizontal).toString()));
    }
    stream << headers.join(",") << "\n";
    for (int row = 0; row < widget->model()->rowCount(); ++row) {
        QStringList values;
        for (int column = 0; column < widget->model()->columnCount(); ++column) {
            values.append(widget->model()->cellIsNull(row, column)
                ? QString()
                : lith_table::escape_csv_field(widget->model()->cellText(row, column)));
        }
        stream << values.join(",") << "\n";
    }
    status_label_->setText("Exported query results as CSV");
}
