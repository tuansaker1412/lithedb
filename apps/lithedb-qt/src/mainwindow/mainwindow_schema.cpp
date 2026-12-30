#include "../mainwindow.h"

#include "../bridge_client.h"
#include "../components/query/query_editor_tab_widget.h"
#include "../components/query/sql_editor.h"
#include "../components/sidebar/connection_sidebar_widget.h"
#include "../components/table/table_data_widget.h"
#include "../components/table/table_page_widget.h"
#include "../dialogs/column_dialog.h"
#include "../dialogs/create_table_dialog.h"
#include "../dialogs/foreign_key_dialog.h"
#include "../dialogs/index_dialog.h"
#include "../dialogs/sql_preview_dialog.h"
#include "../models/connection_tree_roles.h"
#include "mainwindow_shared.h"

#include <QCheckBox>
#include <QComboBox>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QStackedWidget>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTreeView>

using namespace lith_models;

namespace {

struct Group {
    const char* name;
    const char* label;
};

QList<Group> groups_of(const QString& driver)
{
    QList<Group> groups{{"tables", "Tables"}, {"views", "Views"}};
    if (driver != "SQLite") {
        groups.append(Group{"routines", "Functions"});
    }
    groups.append(Group{"triggers", "Triggers"});
    if (driver == "PostgreSQL") {
        groups.append(Group{"sequences", "Sequences"});
    }
    return groups;
}

QStandardItem* placeholder(const QString& text)
{
    auto* item = new QStandardItem(text);
    item->setData("placeholder", RoleKind);
    item->setFlags(Qt::ItemIsEnabled);
    return item;
}

/// A child node that inherits the position of its parent in the tree.
QStandardItem* make_node(const QStandardItem* parent, const QString& kind, const QString& text)
{
    auto* item = new QStandardItem(text);
    for (const int role : {RoleConnectionId, RoleDriver, RoleDatabase, RoleSchema}) {
        item->setData(parent->data(role), role);
    }
    item->setData(kind, RoleKind);
    return item;
}

/// Identifies a node across reloads, when its item is replaced.
QString node_path(const QStandardItem* item)
{
    QStringList path;
    for (; item; item = item->parent()) {
        const auto kind = item->data(RoleKind).toString();
        const auto name = kind == "connection" ? item->data(RoleConnectionId).toString()
            : kind == "group"                  ? item->data(RoleGroup).toString()
                                               : item->text();
        path.prepend(kind + ':' + name);
        // A connection stays the same when it moves to another folder.
        if (kind == "connection") {
            break;
        }
    }
    return path.join('\n');
}

TableTarget target_of(const QStandardItem* item)
{
    const auto* connection = item;
    while (connection->parent() && connection->data(RoleKind).toString() != "connection") {
        connection = connection->parent();
    }
    const auto options = connection->data(RoleSettings).toJsonObject().value("options").toObject();
    const auto object = item->data(RoleObject).toJsonObject();
    return {
        item->data(RoleConnectionId).toString(),
        item->data(RoleDriver).toString(),
        item->data(RoleDatabase).toString(),
        item->data(RoleSchema).toString(),
        object.value("name").toString(),
        object.value("kind").toString().endsWith("view"),
        options.value("read_only").toBool(),
    };
}

QStringList names(const QJsonObject& response)
{
    QStringList names;
    for (const auto& value : response.value("data").toArray()) {
        names.append(value.toObject().value("name").toString());
    }
    return names;
}

} // namespace

QList<QStandardItem*> MainWindow::connection_items() const
{
    QList<QStandardItem*> connections;
    for (int row = 0; row < connection_model_->rowCount(); ++row) {
        auto* item = connection_model_->item(row);
        if (item->data(RoleKind).toString() == "connection") {
            connections.append(item);
            continue;
        }
        for (int child = 0; child < item->rowCount(); ++child) {
            connections.append(item->child(child));
        }
    }
    return connections;
}

QStandardItem* MainWindow::connection_item(const QString& connectionId) const
{
    for (auto* item : connection_items()) {
        if (item->data(RoleConnectionId).toString() == connectionId) {
            return item;
        }
    }
    return nullptr;
}

void MainWindow::load_schema_for_connection(const QString& connectionId)
{
    auto* connectionItem = connection_item(connectionId);
    if (!connectionItem) {
        status_label_->setText("Connection not found");
        return;
    }
    remember_open_branches(connectionItem);
    connectionItem->removeRows(0, connectionItem->rowCount());
    invalidate_completions(connectionId);
    start_connection_loading_animation(connectionId);
    refresh_connection_buttons();
    status_label_->setText(QString("Loading schema for %1... (Cancel to abort)").arg(connectionItem->data(RoleBaseName).toString()));

    BridgeClient::instance()->send_command("list-databases", {connectionId},
        [this, connectionId](const QJsonObject& response) {
            // User cancelled or disconnected while the list was loading.
            if (!connected_connection_ids_.contains(connectionId)) {
                return;
            }
            stop_connection_loading_animation(connectionId);
            auto* connectionItem = connection_item(connectionId);
            if (!connectionItem) {
                return;
            }
            if (response.contains("error")) {
                connected_connection_ids_.remove(connectionId);
                connectionItem->setText(lith_mainwindow::connection_label(connectionItem));
                lith_mainwindow::apply_connection_status_icon(connectionItem, false);
                const auto err = response.value("error").toString();
                if (err.contains("cancelled", Qt::CaseInsensitive) || err.contains("exited", Qt::CaseInsensitive)) {
                    status_label_->setText("Connection cancelled");
                } else {
                    status_label_->setText("Connect failed");
                    QMessageBox::warning(this, "Connect Failed", err);
                }
                refresh_query_database_dropdowns();
                refresh_connection_buttons();
                return;
            }
            const auto name = connectionItem->data(RoleBaseName).toString();
            connectionItem->setText(lith_mainwindow::connection_label(connectionItem));
            lith_mainwindow::apply_connection_status_icon(connectionItem, true);
            QList<QStandardItem*> databases;
            for (const auto& value : response.value("data").toArray()) {
                auto* item = make_node(connectionItem, "database", value.toString());
                item->setIcon(lith_mainwindow::database_item_icon());
                item->setData(value.toString(), RoleDatabase);
                item->appendRow(placeholder(tr("Loading...")));
                databases.append(item);
            }
            set_branch_children(connectionItem, databases);
            current_connection_id_ = connectionId;
            current_connection_driver_ = connectionItem->data(RoleDriver).toString();
            sidebar_->tree_view()->expand(connectionItem->index());
            sidebar_->set_view_mode(ConnectionSidebarWidget::ViewMode::Content);
            setWindowTitle(QString("LitheDB - %1").arg(name));
            status_label_->setText(QString("Connected to %1").arg(name));
            refresh_query_database_dropdowns();
            refresh_connection_buttons();
        });
}

void MainWindow::remember_open_branches(QStandardItem* item)
{
    if (sidebar_->tree_view()->isExpanded(item->index())) {
        branches_to_reopen_.insert(node_path(item));
    }
    for (int row = 0; row < item->rowCount(); ++row) {
        remember_open_branches(item->child(row));
    }
}

/// Replaces the children of a branch without collapsing it or losing the current item.
void MainWindow::set_branch_children(QStandardItem* branch, const QList<QStandardItem*>& children)
{
    auto* tree = sidebar_->tree_view();
    const auto* current = connection_model_->itemFromIndex(tree->currentIndex());
    const auto selected = current && current->parent() == branch ? current->text() : QString();
    for (int row = 0; row < branch->rowCount(); ++row) {
        remember_open_branches(branch->child(row));
    }
    const int previous = branch->rowCount();
    for (auto* child : children) {
        branch->appendRow(child);
    }
    branch->removeRows(0, previous);
    for (auto* child : children) {
        if (!selected.isEmpty() && child->text() == selected) {
            tree->setCurrentIndex(child->index());
        }
    }
    sidebar_->apply_schema_filter(sidebar_->filter_edit()->text());
    // Expanding a branch loads it, and that may change the list of children.
    QList<QPersistentModelIndex> reopen;
    for (auto* child : children) {
        if (branches_to_reopen_.remove(node_path(child))) {
            reopen.append(child->index());
        }
    }
    for (const auto& index : reopen) {
        tree->expand(index);
    }
}

void MainWindow::load_branch(QStandardItem* item)
{
    const auto kind = item->data(RoleKind).toString();
    const auto driver = item->data(RoleDriver).toString();
    const auto database = item->data(RoleDatabase).toString();
    const auto connectionId = item->data(RoleConnectionId).toString();
    auto* tree = sidebar_->tree_view();

    if (kind == "schema" || (kind == "database" && driver != "PostgreSQL")) {
        item->setData(++branch_request_, RoleLoad);
        QList<QStandardItem*> groups;
        for (const auto& group : groups_of(driver)) {
            auto* node = make_node(item, "group", tr(group.label));
            node->setData(QString(group.name), RoleGroup);
            node->setIcon(lith_mainwindow::group_item_icon());
            node->appendRow(placeholder(tr("Loading...")));
            groups.append(node);
        }
        set_branch_children(item, groups);
        tree->expand(groups.first()->index());
        return;
    }

    QString command;
    QJsonArray args{connectionId, database};
    if (kind == "database") {
        command = "list-schemas";
    } else if (kind == "group") {
        command = "list-objects";
        args.append(item->data(RoleSchema).toString());
        args.append(item->data(RoleGroup).toString());
    } else {
        return;
    }
    const int request = ++branch_request_;
    item->setData(request, RoleLoad);
    BridgeClient::instance()->send_command(command, args,
        [this, request, kind, node = QPersistentModelIndex(item->index())](const QJsonObject& response) {
            auto* item = node.isValid() ? connection_model_->itemFromIndex(node) : nullptr;
            // A later request for the same branch replaces this one.
            if (!item || item->data(RoleLoad).toInt() != request) {
                return;
            }
            if (response.contains("error")) {
                const auto error = response.value("error").toString();
                auto* message = placeholder(tr("Could not load: %1").arg(error.simplified()));
                message->setToolTip(error);
                set_branch_children(item, {message});
                // Opening the branch again retries.
                item->setData(0, RoleLoad);
                return;
            }
            const auto data = response.value("data").toArray();
            if (kind == "database") {
                show_schemas(item, data);
            } else {
                show_objects(item, data);
            }
        });
}

void MainWindow::show_schemas(QStandardItem* database, const QJsonArray& data)
{
    QList<QStandardItem*> schemas;
    QList<QStandardItem*> own;
    for (const auto& value : data) {
        const auto schema = value.toObject();
        auto* item = make_node(database, "schema", schema.value("name").toString());
        item->setData(item->text(), RoleSchema);
        item->setIcon(lith_mainwindow::group_item_icon());
        item->appendRow(placeholder(tr("Loading...")));
        schemas.append(item);
        if (!schema.value("system").toBool()) {
            own.append(item);
        }
    }
    set_branch_children(database, schemas);
    if (own.size() == 1) {
        sidebar_->tree_view()->expand(own.first()->index());
    }
}

void MainWindow::show_objects(QStandardItem* group, const QJsonArray& data)
{
    QList<QStandardItem*> objects;
    for (const auto& value : data) {
        const auto object = value.toObject();
        const auto kind = object.value("kind").toString();
        const auto detail = object.value("detail").toString();
        auto label = object.value("name").toString();
        if (kind == "function" || kind == "procedure") {
            label += '(' + detail + ')';
        } else if (kind == "trigger") {
            label += tr(" on %1").arg(detail);
        }
        const bool hasRows = kind.endsWith("table") || kind.endsWith("view");
        auto* item = make_node(group, hasRows ? "table" : "object", label);
        item->setIcon(hasRows ? lith_mainwindow::table_item_icon() : lith_mainwindow::object_item_icon());
        item->setData(object, RoleObject);
        item->setToolTip(QString(label) + "\n" + QString(kind).replace('_', ' '));
        objects.append(item);
    }
    for (const auto& known : groups_of(group->data(RoleDriver).toString())) {
        if (group->data(RoleGroup).toString() == known.name) {
            group->setText(QString("%1 (%2)").arg(tr(known.label)).arg(objects.size()));
        }
    }
    if (objects.isEmpty()) {
        objects.append(placeholder(tr("None")));
    }
    set_branch_children(group, objects);
}

/// Reloads the branches that list the objects of one schema, if they are loaded.
void MainWindow::reload_schema_branches(const TableTarget& target)
{
    auto* connection = connection_item(target.connection_id);
    if (!connection) {
        return;
    }
    const std::function<void(QStandardItem*)> visit = [&](QStandardItem* item) {
        const bool group = item->data(RoleKind).toString() == "group";
        if (group && item->data(RoleLoad).toInt() != 0 && item->data(RoleDatabase).toString() == target.database
            && item->data(RoleSchema).toString() == target.schema) {
            load_branch(item);
        }
        for (int row = 0; !group && row < item->rowCount(); ++row) {
            visit(item->child(row));
        }
    };
    visit(connection);
}

void MainWindow::open_tree_item(const QStandardItem* item)
{
    const auto kind = item->data(RoleKind).toString();
    if (kind == "table") {
        load_table_content(target_of(item));
    } else if (kind == "object") {
        show_object_ddl(target_of(item), item->data(RoleObject).toJsonObject());
    }
}

void MainWindow::handle_schema_action(SchemaAction action, const QModelIndex& index)
{
    auto* item = connection_model_->itemFromIndex(index);
    if (!item) {
        return;
    }
    const auto target = target_of(item);
    switch (action) {
    case SchemaAction::Open:
        open_tree_item(item);
        break;
    case SchemaAction::ViewDdl:
        show_object_ddl(target, item->data(RoleObject).toJsonObject());
        break;
    case SchemaAction::NewTable:
        open_change_form(new CreateTableDialog(target, this));
        break;
    case SchemaAction::Export:
        open_export_dialog(target);
        break;
    case SchemaAction::Import:
        open_import_dialog(target);
        break;
    case SchemaAction::RenameTable: {
        bool accepted = false;
        const auto name = QInputDialog::getText(
            this, tr("Rename Table"), tr("New name for \"%1\":").arg(target.table), QLineEdit::Normal, target.table,
            &accepted).trimmed();
        if (accepted && !name.isEmpty() && name != target.table) {
            review_change(target, {{"action", "rename_table"}, {"table", target.reference()}, {"new_name", name}});
        }
        break;
    }
    case SchemaAction::TruncateTable:
        review_change(target, {{"action", "truncate_table"}, {"table", target.reference()}});
        break;
    case SchemaAction::DropTable:
        review_change(target, {{"action", "drop_table"}, {"table", target.reference()}});
        break;
    case SchemaAction::Refresh:
        load_branch(item);
        break;
    }
}

void MainWindow::open_sql_in_new_tab(const TableTarget& target, const QString& sql)
{
    auto* tab = create_query_tab();
    tab->set_preferred_target(target.connection_id, target.database);
    tab->editor()->setPlainText(sql);
    refresh_query_connection_dropdowns();
    refresh_query_database_dropdowns();
}

void MainWindow::show_object_ddl(const TableTarget& target, const QJsonObject& object)
{
    const auto name = object.value("name").toString();
    status_label_->setText(tr("Loading the definition of %1...").arg(name));
    BridgeClient::instance()->send_command("object-ddl", {target.connection_id, target.database, object},
        [this, target, object, name](const QJsonObject& response) {
            if (response.contains("error")) {
                status_label_->setText(tr("Could not load the definition"));
                QMessageBox::warning(this, tr("View DDL Failed"), response.value("error").toString());
                return;
            }
            status_label_->setText(tr("Definition of %1").arg(name));
            const auto kind = object.value("kind").toString().replace('_', ' ');
            auto* dialog = new SqlPreviewDialog(name, kind, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->set_sql(response.value("data").toString());
            connect(dialog, &SqlPreviewDialog::editRequested, this, [this, dialog, target](const QString& sql) {
                dialog->accept();
                open_sql_in_new_tab(target, sql);
            });
            dialog->open();
        });
}

/// Shows a form and reviews the change it describes each time the user asks for it.
void MainWindow::open_change_form(SchemaChangeDialog* form)
{
    form->setAttribute(Qt::WA_DeleteOnClose);
    connect(form, &SchemaChangeDialog::reviewRequested, this, [this, form]() {
        review_change(form->target(), form->change(), form);
    });
    form->open();
}

void MainWindow::open_foreign_key_form(const TableTarget& target, const QStringList& columns)
{
    auto* form = new ForeignKeyDialog(target, columns, this);
    const auto fetch = [form](const QString& command, const QJsonArray& args, auto&& show) {
        BridgeClient::instance()->send_command(command, args,
            [page = QPointer<ForeignKeyDialog>(form), show](const QJsonObject& response) {
                if (page && response.contains("error")) {
                    page->show_error(response.value("error").toString());
                } else if (page) {
                    show(page.data(), response);
                }
            });
    };
    connect(form, &ForeignKeyDialog::schemasRequested, this, [target, fetch]() {
        fetch("list-schemas", {target.connection_id, target.database},
            [](auto* page, const QJsonObject& response) { page->set_schemas(names(response)); });
    });
    connect(form, &ForeignKeyDialog::tablesRequested, this, [target, fetch](const QString& schema) {
        fetch("list-objects", {target.connection_id, target.database, schema, "tables"},
            [schema](auto* page, const QJsonObject& response) { page->set_tables(schema, names(response)); });
    });
    connect(form, &ForeignKeyDialog::columnsRequested, this, [target, fetch](const QString& schema, const QString& table) {
        const QJsonObject reference{{"schema", schema}, {"name", table}};
        fetch("table-structure", {target.connection_id, target.database, reference},
            [schema, table](auto* page, const QJsonObject& response) {
                const auto structure = response.value("data").toObject();
                page->set_referenced_columns(schema, table, names({{"data", structure.value("columns")}}));
            });
    });
    open_change_form(form);
    form->load();
}

void MainWindow::review_change(const TableTarget& target, const QJsonObject& change, SchemaChangeDialog* form)
{
    // The table is reloaded or closed afterwards, which would drop unsaved rows.
    if (!confirm_discard_rows(open_table_page(target))) {
        return;
    }
    if (form) {
        form->set_busy(true);
    }
    BridgeClient::instance()->send_command("build-ddl", {target.connection_id, target.database, change},
        [this, target, change, hasForm = form != nullptr, page = QPointer<SchemaChangeDialog>(form)](
            const QJsonObject& response) {
            if (hasForm && !page) {
                return;
            }
            if (page) {
                page->set_busy(false);
            }
            if (response.contains("error")) {
                const auto error = response.value("error").toString();
                if (page) {
                    page->show_error(error);
                } else {
                    QMessageBox::warning(this, tr("Cannot Make This Change"), error);
                }
                return;
            }
            open_change_preview(target, change, response.value("data").toArray(), page);
        });
}

void MainWindow::open_change_preview(
    const TableTarget& target, const QJsonObject& change, const QJsonArray& statements, SchemaChangeDialog* form)
{
    const auto action = change.value("action").toString();
    const bool destructive = action.startsWith("drop") || action == "truncate_table";
    QStringList path{connection_item(target.connection_id)
            ? connection_item(target.connection_id)->data(RoleBaseName).toString()
            : QString(),
        target.database, target.schema, target.table};
    path.removeAll(QString());

    auto* dialog = new SqlPreviewDialog(tr("Review SQL"), path.join(" / "), form ? static_cast<QWidget*>(form) : this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->make_runnable(tr("Run"), destructive);
    const auto show = [](SqlPreviewDialog* page, const QJsonArray& list) {
        QStringList sql;
        for (const auto& value : list) {
            sql.append(value.toString());
        }
        page->set_statements(sql);
    };
    show(dialog, statements);

    QStringList warnings;
    if (action == "drop_table") {
        warnings.append(tr("This permanently deletes the table and all of its rows."));
    } else if (action == "truncate_table") {
        warnings.append(tr("This permanently deletes every row of the table."));
    } else if (action == "drop_column") {
        warnings.append(tr("This permanently deletes the column and its values."));
    }
    for (const auto& state : query_tab_states_) {
        if (state.widget->has_open_transaction()
            && state.widget->connection_combo()->currentData().toString() == target.connection_id) {
            warnings.append(tr("\"%1\" has an open transaction. This change may have to wait until you commit or "
                               "roll it back.").arg(state.widget->property("baseTitle").toString()));
        }
    }
    dialog->show_warning(warnings.join('\n'));

    if (action == "drop_table" && target.driver == "PostgreSQL") {
        auto* cascade = dialog->add_option(tr("Also drop the objects that depend on it (CASCADE)"));
        connect(cascade, &QCheckBox::toggled, dialog, [dialog, target, change, cascade, show](bool checked) {
            auto edited = change;
            edited.insert("cascade", checked);
            BridgeClient::instance()->send_command("build-ddl", {target.connection_id, target.database, edited},
                [page = QPointer<SqlPreviewDialog>(dialog), cascade, checked, show](const QJsonObject& response) {
                    if (!page || cascade->isChecked() != checked) {
                        return;
                    }
                    page->show_error(response.value("error").toString());
                    show(page, response.value("data").toArray());
                });
        });
    }

    connect(dialog, &SqlPreviewDialog::editRequested, this,
        [this, dialog, target, page = QPointer<SchemaChangeDialog>(form)](const QString& sql) {
            dialog->accept();
            if (page) {
                page->accept();
            }
            open_sql_in_new_tab(target, sql);
        });
    const auto session = QString("job-%1").arg(++next_job_number_);
    connect(dialog, &SqlPreviewDialog::stopRequested, this, [session]() {
        BridgeClient::instance()->send_command("cancel-query", {session}, nullptr);
    });
    connect(dialog, &SqlPreviewDialog::runRequested, this,
        [this, dialog, target, change, session, form = QPointer<SchemaChangeDialog>(form)]() {
            dialog->show_error(QString());
            dialog->set_running(true);
            BridgeClient::instance()->send_command("run-ddl",
                {target.connection_id, target.database, QJsonArray::fromStringList(dialog->statements()), session},
                [this, page = QPointer<SqlPreviewDialog>(dialog), form, target, change](const QJsonObject& response) {
                    if (page) {
                        page->set_running(false);
                    }
                    if (response.contains("error")) {
                        // MySQL may have applied a part, so the tree is read again either way.
                        reload_schema_branches(target);
                        status_label_->setText(tr("Schema change failed"));
                        if (page) {
                            page->show_error(response.value("cancelled").toBool()
                                    ? tr("Stopped. The change was not applied.")
                                    : response.value("error").toString());
                        }
                        return;
                    }
                    if (page) {
                        page->accept();
                    }
                    if (form) {
                        form->accept();
                    }
                    finish_change(target, change);
                });
        });
    dialog->open();
}

/// Brings the tree, the completions and the open tabs up to date after a schema change.
void MainWindow::finish_change(const TableTarget& target, const QJsonObject& change)
{
    status_label_->setText(tr("Schema change completed"));
    invalidate_completions(target.connection_id);
    for (const auto& state : query_tab_states_) {
        refresh_completions(state.widget);
    }
    const auto action = change.value("action").toString();
    if (action.endsWith("_table")) {
        reload_schema_branches(target);
    }

    auto* page = open_table_page(target);
    if (!page) {
        return;
    }
    if (action == "drop_table" || action == "rename_table") {
        data_tabs_->removeTab(data_tabs_->indexOf(page));
        page->deleteLater();
        if (data_tabs_->count() == 0) {
            data_stack_->setCurrentIndex(0);
        } else {
            sync_current_table_page();
        }
        if (action == "rename_table") {
            auto renamed = target;
            renamed.table = change.value("new_name").toString();
            load_table_content(renamed);
        }
        return;
    }
    if (action == "drop_column" || change.contains("new_name")) {
        page->data_widget()->forget_column(change.value("column").toString());
    }
    load_table_page(page);
}
