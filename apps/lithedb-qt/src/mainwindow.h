#pragma once

#include "models/query_tab_state.h"
#include "models/schema_action.h"
#include "models/sql_completion.h"
#include "models/table_target.h"

#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QMap>
#include <QPointer>
#include <QSet>
#include <QString>
#include <functional>
#include <memory>
#include <vector>

class QAbstractItemModel;
class QApplication;
class QCloseEvent;
class QEvent;
class QJsonArray;
class QLabel;
class QModelIndex;
class QObject;
class QProgressBar;
class QSplitter;
class QStandardItem;
class QTabWidget;
class QTableView;
class QTimer;
class QStackedWidget;
class QStandardItemModel;
class QWidget;
class QPoint;
class ConnectionSidebarWidget;
class NoticeBar;
class QueryEditorTabWidget;
class QueryResultWidget;
class SchemaChangeDialog;
class TablePageWidget;
class TransferDialog;
class WelcomeWidget;
struct StatementRun;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    bool eventFilter(QObject* watched, QEvent* event) override;

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void build_menus();
    void build_central_layout();
    void seed_sidebar();
    void seed_tabs();
    /// Shows the welcome page when no tab is open.
    void update_workspace();
    void close_tab(int index);
    void show_welcome_connections();
    /// Reports a problem above the tabs. Use a message box only when the user has to decide something.
    void show_notice(const QString& title, const QString& text);
    QueryEditorTabWidget* create_query_tab(const QString& title = QString());
    /// Opens an SQL tab for the connection and database shown in the sidebar.
    QueryEditorTabWidget* create_query_tab_here();
    enum class RunMode { Current, Script };
    void run_query(QWidget* page, RunMode mode);
    void run_next_statement(const std::shared_ptr<StatementRun>& run);
    void finish_statement_run(const std::shared_ptr<StatementRun>& run, const QString& summary);
    QueryResultWidget* query_result_page(const StatementRun& run, const QString& title);
    void end_transaction(QueryEditorTabWidget* tab, const QString& command, std::function<void()> done = {});
    void toggle_autocommit(QueryEditorTabWidget* tab, bool enabled);
    /// Asks before an action that would roll back open transactions. An empty id means every connection.
    bool confirm_discard_transactions(const QString& connectionId, const QString& action);
    void reset_transactions(const QString& connectionId);

    void build_query_menu();
    void open_sql_file();
    void open_sql_path(const QString& path);
    bool save_query_tab(QueryEditorTabWidget* tab, bool chooseName);
    void update_query_tab_title(QueryEditorTabWidget* tab);
    void format_query(QueryEditorTabWidget* tab);
    void show_history_dialog();
    QString connection_driver(const QString& connectionId) const;
    void refresh_completions(QueryEditorTabWidget* tab);
    void invalidate_completions(const QString& connectionId);
    void restore_workspace();
    void schedule_workspace_save();
    void save_workspace();
    void stop_query_for_page(QWidget* page);
    void refresh_schema();
    void show_preferences_dialog();
    void show_about_dialog();
    void show_shortcuts_dialog();
    QueryEditorTabWidget* current_query_tab();
    QueryEditorTabWidget* query_tab_for_page(QWidget* page);
    void remove_query_tab_page(QWidget* page);
    void load_connections();
    void refresh_query_connection_dropdowns();
    void refresh_query_database_dropdowns();
    void refresh_connection_buttons();
    void connect_selected_connection();
    void disconnect_active_connection();
    void close_connection(const QString& connectionId);
    void show_connections(const QJsonArray& connections);
    void open_connection_dialog(const QString& connectionId = QString(), const QString& driver = QString());
    void delete_selected_connection();
    void create_database_dialog(const QString& connectionId = QString());
    void drop_database_dialog(const QString& connectionId = QString(), const QString& databaseName = QString());
    /// Every connection of the tree, inside and outside of folders.
    QList<QStandardItem*> connection_items() const;
    QStandardItem* connection_item(const QString& connectionId) const;
    /// The connection a command applies to: the given one, or the selected one. It has to be connected.
    QStandardItem* target_connection(const QString& connectionId);
    void send_connect(const QString& connectionId, const QString& trustedFingerprint = QString());
    void show_connection_colors();
    void load_schema_for_connection(const QString& connectionId);
    void load_branch(QStandardItem* item);
    void set_branch_children(QStandardItem* branch, const QList<QStandardItem*>& children);
    void remember_open_branches(QStandardItem* item);
    void show_schemas(QStandardItem* database, const QJsonArray& data);
    void show_objects(QStandardItem* group, const QJsonArray& data);
    void reload_schema_branches(const lith_models::TableTarget& target);
    void open_tree_item(const QStandardItem* item);
    void handle_schema_action(lith_models::SchemaAction action, const QModelIndex& index);
    void open_sql_in_new_tab(const lith_models::TableTarget& target, const QString& sql);
    void show_object_ddl(const lith_models::TableTarget& target, const QJsonObject& object);
    void open_change_form(SchemaChangeDialog* form);
    void open_foreign_key_form(const lith_models::TableTarget& target, const QStringList& columns);
    /// Asks the bridge for the SQL of a change and shows it. Nothing runs before the user confirms.
    void review_change(
        const lith_models::TableTarget& target, const QJsonObject& change, SchemaChangeDialog* form = nullptr);
    void open_change_preview(
        const lith_models::TableTarget& target,
        const QJsonObject& change,
        const QJsonArray& statements,
        SchemaChangeDialog* form
    );
    void finish_change(const lith_models::TableTarget& target, const QJsonObject& change);
    void copy_query_result_cell(QueryResultWidget* widget);
    void copy_query_result_row_json(QueryResultWidget* widget);
    void copy_query_result_row_csv(QueryResultWidget* widget);
    void export_query_result_csv(QueryResultWidget* widget);
    /// Opens a table. With a query, such as the filter of a foreign key, it replaces the current one.
    void load_table_content(const lith_models::TableTarget& target, const QJsonObject& query = {});
    QList<TablePageWidget*> table_pages(const QString& connectionId) const;
    TablePageWidget* open_table_page(const lith_models::TableTarget& target) const;
    bool confirm_discard_rows(TablePageWidget* page);
    void close_data_tab(int index);
    void connect_data_actions(TablePageWidget* page);
    void save_rows(TablePageWidget* page);
    void edit_row_in_form(TablePageWidget* page);
    void count_rows(TablePageWidget* page);
    void run_transfer(
        TransferDialog* dialog, const QString& command, const QJsonArray& options, std::function<void(qint64)> done);
    void open_export_dialog(const lith_models::TableTarget& target);
    void open_import_dialog(const lith_models::TableTarget& target);
    void reload_current_table();
    void load_current_table_page();
    void load_table_page(TablePageWidget* page);
    void connect_structure_actions(TablePageWidget* page);
    void sync_current_table_page();
    TablePageWidget* ensure_table_tab(const lith_models::TableTarget& target);
    TablePageWidget* current_table_page() const;
    void set_table_page_loading(TablePageWidget* tablePage, bool loading, const QString& message);
    void populate_structure_page(TablePageWidget* tablePage, const QJsonObject& object);
    void install_resize_tracking(QWidget* widget);
    void install_splitter_resize_cursors();
    Qt::Edges resize_edges_for_pos(const QPoint& pos) const;
    Qt::Edges resize_edges_for_widget_pos(QWidget* watched, const QPoint& localPos) const;
    void update_resize_affordance(QWidget* watched, const QPoint& localPos);
    void clear_resize_affordance(QWidget* watched = nullptr);
    bool start_window_resize(Qt::Edges edges);
    void close_tabs_for_connection(const QString& connectionId);
    class QStandardItem* selected_connection_item() const;
    void copy_selected_cell();
    void copy_selected_row_json();
    void copy_selected_row_csv();
    void open_cell_value_dialog(QTableView* grid, QAbstractItemModel* model, const QModelIndex& index, bool allow_row_edit);
    bool is_connected(const QString& connectionId) const;

    struct LoadingConnection {
        int rotationAngle = 0;
        int dotTick = 0;
        QString baseName;
    };
    void start_connection_loading_animation(const QString& connectionId);
    void stop_connection_loading_animation(const QString& connectionId);

    QSplitter* main_splitter_ = nullptr;
    NoticeBar* notice_ = nullptr;
    QStackedWidget* workspace_stack_ = nullptr;
    WelcomeWidget* welcome_ = nullptr;
    /// SQL tabs and table tabs, side by side.
    QTabWidget* tabs_ = nullptr;
    QPointer<QueryEditorTabWidget> last_query_tab_;
    ConnectionSidebarWidget* sidebar_ = nullptr;
    QLabel* status_label_ = nullptr;
    QProgressBar* status_progress_ = nullptr;
    QWidget* top_left_corner_hint_ = nullptr;
    QWidget* top_right_corner_hint_ = nullptr;
    QWidget* bottom_left_corner_hint_ = nullptr;
    QWidget* bottom_right_corner_hint_ = nullptr;
    QStandardItemModel* connection_model_ = nullptr;
    QString current_connection_id_;
    QString current_connection_driver_;
    QSet<QString> connected_connection_ids_;
    QString current_database_;
    QString current_table_;
    quint64 current_table_page_ = 0;
    Qt::Edges active_resize_edges_ = Qt::Edges();
    QWidget* resize_cursor_widget_ = nullptr;
    std::vector<lith_models::QueryTabState> query_tab_states_;
    int running_query_count_ = 0;
    int next_query_number_ = 1;
    QHash<QString, lith_models::SqlCompletionSchemaPtr> completion_schemas_;
    QSet<QString> branches_to_reopen_;
    int branch_request_ = 0;
    int next_job_number_ = 0;
    QTimer* workspace_timer_ = nullptr;
    bool workspace_loaded_ = false;
    bool auto_connect_done_ = false;
    QMap<QString, LoadingConnection> loading_connections_;
    QTimer* loading_animation_timer_ = nullptr;
};
