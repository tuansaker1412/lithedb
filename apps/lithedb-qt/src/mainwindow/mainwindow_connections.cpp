#include "../mainwindow.h"
#include "../dialogs/connection_dialog.h"
#include "../dialogs/create_database_dialog.h"
#include "../dialogs/drop_database_dialog.h"

#include "../components/sidebar/connection_sidebar_widget.h"
#include "../components/query/query_editor_tab_widget.h"
#include "../components/table/table_page_widget.h"
#include "../components/table/table_data_widget.h"
#include "mainwindow_shared.h"

#include "../bridge_client.h"
#include "../models/connection_tree_roles.h"
#include "../models/preferences.h"
#include "../components/welcome_widget.h"
#include "../icons.h"
#include "../theme.h"

#include <QComboBox>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>

#include <utility>

using namespace lith_mainwindow;
using namespace lith_models;

namespace {

constexpr auto CollapsedFolders = "sidebar/collapsedFolders";

QIcon connection_icon(const QStandardItem* item)
{
    const auto options = item->data(RoleSettings).toJsonObject().value("options").toObject();
    return lith_theme::connection_mark(options.value("color").toString());
}

} // namespace

bool MainWindow::is_connected(const QString& connectionId) const
{
    return connected_connection_ids_.contains(connectionId);
}

QStandardItem* MainWindow::selected_connection_item() const
{
    if (!sidebar_ || !connection_model_) {
        return nullptr;
    }
    auto* item = connection_model_->itemFromIndex(sidebar_->tree_view()->currentIndex());
    if (!item) {
        return nullptr;
    }
    while (item && item->data(RoleKind).toString() != "connection") {
        item = item->parent();
    }
    return item;
}

void MainWindow::refresh_connection_buttons()
{
    const auto* item = selected_connection_item();
    const auto selectedConnectionId = item ? item->data(RoleConnectionId).toString() : QString();
    const bool hasSelection = !selectedConnectionId.isEmpty();
    const bool isActive = hasSelection && connected_connection_ids_.contains(selectedConnectionId);
    const bool isConnecting = hasSelection && loading_connections_.contains(selectedConnectionId);
    sidebar_->set_connection_actions_enabled(hasSelection, isActive, isConnecting);
    welcome_->set_connected(isActive && !isConnecting);
}

void MainWindow::open_connection_dialog(const QString& connectionId, const QString& driver)
{
    QJsonObject initial;
    if (!driver.isEmpty()) {
        initial.insert("driver", driver);
    }
    if (!connectionId.isEmpty()) {
        const auto* item = connection_item(connectionId);
        if (!item) {
            status_label_->setText(tr("Connection not found"));
            return;
        }
        initial = item->data(RoleSettings).toJsonObject();
        if (!confirm_discard_transactions(connectionId, tr("Editing this connection"))) {
            return;
        }
    }
    QStringList folders;
    for (const auto* item : connection_items()) {
        const auto folder = item->data(RoleSettings).toJsonObject().value("options").toObject().value("folder").toString();
        if (!folder.isEmpty() && !folders.contains(folder)) {
            folders.append(folder);
        }
    }
    folders.sort(Qt::CaseInsensitive);
    ConnectionDialog dialog(initial, folders, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const auto saved = dialog.saved();
    // A new name, color or folder leaves the connection and its tabs alone.
    const bool closed = is_connected(connectionId) && saved.value("reconnect").toBool();
    if (closed) {
        close_connection(connectionId);
    }
    load_connections();
    const auto name = saved.value("name").toString();
    status_label_->setText(closed
            ? tr("Connection \"%1\" updated. Connect again to use it.").arg(name)
            : tr("Connection \"%1\" saved.").arg(name));
}

void MainWindow::load_connections()
{
    status_label_->setText(tr("Loading connections..."));
    if (connection_model_->rowCount() == 0) {
        sidebar_->set_view_mode(ConnectionSidebarWidget::ViewMode::Loading);
    }
    BridgeClient::instance()->send_command("list-connections", {}, [this](const QJsonObject& response) {
        const auto data = response.value("data");
        if (response.contains("error") || !data.isArray()) {
            status_label_->setText(tr("Failed to load connections"));
            refresh_connection_buttons();
            sidebar_->set_view_mode(connection_model_->rowCount() == 0
                    ? ConnectionSidebarWidget::ViewMode::Empty
                    : ConnectionSidebarWidget::ViewMode::Content);
            return;
        }
        const auto* selected = selected_connection_item();
        const auto selectedId = selected ? selected->data(RoleConnectionId).toString() : QString();
        for (auto* item : connection_items()) {
            remember_open_branches(item);
        }
        connection_model_->clear();
        const auto list = data.toArray();
        show_connections(list);
        if (auto* item = connection_item(selectedId)) {
            sidebar_->tree_view()->setCurrentIndex(item->index());
        }
        show_welcome_connections();
        refresh_query_connection_dropdowns();
        refresh_query_database_dropdowns();
        status_label_->setText(list.isEmpty() ? tr("No connections") : tr("Loaded %1 connection(s)").arg(list.size()));
        refresh_connection_buttons();
        sidebar_->set_view_mode(
            list.isEmpty() ? ConnectionSidebarWidget::ViewMode::Empty : ConnectionSidebarWidget::ViewMode::Content);
        // The new items of open connections have no databases below them yet.
        for (const auto& connectionId : std::as_const(connected_connection_ids_)) {
            if (connection_item(connectionId)) {
                load_schema_for_connection(connectionId);
            }
        }
        if (!std::exchange(auto_connect_done_, true) && preferences::auto_connect()) {
            sidebar_->open_connection(QSettings().value(preferences::LastConnectedKey).toString());
        }
    });
}

/// Fills the tree: folders by name, then the connections without a folder in their saved order.
void MainWindow::show_connections(const QJsonArray& connections)
{
    QMap<QString, QStandardItem*> folders;
    QList<QStandardItem*> loose;
    for (const auto& value : connections) {
        const auto settings = value.toObject();
        auto* item = new QStandardItem;
        item->setData("connection", RoleKind);
        item->setData(settings, RoleSettings);
        item->setData(settings.value("id").toString(), RoleConnectionId);
        item->setData(settings.value("database").toString(), RoleDatabase);
        item->setData(settings.value("driver").toString(), RoleDriver);
        item->setData(settings.value("name").toString(), RoleBaseName);
        item->setText(lith_mainwindow::connection_label(item));
        lith_mainwindow::apply_connection_status_icon(item, is_connected(settings.value("id").toString()));
        const auto folder = settings.value("options").toObject().value("folder").toString();
        if (folder.isEmpty()) {
            loose.append(item);
            continue;
        }
        auto*& parent = folders[folder.toLower() + '\n' + folder];
        if (!parent) {
            parent = new QStandardItem(folder);
            parent->setData("folder", RoleKind);
        }
        parent->appendRow(item);
    }
    const auto collapsed = QSettings().value(CollapsedFolders).toStringList();
    for (auto* folder : std::as_const(folders)) {
        connection_model_->appendRow(folder);
        sidebar_->tree_view()->setExpanded(folder->index(), !collapsed.contains(folder->text()));
    }
    for (auto* item : loose) {
        connection_model_->appendRow(item);
    }
}

void MainWindow::refresh_query_connection_dropdowns()
{
    for (auto& tab : query_tab_states_) {
        if (!tab.widget) {
            continue;
        }

        auto* connectionCombo = tab.widget->connection_combo();
        const auto selectedConnectionId = connectionCombo->currentData().toString();
        const QSignalBlocker blocker(*connectionCombo);
        connectionCombo->clear();
        for (auto* item : connection_items()) {
            connectionCombo->addItem(connection_icon(item), item->data(RoleBaseName).toString(), item->data(RoleConnectionId));
        }
        for (const auto& connectionId : {tab.widget->preferred_connection(), selectedConnectionId}) {
            const int restoredIndex = connectionId.isEmpty() ? -1 : connectionCombo->findData(connectionId);
            if (restoredIndex >= 0) {
                connectionCombo->setCurrentIndex(restoredIndex);
                break;
            }
        }
    }
    show_connection_colors();
}

/// Gives the icon of every tab the color of its connection.
void MainWindow::show_connection_colors()
{
    QHash<QString, QJsonObject> settings;
    for (const auto* item : connection_items()) {
        settings.insert(item->data(RoleConnectionId).toString(),
            item->data(RoleSettings).toJsonObject().value("options").toObject());
    }
    for (int index = 0; index < tabs_->count(); ++index) {
        auto* page = tabs_->widget(index);
        auto* query = query_tab_for_page(page);
        const auto id = query ? query->connection_combo()->currentData().toString() : page->property("connectionId").toString();
        const auto options = settings.value(id);
        const auto color = lith_theme::connection_color(options.value("color").toString());
        const auto name = query ? "code" : "table";
        tabs_->setTabIcon(index, color.isValid() ? lith_ui::icon(name, color) : lith_ui::icon(name, lith_ui::IconTone::Muted));
        if (query) {
            query->set_read_only(options.value("read_only").toBool());
        }
    }
}

void MainWindow::refresh_query_database_dropdowns()
{
    for (auto& tab : query_tab_states_) {
        if (!tab.widget) {
            continue;
        }

        auto* connectionCombo = tab.widget->connection_combo();
        auto* databaseCombo = tab.widget->database_combo();
        const auto selectedConnectionId = connectionCombo->currentData().toString();
        const auto previousDatabase = databaseCombo->currentText();
        const QSignalBlocker blocker(*databaseCombo);
        databaseCombo->clear();
        const bool enabled = !connected_connection_ids_.isEmpty() && connected_connection_ids_.contains(selectedConnectionId);
        const auto set_available = [&](bool available) {
            databaseCombo->setProperty("hasDatabases", available);
            databaseCombo->setEnabled(available && tab.widget->can_switch_database());
        };
        set_available(enabled);
        if (!enabled) {
            databaseCombo->addItem(tr("Connect first"));
            continue;
        }

        QList<QString> databaseNames;
        for (auto* connectionItem : connection_items()) {
            if (!connectionItem || connectionItem->data(RoleConnectionId).toString() != selectedConnectionId) {
                continue;
            }
            for (int childRow = 0; childRow < connectionItem->rowCount(); ++childRow) {
                auto* dbItem = connectionItem->child(childRow);
                if (dbItem) {
                    databaseNames.append(dbItem->text());
                }
            }
            break;
        }

        if (databaseNames.isEmpty()) {
            databaseCombo->addItem(tr("No databases loaded"));
            set_available(false);
            continue;
        }

        for (const auto& databaseName : databaseNames) {
            databaseCombo->addItem(databaseName);
        }

        for (const auto& database : {tab.widget->preferred_database(), previousDatabase}) {
            const int restoredIndex = database.isEmpty() ? -1 : databaseCombo->findText(database);
            if (restoredIndex >= 0) {
                databaseCombo->setCurrentIndex(restoredIndex);
                break;
            }
        }
        refresh_completions(tab.widget);
    }
}

void MainWindow::delete_selected_connection()
{
    auto* item = selected_connection_item();
    if (!item) {
        status_label_->setText(tr("Select a connection first"));
        return;
    }
    const auto connectionId = item->data(RoleConnectionId).toString();
    const auto connectionName = item->data(RoleBaseName).toString();
    if (!confirm_discard_transactions(connectionId, tr("Deleting this connection"))) {
        return;
    }
    const auto button = QMessageBox::warning(
        this, "Delete Connection",
        QString("Delete \"%1\" from saved connections?\n\nThis removes the saved profile and stored password.").arg(connectionName),
        QMessageBox::Cancel | QMessageBox::Yes, QMessageBox::Cancel
    );
    if (button != QMessageBox::Yes) {
        return;
    }
    status_label_->setText(tr("Deleting %1...").arg(connectionName));
    BridgeClient::instance()->send_command("delete-connection", {connectionId},
        [this, connectionId, connectionName](const QJsonObject& response) {
            if (response.contains("error")) {
                const auto err = response.value("error").toString();
                show_notice(tr("Delete Connection"),
                    err.isEmpty() ? tr("Failed to delete the connection.") : err);
                status_label_->setText(tr("Delete failed"));
                return;
            }
            if (is_connected(connectionId)) {
                close_connection(connectionId);
            }
            load_connections();
            status_label_->setText(QString("Deleted connection \"%1\".").arg(connectionName));
        }
    );
}

void MainWindow::connect_selected_connection()
{
    auto* item = selected_connection_item();
    if (!item) {
        status_label_->setText(tr("Select a connection first"));
        return;
    }
    const auto connectionId = item->data(RoleConnectionId).toString();
    if (connectionId.isEmpty()) {
        status_label_->setText(tr("Invalid connection"));
        return;
    }
    if (connected_connection_ids_.contains(connectionId)) {
        status_label_->setText(tr("Already connected"));
        return;
    }
    if (loading_connections_.contains(connectionId)) {
        status_label_->setText(tr("Already connecting"));
        return;
    }
    start_connection_loading_animation(connectionId);
    refresh_connection_buttons();
    status_label_->setText(tr("Connecting to %1... (Cancel to abort)").arg(item->data(RoleBaseName).toString()));
    send_connect(connectionId);
}

void MainWindow::send_connect(const QString& connectionId, const QString& trustedFingerprint)
{
    BridgeClient::instance()->send_command("connect-connection", {connectionId, trustedFingerprint},
        [this, connectionId](const QJsonObject& response) {
            // Cancelled or superseded: ignore late/error responses after user aborted.
            if (!loading_connections_.contains(connectionId)
                && !connected_connection_ids_.contains(connectionId)) {
                if (!response.contains("error")) {
                    BridgeClient::instance()->send_command(
                        "disconnect-connection", {connectionId}, nullptr);
                }
                return;
            }
            const auto hostKey = response.value("host_key").toObject();
            if (!hostKey.isEmpty() && ConnectionDialog::confirm_host_key(this, hostKey)) {
                // The user may have cancelled while the question was open.
                if (loading_connections_.contains(connectionId)) {
                    send_connect(connectionId, hostKey.value("fingerprint").toString());
                }
                return;
            }
            if (response.contains("error")) {
                stop_connection_loading_animation(connectionId);
                if (auto* item = connection_item(connectionId)) {
                    item->setText(lith_mainwindow::connection_label(item));
                    lith_mainwindow::apply_connection_status_icon(item, false);
                }
                const auto err = response.value("error").toString();
                const bool cancelled = !hostKey.isEmpty() || err.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive)
                    || err.contains(QStringLiteral("exited"), Qt::CaseInsensitive);
                if (cancelled) {
                    status_label_->setText(tr("Connection cancelled"));
                } else {
                    status_label_->setText(tr("Connect failed"));
                    show_notice(tr("Connect Failed"),
                        err.isEmpty() ? tr("Could not connect to the selected database.") : err);
                }
                sidebar_->set_view_mode(ConnectionSidebarWidget::ViewMode::Content);
                refresh_connection_buttons();
                return;
            }
            connected_connection_ids_.insert(connectionId);
            QSettings().setValue(preferences::LastConnectedKey, connectionId);
            load_schema_for_connection(connectionId);
        }
    );
}

void MainWindow::disconnect_active_connection()
{
    auto* item = selected_connection_item();
    if (!item) {
        status_label_->setText(tr("Select a connection to disconnect"));
        return;
    }
    const auto connectionId = item->data(RoleConnectionId).toString();
    const bool isConnecting = loading_connections_.contains(connectionId);
    const bool isActive = connected_connection_ids_.contains(connectionId);
    if (!isConnecting && !isActive) {
        status_label_->setText(tr("This connection is not connected"));
        return;
    }

    // Abort in-flight connect without restarting the whole bridge process.
    // cancel-connect flags the worker + disconnects pool entry; other connections stay warm.
    if (isConnecting) {
        stop_connection_loading_animation(connectionId);
        connected_connection_ids_.remove(connectionId);
        close_tabs_for_connection(connectionId);
        if (current_connection_id_ == connectionId) {
            current_connection_id_.clear();
            current_connection_driver_.clear();
            current_database_.clear();
            current_table_.clear();
        }
        item->setText(lith_mainwindow::connection_label(item));
        lith_mainwindow::apply_connection_status_icon(item, false);
        item->removeRows(0, item->rowCount());
        BridgeClient::instance()->send_command(
            QStringLiteral("cancel-connect"), {connectionId}, nullptr);
        status_label_->setText(tr("Cancelled connecting to %1").arg(item->data(RoleBaseName).toString()));
        sidebar_->set_view_mode(ConnectionSidebarWidget::ViewMode::Content);
        refresh_query_database_dropdowns();
        refresh_connection_buttons();
        return;
    }

    close_connection(connectionId);
}

void MainWindow::close_connection(const QString& connectionId)
{
    stop_connection_loading_animation(connectionId);
    connected_connection_ids_.remove(connectionId);
    reset_transactions(connectionId);
    invalidate_completions(connectionId);
    close_tabs_for_connection(connectionId);
    BridgeClient::instance()->send_command("disconnect-connection", {connectionId}, nullptr);
    if (current_connection_id_ == connectionId) {
        current_connection_id_.clear();
        current_connection_driver_.clear();
        current_database_.clear();
        current_table_.clear();
    }
    if (auto* item = connection_item(connectionId)) {
        item->setText(lith_mainwindow::connection_label(item));
        lith_mainwindow::apply_connection_status_icon(item, false);
        item->removeRows(0, item->rowCount());
        status_label_->setText(tr("Disconnected from %1").arg(item->data(RoleBaseName).toString()));
    }
    if (connected_connection_ids_.isEmpty()) {
        setWindowTitle("LitheDB");
    }
    refresh_query_database_dropdowns();
    refresh_connection_buttons();
}

void MainWindow::close_tabs_for_connection(const QString& connectionId)
{
    if (connectionId.isEmpty()) return;
    for (int index = tabs_->count() - 1; index >= 0; --index) {
        auto* page = tabs_->widget(index);
        if (!page) continue;
        if (page->property("connectionId").toString() != connectionId) continue;
        tabs_->removeTab(index);
        page->deleteLater();
    }
    update_workspace();
    sync_current_table_page();
}

void MainWindow::start_connection_loading_animation(const QString& connectionId)
{
    auto* item = connection_item(connectionId);
    if (!item) return;
    stop_connection_loading_animation(connectionId);
    LoadingConnection lc;
    lc.rotationAngle = 0;
    lc.dotTick = 0;
    lc.baseName = item->data(RoleBaseName).toString();
    loading_connections_.insert(connectionId, lc);
    item->setIcon(lith_mainwindow::rotated_connection_loading_icon(0));
    item->setToolTip(tr("Connecting... Click Cancel to abort"));
    if (!loading_animation_timer_) {
        loading_animation_timer_ = new QTimer(this);
        connect(loading_animation_timer_, &QTimer::timeout, this, [this]() {
            for (auto it = loading_connections_.begin(); it != loading_connections_.end(); ++it) {
                auto& lc = it.value();
                auto* item = connection_item(it.key());
                if (!item) continue;
                lc.rotationAngle = (lc.rotationAngle + 30) % 360;
                item->setIcon(lith_mainwindow::rotated_connection_loading_icon(lc.rotationAngle));
            }
        });
    }
    if (!loading_animation_timer_->isActive()) {
        loading_animation_timer_->start(150);
    }
}

void MainWindow::stop_connection_loading_animation(const QString& connectionId)
{
    loading_connections_.remove(connectionId);
    if (loading_connections_.isEmpty() && loading_animation_timer_) {
        loading_animation_timer_->stop();
    }
    refresh_connection_buttons();
}

QStandardItem* MainWindow::target_connection(const QString& connectionId)
{
    auto* item = connectionId.isEmpty() ? selected_connection_item() : connection_item(connectionId);
    if (!item || !is_connected(item->data(RoleConnectionId).toString())) {
        show_notice(tr("No Active Connection"), tr("Select a connected server in the sidebar first."));
        return nullptr;
    }
    if (item->data(RoleSettings).toJsonObject().value("options").toObject().value("read_only").toBool()) {
        show_notice(tr("Read-Only Connection"),
            tr("\"%1\" is read-only. Turn that off in the connection settings to make changes.")
                .arg(item->data(RoleBaseName).toString()));
        return nullptr;
    }
    return item;
}

void MainWindow::create_database_dialog(const QString& connectionId)
{
    const auto* conn_item = target_connection(connectionId);
    if (!conn_item) return;
    const auto targetConnectionId = conn_item->data(RoleConnectionId).toString();
    const auto driver = conn_item->data(RoleDriver).toString();
    if (driver == "SQLite") {
        show_notice(tr("SQLite Not Supported"),
            tr("A SQLite database is a file. Create a new connection to use another one."));
        return;
    }
    CreateDatabaseDialog dialog(this);
    dialog.set_connection_info(conn_item->data(RoleBaseName).toString(), driver);
    if (dialog.exec() == QDialog::Accepted) {
        const auto db_name = dialog.database_name();
        BridgeClient::instance()->send_command("create-database",
            {targetConnectionId, db_name},
            [this, db_name](const QJsonObject& response) {
                if (!response.contains("error")) {
                    status_label_->setText(tr("Database '%1' created successfully").arg(db_name));
                    refresh_schema();
                } else {
                    QString error = response.value("error").toString().trimmed();
                    show_notice(tr("Create Database Failed"),
                        error.isEmpty() ? tr("Failed to create database.") : error);
                }
            }
        );
    }
}

void MainWindow::drop_database_dialog(const QString& connectionId, const QString& databaseName)
{
    const auto* conn_item = target_connection(connectionId);
    if (!conn_item) return;
    const auto targetConnectionId = conn_item->data(RoleConnectionId).toString();
    const auto driver = conn_item->data(RoleDriver).toString();
    if (driver == "SQLite") {
        show_notice(tr("SQLite Not Supported"),
            tr("A SQLite database is a file. Delete the file to remove it."));
        return;
    }
    QString targetDb = databaseName;
    if (targetDb.isEmpty()) {
        targetDb = sidebar_->shown_database(targetConnectionId);
    }
    if (targetDb.isEmpty()) {
        show_notice(tr("No Database Selected"),
            tr("Please select a database in the sidebar to drop."));
        return;
    }
    QString conn_name = conn_item->data(RoleBaseName).toString();
    DropDatabaseDialog dialog(this);
    dialog.set_database_info(targetDb, conn_name, driver);
    if (dialog.exec() == QDialog::Accepted) {
        BridgeClient::instance()->send_command("drop-database",
            {targetConnectionId, targetDb},
            [this, targetDb](const QJsonObject& response) {
                if (!response.contains("error")) {
                    status_label_->setText(tr("Database '%1' dropped successfully").arg(targetDb));
                    refresh_schema();
                } else {
                    QString error = response.value("error").toString().trimmed();
                    show_notice(tr("Drop Database Failed"),
                        error.isEmpty() ? tr("Failed to drop database.") : error);
                }
            }
        );
    }
}

void MainWindow::seed_sidebar()
{
    connection_model_ = sidebar_->model();
    auto* tree = sidebar_->tree_view();
    tree->header()->hide();
    connect(tree->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex&, const QModelIndex&) {
        refresh_connection_buttons();
    });
    connect(tree, &QTreeView::doubleClicked, this, [this](const QModelIndex& index) {
        auto* item = connection_model_->itemFromIndex(index);
        if (!item) return;
        open_tree_item(item);
        if (item->data(RoleKind).toString() == "connection"
            && !connected_connection_ids_.contains(item->data(RoleConnectionId).toString())) {
            connect_selected_connection();
        }
    });
    connect(sidebar_, &ConnectionSidebarWidget::refreshSchemaRequested, this, [this]() { refresh_schema(); });
    connect(sidebar_, &ConnectionSidebarWidget::addConnectionRequested, this, [this]() { open_connection_dialog(); });
    connect(sidebar_, &ConnectionSidebarWidget::editConnectionRequested, this, [this]() {
        if (const auto* item = selected_connection_item()) {
            open_connection_dialog(item->data(RoleConnectionId).toString());
        } else {
            status_label_->setText(tr("Select a connection to edit"));
        }
    });
    connect(sidebar_, &ConnectionSidebarWidget::deleteConnectionRequested, this, [this]() { delete_selected_connection(); });
    connect(sidebar_, &ConnectionSidebarWidget::connectRequested, this, [this]() { connect_selected_connection(); });
    connect(sidebar_, &ConnectionSidebarWidget::disconnectRequested, this, [this]() {
        const auto* item = selected_connection_item();
        const auto connectionId = item ? item->data(RoleConnectionId).toString() : QString();
        if (connectionId.isEmpty() || confirm_discard_transactions(connectionId, tr("Disconnecting"))) {
            disconnect_active_connection();
        }
    });
    connect(sidebar_, &ConnectionSidebarWidget::createDatabaseRequested, this, [this](const QString& connectionId) {
        create_database_dialog(connectionId);
    });
    connect(sidebar_, &ConnectionSidebarWidget::dropDatabaseRequested, this, [this](const QString& connectionId, const QString& databaseName) {
        drop_database_dialog(connectionId, databaseName);
    });
    connect(sidebar_, &ConnectionSidebarWidget::historyRequested, this, &MainWindow::show_history_dialog);
    connect(sidebar_, &ConnectionSidebarWidget::preferencesRequested, this, &MainWindow::show_preferences_dialog);
    connect(sidebar_, &ConnectionSidebarWidget::schemaActionRequested, this, &MainWindow::handle_schema_action);
    connect(tree, &QTreeView::expanded, this, [this](const QModelIndex& index) {
        auto* item = connection_model_->itemFromIndex(index);
        if (item && item->data(RoleLoad).toInt() == 0) {
            load_branch(item);
        }
    });
    const auto remember_folder = [this](const QModelIndex& index, bool collapsed) {
        if (index.data(RoleKind).toString() != "folder") {
            return;
        }
        QSettings settings;
        auto folders = settings.value(CollapsedFolders).toStringList();
        folders.removeAll(index.data().toString());
        if (collapsed) {
            folders.append(index.data().toString());
        }
        settings.setValue(CollapsedFolders, folders);
    };
    connect(tree, &QTreeView::expanded, this, [remember_folder](const auto& index) { remember_folder(index, false); });
    connect(tree, &QTreeView::collapsed, this, [remember_folder](const auto& index) { remember_folder(index, true); });
    refresh_connection_buttons();
}
