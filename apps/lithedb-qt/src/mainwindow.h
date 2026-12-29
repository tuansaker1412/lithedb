#pragma once

#include "models/query_tab_state.h"
#include "models/sql_completion.h"

#include <QHash>
#include <QMainWindow>
#include <QMap>
#include <QSet>
#include <QString>
#include <functional>
#include <memory>
#include <vector>

class QAbstractItemModel;
class QApplication;
class QCloseEvent;
class QEvent;
class QJsonObject;
class QLabel;
class QModelIndex;
class QObject;
class QProgressBar;
class QSplitter;
class QStandardItem;
class QTabWidget;
class QTableView;
class QTimer;
class QToolBar;
class QStackedWidget;
class QStandardItemModel;
class QWidget;
class QPoint;
class ConnectionSidebarWidget;
class QueryEditorTabWidget;
class QueryResultWidget;
class TablePageWidget;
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
    void build_toolbar();
    void build_central_layout();
    void seed_sidebar();
    void seed_query_tabs();
    void seed_data_tabs();
    QueryEditorTabWidget* create_query_tab(const QString& title = QString());
    enum class RunMode { Current, Script };
    void run_query(QWidget* page, RunMode mode);
    void run_next_statement(const std::shared_ptr<StatementRun>& run);
    void finish_statement_run(const std::shared_ptr<StatementRun>& run, const QString& summary);
    QueryResultWidget* query_result_page(const StatementRun& run, const QString& sql);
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
    void close_active_query_tab();
    void stop_query_for_page(QWidget* page);
    void update_query_editor_visibility();
    void refresh_schema();
    void show_preferences_dialog();
    void show_about_dialog();
    void show_shortcuts_dialog();
    QueryEditorTabWidget* current_query_tab();
    QueryEditorTabWidget* query_tab_for_page(QWidget* page);
    void remove_query_tab_page(QWidget* page);
    void reorder_query_tabs(int from, int to);
    void load_connections();
    void refresh_query_connection_dropdowns();
    void refresh_query_database_dropdowns();
    void refresh_connection_buttons();
    void connect_selected_connection();
    void disconnect_active_connection();
    void open_connection_dialog(const QString& connectionId = QString());
    void delete_selected_connection();
    void create_database_dialog(const QString& connectionId = QString());
    void drop_database_dialog(const QString& connectionId = QString(), const QString& databaseName = QString());
    void load_schema_for_connection(const QString& connectionId);
    void copy_query_result_cell(QueryResultWidget* widget);
    void copy_query_result_row_json(QueryResultWidget* widget);
    void copy_query_result_row_csv(QueryResultWidget* widget);
    void export_query_result_csv(QueryResultWidget* widget);
    void load_table_content(const QString& connectionId, const QString& database, const QString& table);
    void reload_current_table();
    void load_current_table_page();
    void apply_current_sort();
    void sync_current_table_page();
    TablePageWidget* ensure_table_tab(const QString& connectionId, const QString& database, const QString& table);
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
    void run_write_command_async(
        const QStringList& args,
        const QString& pendingStatus,
        const QString& successStatus,
        const QString& successTitle,
        const QString& errorTitle,
        bool silent = false
    );
    void close_tabs_for_connection(const QString& connectionId);
    class QStandardItem* selected_connection_item() const;
    void copy_selected_cell();
    void copy_selected_row_json();
    void copy_selected_row_csv();
    void export_current_table_csv();
    void open_cell_value_dialog(QTableView* grid, QAbstractItemModel* model, const QModelIndex& index, bool allow_row_edit);
    void insert_current_row();
    void duplicate_current_row();
    void edit_current_row();
    void delete_current_row();
    void begin_inline_edit(TablePageWidget* tablePage, int row);
    void commit_inline_edit(TablePageWidget* tablePage, int row);
    QString bridge_binary_path() const;
    bool is_connected(const QString& connectionId) const;

    struct LoadingConnection {
        QStandardItem* item = nullptr;
        int rotationAngle = 0;
        int dotTick = 0;
        QString baseName;
    };
    void start_connection_loading_animation(const QString& connectionId, QStandardItem* item);
    void stop_connection_loading_animation(const QString& connectionId);

    QToolBar* toolbar_ = nullptr;
    QSplitter* main_splitter_ = nullptr;
    QSplitter* query_result_splitter_ = nullptr;
    QStackedWidget* query_stack_ = nullptr;
    QTabWidget* query_tabs_ = nullptr;
    QTabWidget* data_tabs_ = nullptr;
    QStackedWidget* data_stack_ = nullptr;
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
    quint64 current_table_page_size_ = 100;
    Qt::Edges active_resize_edges_ = Qt::Edges();
    QWidget* resize_cursor_widget_ = nullptr;
    std::vector<lith_models::QueryTabState> query_tab_states_;
    int running_query_count_ = 0;
    int next_query_number_ = 1;
    QHash<QString, lith_models::SqlCompletionSchemaPtr> completion_schemas_;
    QTimer* workspace_timer_ = nullptr;
    bool workspace_loaded_ = false;
    QMap<QString, LoadingConnection> loading_connections_;
    QTimer* loading_animation_timer_ = nullptr;
};
