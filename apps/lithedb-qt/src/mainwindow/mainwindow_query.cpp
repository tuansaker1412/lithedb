#include "../mainwindow.h"

#include "../components/query/query_editor_tab_widget.h"
#include "../components/query/query_result_widget.h"
#include "mainwindow_shared.h"
#include "../models/query_tab_state.h"
#include "../table_model_utils.h"

#include "../bridge_client.h"
#include "../models/result_table_model.h"

#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QShortcut>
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

} // namespace

void MainWindow::create_query_tab(const QString& title)
{
    const auto resolvedTitle = title.isEmpty()
        ? QString("Query %1").arg(query_tabs_->count() + 1)
        : title;

    auto* page = new QueryEditorTabWidget(query_tabs_);
    query_tab_states_.push_back({QString("query-tab-%1").arg(query_tabs_->count() + 1), page});
    query_tabs_->addTab(page, resolvedTitle);
    query_tabs_->setCurrentWidget(page);

    connect(page->run_button(), &QPushButton::clicked, this, [this, page]() { execute_query_for_page(page); });
    connect(page->connection_combo(), &QComboBox::currentIndexChanged, this, [this](int) { refresh_query_database_dropdowns(); });

    connect(page->stop_button(), &QPushButton::clicked, this, [this, page]() { stop_query_for_page(page); });

    auto* stopShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Period), page);
    connect(stopShortcut, &QShortcut::activated, this, [this, page]() { stop_query_for_page(page); });

    auto* shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), page);
    connect(shortcut, &QShortcut::activated, this, [this, page]() { execute_query_for_page(page); });

    update_query_editor_visibility();
    refresh_query_connection_dropdowns();
    refresh_query_database_dropdowns();
}

void MainWindow::close_active_query_tab()
{
    remove_query_tab_page(query_tabs_->currentWidget());
}

void MainWindow::update_query_editor_visibility()
{
    const bool hasTabs = query_tabs_->count() > 0;
    if (query_stack_) {
        query_stack_->setCurrentIndex(hasTabs ? 1 : 0);
        query_stack_->setVisible(hasTabs);
    }

    if (query_result_splitter_) {
        query_result_splitter_->setSizes(hasTabs ? QList<int>{300, 500} : QList<int>{180, 620});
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
    if (queryTab && queryTab->editor()) {
        const QString content = queryTab->editor()->toPlainText().trimmed();
        if (!content.isEmpty()) {
            const QString tabTitle = query_tabs_->tabText(query_tabs_->indexOf(page));
            auto result = QMessageBox::question(
                this,
                tr("Close Query Tab"),
                tr("Query tab \"%1\" contains SQL text.\nDo you want to close it?").arg(tabTitle),
                QMessageBox::Yes | QMessageBox::No,
                QMessageBox::No
            );
            if (result != QMessageBox::Yes) {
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

void MainWindow::execute_query_for_page(QWidget* page)
{
    auto* tab = query_tab_for_page(page);
    if (!tab || tab->is_running()) {
        return;
    }

    const auto connectionId = tab->connection_combo()->currentData().toString();
    const auto database = tab->database_combo()->currentText().trimmed();
    const auto sql = tab->editor()->toPlainText().trimmed();
    if (connectionId.isEmpty() || sql.isEmpty()) {
        const auto message = sql.isEmpty() ? "Write a query to run" : "Pick a connection first";
        status_label_->setText(message);
        tab->status_label()->setText(message);
        return;
    }
    if (connected_connection_ids_.isEmpty() || !connected_connection_ids_.contains(connectionId)) {
        status_label_->setText("Connect the selected connection first");
        tab->status_label()->setText("Connect the selected connection first");
        return;
    }
    if (!tab->database_combo()->isEnabled() || database.isEmpty() || database == "Connect first" || database == "No databases loaded") {
        status_label_->setText("Pick a database first");
        tab->status_label()->setText("Pick a database first");
        return;
    }

    const auto key = QString("query:%1:%2:%3:%4")
        .arg(tab->session_id(), connectionId, database, QString::fromUtf8(QCryptographicHash::hash(sql.toUtf8(), QCryptographicHash::Sha1).toHex()));
    QueryResultWidget* resultPage = nullptr;
    for (int i = 0; i < data_tabs_->count(); ++i) {
        auto* widget = qobject_cast<QueryResultWidget*>(data_tabs_->widget(i));
        if (widget && widget->property("tabKey").toString() == key) {
            resultPage = widget;
            data_tabs_->setCurrentIndex(i);
            break;
        }
    }
    if (!resultPage) {
        resultPage = new QueryResultWidget;
        resultPage->setProperty("tabKey", key);
        resultPage->setProperty("tabKind", "query");
        resultPage->setProperty("connectionId", connectionId);
        connect(resultPage, &QueryResultWidget::copyCellRequested, this, [this, resultPage]() { copy_query_result_cell(resultPage); });
        connect(resultPage, &QueryResultWidget::copyRowJsonRequested, this, [this, resultPage]() { copy_query_result_row_json(resultPage); });
        connect(resultPage, &QueryResultWidget::copyRowCsvRequested, this, [this, resultPage]() { copy_query_result_row_csv(resultPage); });
        connect(resultPage, &QueryResultWidget::exportCsvRequested, this, [this, resultPage]() { export_query_result_csv(resultPage); });
        connect(resultPage, &QueryResultWidget::openCellRequested, this, [this, resultPage](const QModelIndex& index) {
            open_cell_value_dialog(resultPage->grid(), resultPage->model(), index, false);
        });
        install_resize_tracking(resultPage);
        const auto tabIndex = data_tabs_->addTab(resultPage, query_result_title(sql));
        data_tabs_->setCurrentIndex(tabIndex);
    }

    status_label_->setText("Running query...");
    if (status_progress_) {
        status_progress_->show();
    }
    ++running_query_count_;
    tab->status_label()->setText("Running...");
    tab->set_running(true);
    resultPage->show_loading();
    data_stack_->setCurrentIndex(1);

    // Either tab may be closed while the query is still running.
    const QPointer<QueryEditorTabWidget> editorTab(tab);
    const QPointer<QueryResultWidget> resultTab(resultPage);
    BridgeClient::instance()->send_command("execute-query", {connectionId, database, sql, tab->session_id()},
        [this, editorTab, resultTab](const QJsonObject& response) {
            --running_query_count_;
            if (status_progress_ && running_query_count_ == 0) {
                status_progress_->hide();
            }
            if (editorTab) {
                editorTab->set_running(false);
            }
            const auto report = [this, editorTab](const QString& message) {
                status_label_->setText(message);
                if (editorTab) {
                    editorTab->status_label()->setText(message);
                }
            };

            if (response.contains("error")) {
                const bool cancelled = response.value("cancelled").toBool();
                const auto error = response.value("error").toString();
                const auto summary = cancelled ? QStringLiteral("Query stopped") : QStringLiteral("Query failed");
                report(summary);
                if (resultTab) {
                    resultTab->show_message(
                        summary, cancelled ? tr("The query was stopped before it finished.") : error, summary);
                } else if (!cancelled) {
                    QMessageBox::warning(this, "Query Failed", error);
                }
                return;
            }

            const auto data = response.value("data").toObject();
            const auto columns = data.value("columns").toArray();
            const auto rows = data.value("rows").toArray();
            const bool truncated = data.value("truncated").toBool();
            const auto duration = duration_text(data.value("execution_time_ms").toInteger());
            const bool returnsRows = !columns.isEmpty();
            const auto count = returnsRows
                ? (truncated ? QStringLiteral("First %1").arg(row_count_text(rows.size())) : row_count_text(rows.size()))
                : QStringLiteral("%1 affected").arg(row_count_text(data.value("rows_affected").toInteger()));
            const auto summary = QStringLiteral("%1 in %2").arg(count, duration);
            report(summary);
            if (!resultTab) {
                return;
            }
            resultTab->model()->setFromQueryPayload(columns, rows, true);
            if (returnsRows) {
                resultTab->show_rows(static_cast<int>(rows.size()), summary, truncated);
            } else {
                resultTab->show_message(tr("Statement completed"), summary, summary);
            }
        }
    );
}

void MainWindow::stop_query_for_page(QWidget* page)
{
    auto* tab = query_tab_for_page(page);
    if (!tab || !tab->is_running()) {
        return;
    }
    tab->stop_button()->setEnabled(false);
    tab->status_label()->setText("Stopping...");
    status_label_->setText("Stopping query...");
    BridgeClient::instance()->send_command("cancel-query", {tab->session_id()}, nullptr);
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
            widget->model()->cellText(row, column));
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
        values.append(lith_table::escape_csv_field(widget->model()->cellText(row, column)));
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
            values.append(lith_table::escape_csv_field(widget->model()->cellText(row, column)));
        }
        stream << values.join(",") << "\n";
    }
    status_label_->setText("Exported query results as CSV");
}
