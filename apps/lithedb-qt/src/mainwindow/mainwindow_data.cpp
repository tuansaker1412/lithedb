#include "../mainwindow.h"

#include "../bridge_client.h"
#include "../components/table/table_data_widget.h"
#include "../components/table/table_page_widget.h"
#include "../components/table/table_structure_widget.h"
#include "../dialogs/export_dialog.h"
#include "../dialogs/import_dialog.h"
#include "../models/result_table_model.h"
#include "../row_editor_dialog.h"
#include "../table_model_utils.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTableView>

using namespace lith_models;

namespace {

using RowState = ResultTableModel::RowState;

struct PendingChanges {
    QJsonArray changes;
    /// The grid row of each change.
    QList<int> rows;
};

QJsonArray row_values(const ResultTableModel* model, const QStandardItemModel* structure, int row)
{
    QJsonArray values;
    for (int column = 0; column < structure->rowCount(); ++column) {
        const auto name = lith_table::structure_column_name(structure, column);
        const int position = lith_table::result_column_index_for_name(model, name);
        if (model->cellIsDirty(row, position)) {
            values.append(lith_table::build_cell_json(
                name, lith_table::structure_column_data_type(structure, column), model->cellText(row, position),
                model->cellIsNull(row, position)));
        }
    }
    return values;
}

/// Identifies a row by the values it had when it was loaded: its key, or every column.
QJsonArray row_keys(const ResultTableModel* model, const QStandardItemModel* structure, int row)
{
    QJsonArray key;
    QJsonArray all;
    for (int column = 0; column < structure->rowCount(); ++column) {
        const auto name = lith_table::structure_column_name(structure, column);
        const int position = lith_table::result_column_index_for_name(model, name);
        const auto cell = lith_table::build_cell_json(
            name, lith_table::structure_column_data_type(structure, column), model->cellOriginalText(row, position),
            model->cellOriginalIsNull(row, position));
        all.append(cell);
        if (lith_table::structure_column_is_primary_key(structure, column)) {
            key.append(cell);
        }
    }
    return key.isEmpty() ? all : key;
}

PendingChanges pending_changes(const ResultTableModel* model, const QStandardItemModel* structure)
{
    PendingChanges pending;
    // Deleting first lets a new row reuse a unique value of a deleted one.
    for (const auto state : {RowState::Deleted, RowState::Edited, RowState::Added}) {
        for (int row = 0; row < model->rowCount(); ++row) {
            if (model->rowState(row) != state) {
                continue;
            }
            QJsonObject change;
            if (state == RowState::Added) {
                change = {{"op", "insert"}, {"values", row_values(model, structure, row)}};
            } else if (state == RowState::Edited) {
                change = {
                    {"op", "update"},
                    {"values", row_values(model, structure, row)},
                    {"keys", row_keys(model, structure, row)}};
            } else {
                change = {{"op", "delete"}, {"keys", row_keys(model, structure, row)}};
            }
            pending.changes.append(change);
            pending.rows.append(row);
        }
    }
    return pending;
}

} // namespace

QList<TablePageWidget*> MainWindow::table_pages(const QString& connectionId) const
{
    QList<TablePageWidget*> pages;
    for (int index = 0; index < data_tabs_->count(); ++index) {
        auto* page = qobject_cast<TablePageWidget*>(data_tabs_->widget(index));
        if (page && (connectionId.isEmpty() || page->connection_id() == connectionId)) {
            pages.append(page);
        }
    }
    return pages;
}

TablePageWidget* MainWindow::open_table_page(const TableTarget& target) const
{
    for (auto* page : table_pages(target.connection_id)) {
        if (page->target().key() == target.key()) {
            return page;
        }
    }
    return nullptr;
}

/// Asks before unsaved rows of a table are lost. Returns true when it is fine to go on.
bool MainWindow::confirm_discard_rows(TablePageWidget* page)
{
    if (!page || !page->data_widget()->has_changes()) {
        return true;
    }
    const auto answer = QMessageBox::warning(
        this, tr("Unsaved Rows"),
        tr("\"%1\" has changes that are not saved. Discard them?").arg(page->target().display_name()),
        QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel);
    return answer == QMessageBox::Discard;
}

void MainWindow::close_data_tab(int index)
{
    auto* widget = data_tabs_->widget(index);
    if (!widget || !confirm_discard_rows(qobject_cast<TablePageWidget*>(widget))) {
        return;
    }
    data_tabs_->removeTab(index);
    widget->deleteLater();
    if (data_tabs_->count() == 0) {
        data_stack_->setCurrentIndex(0);
    } else {
        sync_current_table_page();
    }
}

void MainWindow::connect_data_actions(TablePageWidget* page)
{
    auto* data = page->data_widget();
    connect(data, &TableDataWidget::saveRequested, this, [this, page]() { save_rows(page); });
    connect(data, &TableDataWidget::editInFormRequested, this, [this, page]() { edit_row_in_form(page); });
    connect(data, &TableDataWidget::countRequested, this, [this, page]() { count_rows(page); });
    connect(data, &TableDataWidget::exportRequested, this, [this, page]() { open_export_dialog(page->target()); });
    connect(data, &TableDataWidget::importRequested, this, [this, page]() { open_import_dialog(page->target()); });
    connect(data, &TableDataWidget::queryChanged, this, [this, page]() {
        if (!confirm_discard_rows(page)) {
            page->data_widget()->restore_query();
            return;
        }
        page->set_current_page(0);
        sync_current_table_page();
        load_table_page(page);
    });
    connect(data, &TableDataWidget::followRequested, this, [this, page](const QJsonObject& reference) {
        auto target = page->target();
        const auto schema = reference.value("schema").toString();
        if (target.driver == "PostgreSQL") {
            target.schema = schema;
        } else if (!schema.isEmpty()) {
            // A MySQL foreign key can point to another database.
            target.database = schema;
        }
        target.table = reference.value("table").toString();
        target.is_view = false;
        load_table_content(target, {{"filters", reference.value("filters")}});
    });
}

void MainWindow::save_rows(TablePageWidget* page)
{
    auto* data = page->data_widget();
    const auto* structure = page->structure_widget()->structure_model();
    const auto pending = pending_changes(data->model(), structure);
    if (pending.changes.isEmpty()) {
        return;
    }
    const auto target = page->target();
    const auto session = QString("job-%1").arg(++next_job_number_);
    const auto count = pending.changes.size();
    data->set_saving(true);
    status_label_->setText(tr("Saving %1...").arg(target.display_name()));
    connect(data, &TableDataWidget::stopSaveRequested, data, [session]() {
        BridgeClient::instance()->send_command("cancel-query", {session}, nullptr);
    });
    BridgeClient::instance()->send_command(
        "save-rows", {target.connection_id, target.database, target.reference(), session, pending.changes},
        [this, page = QPointer<TablePageWidget>(page), rows = pending.rows, count](const QJsonObject& response) {
            if (!page) {
                return;
            }
            auto* data = page->data_widget();
            disconnect(data, &TableDataWidget::stopSaveRequested, data, nullptr);
            data->set_saving(false);
            if (!response.contains("error")) {
                load_table_page(page);
                status_label_->setText(count == 1 ? tr("Saved 1 row") : tr("Saved %1 rows").arg(count));
                return;
            }
            const int failed = rows.value(response.value("failed_change").toInt(-1), -1);
            if (failed >= 0) {
                data->grid()->selectRow(failed);
            }
            if (response.value("cancelled").toBool()) {
                status_label_->setText(tr("Stopped. Nothing was saved."));
                return;
            }
            status_label_->setText(tr("Save failed"));
            const auto error = response.value("error").toString();
            QMessageBox::warning(
                this, tr("Save Failed"),
                (failed >= 0 ? tr("Row %1: %2").arg(failed + 1).arg(error) : error)
                    + "\n\n" + tr("Nothing was saved. Your changes are still in the table."));
        });
}

void MainWindow::edit_row_in_form(TablePageWidget* page)
{
    auto* data = page->data_widget();
    auto* model = data->model();
    auto* structure = page->structure_widget()->structure_model();
    const int row = data->selected_rows().value(0, -1);
    if (row < 0 || model->rowState(row) == RowState::Added || model->rowState(row) == RowState::Deleted) {
        status_label_->setText(row < 0 ? tr("No row selected") : tr("Edit this row in the table"));
        return;
    }
    const bool saveNow = !data->has_changes();
    const auto result = lith_dialogs::show_row_editor_dialog(
        this,
        {lith_dialogs::RowEditorMode::Edit, page->driver(), page->table(), structure, model, row});
    if (!result.has_value()) {
        return;
    }
    for (const auto& value : result->values) {
        const auto cell = value.toObject();
        const auto name = cell.value("column").toString();
        const int column = lith_table::result_column_index_for_name(model, name);
        for (int i = 0; i < structure->rowCount(); ++i) {
            const auto info = structure->item(i, 0)->data(Qt::UserRole).toJsonObject();
            if (info.value("name").toString() == name && !info.value("generated").toBool()) {
                model->setCell(row, column, cell.value("value").toString(), cell.value("value").isNull());
            }
        }
    }
    // Other unsaved rows wait for the user, so the form must not save them along.
    if (saveNow) {
        save_rows(page);
    }
}

void MainWindow::count_rows(TablePageWidget* page)
{
    auto* data = page->data_widget();
    const auto target = page->target();
    const auto session = QString("job-%1").arg(++next_job_number_);
    const auto query = data->loaded_query();
    data->set_counting(true);
    connect(data, &TableDataWidget::stopCountRequested, data, [session]() {
        BridgeClient::instance()->send_command("cancel-query", {session}, nullptr);
    });
    BridgeClient::instance()->send_command(
        "count-rows", {target.connection_id, target.database, target.reference(), session, query},
        [this, data = QPointer<TableDataWidget>(data), query](const QJsonObject& response) {
            if (!data) {
                return;
            }
            disconnect(data, &TableDataWidget::stopCountRequested, data, nullptr);
            data->set_counting(false);
            const bool failed = response.contains("error");
            // The filters may have changed while the server was counting.
            data->show_count(failed || data->loaded_query() != query ? -1 : response.value("data").toInteger());
            if (failed && !response.value("cancelled").toBool()) {
                QMessageBox::warning(this, tr("Count Failed"), response.value("error").toString());
            }
        });
}

/// Runs an export or import until it is done, stopped or failed.
void MainWindow::run_transfer(
    TransferDialog* dialog, const QString& command, const QJsonArray& options, std::function<void(qint64)> done)
{
    const auto& target = dialog->target();
    const auto session = QString("job-%1").arg(++next_job_number_);
    QJsonArray args{target.connection_id, target.database, target.reference(), session};
    for (const auto& option : options) {
        args.append(option);
    }
    dialog->set_running(true);
    connect(dialog, &TransferDialog::stopRequested, dialog, [session]() {
        BridgeClient::instance()->send_command("cancel-query", {session}, nullptr);
    });
    const QPointer<TransferDialog> page(dialog);
    BridgeClient::instance()->send_command(
        command, args,
        [page, done](const QJsonObject& response) {
            if (!page) {
                return;
            }
            disconnect(page, &TransferDialog::stopRequested, page, nullptr);
            page->set_running(false);
            if (response.value("cancelled").toBool()) {
                page->show_error(tr("Stopped. Nothing was kept."));
            } else if (response.contains("error")) {
                page->show_error(response.value("error").toString());
            } else {
                page->accept();
                done(response.value("data").toInteger());
            }
        },
        [page](qint64 rows) {
            if (page) {
                page->show_progress(rows);
            }
        });
}

void MainWindow::open_export_dialog(const TableTarget& target)
{
    const auto* page = open_table_page(target);
    const auto query = page ? page->data_widget()->loaded_query() : QJsonObject();
    auto* dialog = new ExportDialog(target, page && page->data_widget()->is_filtered(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &TransferDialog::startRequested, this, [this, dialog, query]() {
        const auto options = dialog->options();
        const auto path = options.value("path").toString();
        const QJsonObject rows = dialog->only_filtered() ? query : QJsonObject();
        run_transfer(dialog, "export-table", {rows, options}, [this, path](qint64 count) {
            status_label_->setText(tr("Exported %1 rows to %2").arg(QLocale().toString(count), path));
        });
    });
    dialog->open();
}

void MainWindow::open_import_dialog(const TableTarget& target)
{
    // The table is reloaded afterwards, which would drop unsaved rows.
    if (!confirm_discard_rows(open_table_page(target))) {
        return;
    }
    BridgeClient::instance()->send_command(
        "table-structure", {target.connection_id, target.database, target.reference()},
        [this, target](const QJsonObject& response) {
            if (response.contains("error")) {
                QMessageBox::warning(this, tr("Import CSV"), response.value("error").toString());
                return;
            }
            const auto columns = response.value("data").toObject().value("columns").toArray();
            auto* dialog = new ImportDialog(target, columns, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            connect(dialog, &ImportDialog::previewRequested, this, [dialog](const QString& path, const QString& delimiter) {
                BridgeClient::instance()->send_command("preview-csv", {path, delimiter},
                    [page = QPointer<ImportDialog>(dialog), path](const QJsonObject& response) {
                        if (page) {
                            page->show_error(response.value("error").toString());
                            page->set_preview(path, response.value("data").toObject());
                        }
                    });
            });
            connect(dialog, &TransferDialog::startRequested, this, [this, dialog, target]() {
                run_transfer(dialog, "import-csv", {dialog->options()}, [this, target](qint64 count) {
                    if (auto* page = open_table_page(target)) {
                        load_table_page(page);
                    }
                    status_label_->setText(tr("Imported %1 rows").arg(QLocale().toString(count)));
                });
            });
            dialog->open();
        });
}
