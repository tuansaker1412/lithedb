#pragma once

#include "../../models/schema_action.h"

#include <QHash>
#include <QModelIndex>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QStackedWidget;
class QStandardItem;
class QStandardItemModel;
class QTimer;
class QToolButton;
class QTreeView;

/// Shows the objects of one schema of one connection. The model behind it still holds every
/// connection with its databases and schemas; the pickers above the tree choose the part to show.
class ConnectionSidebarWidget : public QWidget
{
    Q_OBJECT

public:
    enum class ViewMode {
        Loading,
        Empty,
        Content,
    };

    explicit ConnectionSidebarWidget(QWidget* parent = nullptr);

    QTreeView* tree_view() const;
    QStandardItemModel* model() const;
    QLineEdit* filter_edit() const;
    void set_view_mode(ViewMode mode);
    void set_connection_actions_enabled(bool hasSelection, bool isActive, bool isConnecting = false);
    void apply_schema_filter(const QString& text);
    void show_context_menu(const QPoint& pos);
    QString shown_connection_id() const;
    /// The database the user is looking at; empty when it belongs to another connection.
    QString shown_database(const QString& connectionId) const;
    /// Shows a connection, and connects it when it is not connected yet.
    void open_connection(const QString& connectionId);

signals:
    void refreshSchemaRequested();
    void addConnectionRequested();
    void editConnectionRequested();
    void deleteConnectionRequested();
    void connectRequested();
    void disconnectRequested();
    void createDatabaseRequested(const QString& connectionId);
    void dropDatabaseRequested(const QString& connectionId, const QString& databaseName);
    void schemaActionRequested(lith_models::SchemaAction action, const QModelIndex& index);
    void historyRequested();
    void preferencesRequested();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QWidget* build_connection_button();
    QWidget* build_pickers();
    QWidget* build_disconnected_page();
    QWidget* build_connecting_page();
    void fill_connection_menu();
    void fill_schema_menu();
    bool filter_item(QStandardItem* item, const QString& needle);
    QStandardItem* shown_connection() const;
    QStandardItem* child_named(const QStandardItem* parent, const QString& kind, const QString& name) const;
    bool is_read_only() const;
    void follow_current(const QModelIndex& index);
    void schedule_sync();
    /// Brings the pickers and the tree in line with the model.
    void sync();
    void show_connection();
    /// Fills a picker with the children of a kind and returns the chosen one.
    QStandardItem* sync_picker(QComboBox* picker, QStandardItem* parent, const QString& kind, const QString& wanted);

    QPushButton* connection_button_ = nullptr;
    QLabel* connection_icon_ = nullptr;
    QLabel* connection_name_ = nullptr;
    QLabel* connection_detail_ = nullptr;
    QLabel* read_only_chip_ = nullptr;
    QMenu* connection_menu_ = nullptr;
    QWidget* pickers_ = nullptr;
    QComboBox* database_picker_ = nullptr;
    QComboBox* schema_picker_ = nullptr;
    QToolButton* schema_menu_button_ = nullptr;
    QMenu* schema_menu_ = nullptr;
    QLineEdit* filter_edit_ = nullptr;
    QStackedWidget* content_stack_ = nullptr;
    QLabel* no_match_label_ = nullptr;
    QPushButton* connect_button_ = nullptr;
    QTreeView* connection_tree_ = nullptr;
    QStandardItemModel* connection_model_ = nullptr;
    QTimer* sync_timer_ = nullptr;

    ViewMode mode_ = ViewMode::Loading;
    bool active_ = false;
    bool connecting_ = false;
    QString connection_id_;
    /// What was chosen last, by connection and by connection and database.
    QHash<QString, QString> databases_;
    QHash<QString, QString> schemas_;
};
