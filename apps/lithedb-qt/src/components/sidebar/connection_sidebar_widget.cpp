#include "connection_sidebar_widget.h"

#include "../../models/connection_tree_roles.h"
#include "../../ui_helpers.h"

#include <QAction>
#include <QComboBox>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPersistentModelIndex>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <utility>

using namespace lith_models;

namespace {

constexpr auto LastConnection = "sidebar/lastConnection";

enum Page { LoadingPage, EmptyPage, TreePage, DisconnectedPage, ConnectingPage };

QString kind_of(const QStandardItem* item)
{
    return item->data(RoleKind).toString();
}

bool is_system_schema(const QString& name)
{
    return name.startsWith("pg_") || name == "information_schema";
}

} // namespace

ConnectionSidebarWidget::ConnectionSidebarWidget(QWidget* parent)
    : QWidget(parent)
{
    setObjectName("sidebar");
    setAttribute(Qt::WA_StyledBackground);
    setAccessibleName(tr("Connections sidebar"));
    connection_id_ = QSettings().value(LastConnection).toString();

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 6);
    layout->setSpacing(8);
    layout->addWidget(build_connection_button());
    pickers_ = build_pickers();
    layout->addWidget(pickers_);

    connection_tree_ = new QTreeView(this);
    connection_tree_->setHeaderHidden(true);
    connection_tree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connection_tree_->setObjectName("connectionTree");
    connection_tree_->setIndentation(16);
    connection_tree_->setIconSize(QSize(16, 16));
    connection_tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    connection_tree_->setAccessibleName(tr("Tables and other objects"));
    connection_tree_->setWhatsThis(tr("The objects of the chosen schema. Double-click a table or view to browse its data, "
                                      "or another object to see its definition. Right-click for more."));
    connection_model_ = new QStandardItemModel(this);
    connection_tree_->setModel(connection_model_);
    connection_tree_->installEventFilter(this);
    no_match_label_ = new QLabel(tr("Nothing matches. Only groups that were opened are searched."), this);
    no_match_label_->setObjectName("dimCaption");
    no_match_label_->setWordWrap(true);
    no_match_label_->hide();
    auto* treePage = new QWidget(this);
    auto* treeLayout = new QVBoxLayout(treePage);
    treeLayout->setContentsMargins(0, 0, 0, 0);
    treeLayout->addWidget(no_match_label_);
    treeLayout->addWidget(connection_tree_, 1);

    content_stack_ = new QStackedWidget(this);
    content_stack_->addWidget(lith_ui::make_loading_state(tr("Loading connections"), QString()));
    content_stack_->addWidget(lith_ui::make_empty_state(
        tr("No connections yet"), tr("Create a connection to see its tables here."), "database"));
    content_stack_->addWidget(treePage);
    content_stack_->addWidget(build_disconnected_page());
    content_stack_->addWidget(build_connecting_page());
    layout->addWidget(content_stack_, 1);

    auto* bottom = new QHBoxLayout;
    auto* history = lith_ui::make_flat_button(tr("History"), "history", this);
    history->setToolTip(tr("Queries that were run before (Ctrl+Shift+H)"));
    auto* preferences = lith_ui::make_icon_button("settings", tr("Preferences"), this);
    bottom->addWidget(history);
    bottom->addStretch(1);
    bottom->addWidget(preferences);
    layout->addLayout(bottom);

    sync_timer_ = new QTimer(this);
    sync_timer_->setSingleShot(true);
    connect(sync_timer_, &QTimer::timeout, this, &ConnectionSidebarWidget::sync);
    connect(history, &QPushButton::clicked, this, &ConnectionSidebarWidget::historyRequested);
    connect(preferences, &QToolButton::clicked, this, &ConnectionSidebarWidget::preferencesRequested);
    connect(filter_edit_, &QLineEdit::textChanged, this, &ConnectionSidebarWidget::apply_schema_filter);
    connect(connection_tree_, &QTreeView::customContextMenuRequested, this, &ConnectionSidebarWidget::show_context_menu);
    connect(connection_tree_->selectionModel(), &QItemSelectionModel::currentChanged, this,
        [this](const QModelIndex& current) { follow_current(current); });
    connect(connection_model_, &QStandardItemModel::itemChanged, this, [this](const QStandardItem* item) {
        // The icon of a connection turns while it connects.
        if (item->data(RoleConnectionId).toString() == connection_id_ && kind_of(item) == "connection") {
            show_connection();
        }
    });
    for (const auto signal : {&QAbstractItemModel::rowsInserted, &QAbstractItemModel::rowsRemoved}) {
        connect(connection_model_, signal, this, &ConnectionSidebarWidget::schedule_sync);
    }
    connect(connection_model_, &QAbstractItemModel::modelReset, this, &ConnectionSidebarWidget::schedule_sync);
    sync();
}

QWidget* ConnectionSidebarWidget::build_connection_button()
{
    connection_button_ = new QPushButton(this);
    connection_button_->setObjectName("connectionButton");
    connection_button_->setToolTip(tr("Switch, add or edit connections"));
    auto* layout = new QHBoxLayout(connection_button_);
    layout->setContentsMargins(11, 5, 10, 5);
    layout->setSpacing(9);
    auto* text = new QVBoxLayout;
    text->setSpacing(0);
    connection_icon_ = new QLabel(connection_button_);
    connection_name_ = new QLabel(connection_button_);
    connection_name_->setObjectName("strongText");
    connection_detail_ = new QLabel(connection_button_);
    connection_detail_->setObjectName("smallCaption");
    read_only_chip_ = lith_ui::make_read_only_chip(connection_button_);
    auto* arrow = new QLabel(connection_button_);
    arrow->setPixmap(lith_ui::icon("chevron-down", QColor("#8b8880")).pixmap(14, 14));
    for (auto* label : {connection_name_, connection_detail_}) {
        label->setTextFormat(Qt::PlainText);
        // A long name is cut off instead of widening the sidebar.
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        text->addWidget(label);
    }
    for (auto* label : {connection_icon_, connection_name_, connection_detail_, read_only_chip_, arrow}) {
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    layout->addWidget(connection_icon_);
    layout->addLayout(text, 1);
    layout->addWidget(read_only_chip_);
    layout->addWidget(arrow);

    connection_menu_ = new QMenu(connection_button_);
    connection_button_->setMenu(connection_menu_);
    connect(connection_menu_, &QMenu::aboutToShow, this, &ConnectionSidebarWidget::fill_connection_menu);
    return connection_button_;
}

QWidget* ConnectionSidebarWidget::build_pickers()
{
    auto* pickers = new QWidget(this);
    pickers->setObjectName("pickers");
    auto* layout = new QVBoxLayout(pickers);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    auto* row = new QHBoxLayout;
    row->setSpacing(6);
    const auto make_picker = [&](const QString& icon, const QString& name) {
        auto* picker = new QComboBox(pickers);
        picker->setAccessibleName(name);
        picker->setToolTip(name);
        picker->setProperty("icon", icon);
        picker->setIconSize(QSize(15, 15));
        picker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        picker->setMinimumContentsLength(4);
        row->addWidget(picker, 1);
        return picker;
    };
    database_picker_ = make_picker("database", tr("Database to browse"));
    schema_picker_ = make_picker("folder", tr("Schema to browse"));
    schema_menu_button_ = lith_ui::make_icon_button("more", tr("Database actions"), pickers);
    schema_menu_button_->setPopupMode(QToolButton::InstantPopup);
    schema_menu_ = new QMenu(schema_menu_button_);
    schema_menu_button_->setMenu(schema_menu_);
    row->addWidget(schema_menu_button_);
    layout->addLayout(row);

    filter_edit_ = new QLineEdit(pickers);
    filter_edit_->setPlaceholderText(tr("Find a table or view"));
    filter_edit_->setAccessibleName(tr("Find a table or view"));
    filter_edit_->setClearButtonEnabled(true);
    filter_edit_->addAction(lith_ui::icon("search", lith_ui::IconTone::Muted), QLineEdit::LeadingPosition);
    filter_edit_->setToolTip(tr("Filters the groups that were opened (Ctrl+F)"));
    layout->addWidget(filter_edit_);

    connect(schema_menu_, &QMenu::aboutToShow, this, &ConnectionSidebarWidget::fill_schema_menu);
    connect(database_picker_, &QComboBox::activated, this, [this]() {
        databases_.insert(connection_id_, database_picker_->currentText());
        sync();
    });
    connect(schema_picker_, &QComboBox::activated, this, [this]() {
        schemas_.insert(connection_id_ + '\n' + database_picker_->currentText(), schema_picker_->currentText());
        sync();
    });
    return pickers;
}

QWidget* ConnectionSidebarWidget::build_disconnected_page()
{
    auto* page = lith_ui::make_empty_state(tr("Not connected"), tr("Connect to see the tables."), "plug");
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    connect_button_ = lith_ui::make_primary_button(tr("Connect"), QString(), page);
    layout->insertWidget(layout->count() - 1, connect_button_, 0, Qt::AlignHCenter);
    connect(connect_button_, &QPushButton::clicked, this, &ConnectionSidebarWidget::connectRequested);
    return page;
}

QWidget* ConnectionSidebarWidget::build_connecting_page()
{
    auto* page = lith_ui::make_loading_state(tr("Connecting"), QString());
    auto* layout = static_cast<QVBoxLayout*>(page->layout());
    auto* cancel = lith_ui::make_button(tr("Cancel"), QString(), page);
    cancel->setAccessibleName(tr("Cancel connecting"));
    cancel->setToolTip(tr("Stop connecting without waiting for the server"));
    layout->insertWidget(layout->count() - 1, cancel, 0, Qt::AlignHCenter);
    connect(cancel, &QPushButton::clicked, this, &ConnectionSidebarWidget::disconnectRequested);
    return page;
}

QTreeView* ConnectionSidebarWidget::tree_view() const { return connection_tree_; }
QStandardItemModel* ConnectionSidebarWidget::model() const { return connection_model_; }
QLineEdit* ConnectionSidebarWidget::filter_edit() const { return filter_edit_; }

void ConnectionSidebarWidget::set_view_mode(ViewMode mode)
{
    mode_ = mode;
    schedule_sync();
}

void ConnectionSidebarWidget::set_connection_actions_enabled(bool hasSelection, bool isActive, bool isConnecting)
{
    active_ = hasSelection && isActive;
    connecting_ = hasSelection && isConnecting;
    connect_button_->setEnabled(hasSelection && !isActive && !isConnecting);
    show_connection();
    schedule_sync();
}

QStandardItem* ConnectionSidebarWidget::shown_connection() const
{
    for (int row = 0; row < connection_model_->rowCount(); ++row) {
        auto* item = connection_model_->item(row);
        if (kind_of(item) == "connection") {
            if (item->data(RoleConnectionId).toString() == connection_id_) {
                return item;
            }
            continue;
        }
        for (int child = 0; child < item->rowCount(); ++child) {
            if (item->child(child)->data(RoleConnectionId).toString() == connection_id_) {
                return item->child(child);
            }
        }
    }
    return nullptr;
}

QStandardItem* ConnectionSidebarWidget::child_named(
    const QStandardItem* parent, const QString& kind, const QString& name) const
{
    for (int row = 0; row < parent->rowCount(); ++row) {
        if (kind_of(parent->child(row)) == kind && parent->child(row)->text() == name) {
            return parent->child(row);
        }
    }
    return nullptr;
}

bool ConnectionSidebarWidget::is_read_only() const
{
    const auto* connection = shown_connection();
    return connection
        && connection->data(RoleSettings).toJsonObject().value("options").toObject().value("read_only").toBool();
}

QString ConnectionSidebarWidget::shown_connection_id() const { return connection_id_; }

QString ConnectionSidebarWidget::shown_database(const QString& connectionId) const
{
    return connectionId == connection_id_ && active_ ? database_picker_->currentText() : QString();
}

void ConnectionSidebarWidget::open_connection(const QString& connectionId)
{
    const auto previous = std::exchange(connection_id_, connectionId);
    const auto* connection = shown_connection();
    if (!connection) {
        connection_id_ = previous;
    } else {
        // The window follows the current item and reports whether the connection is open.
        connection_tree_->setCurrentIndex(connection->index());
        QSettings().setValue(LastConnection, connection_id_);
        if (!active_ && !connecting_) {
            emit connectRequested();
        }
    }
    sync();
}

/// The rest of the window works on the current item of the tree, so the pickers go along with it.
void ConnectionSidebarWidget::follow_current(const QModelIndex& index)
{
    const auto* item = index.isValid() ? connection_model_->itemFromIndex(index) : nullptr;
    QString database;
    QString schema;
    for (; item && kind_of(item) != "connection"; item = item->parent()) {
        if (kind_of(item) == "schema") {
            schema = item->text();
        } else if (kind_of(item) == "database") {
            database = item->text();
        }
    }
    if (!item) {
        return;
    }
    connection_id_ = item->data(RoleConnectionId).toString();
    QSettings().setValue(LastConnection, connection_id_);
    if (!database.isEmpty()) {
        databases_.insert(connection_id_, database);
    }
    if (!schema.isEmpty()) {
        schemas_.insert(connection_id_ + '\n' + database, schema);
    }
    schedule_sync();
}

void ConnectionSidebarWidget::schedule_sync()
{
    sync_timer_->start(0);
}

QStandardItem* ConnectionSidebarWidget::sync_picker(
    QComboBox* picker, QStandardItem* parent, const QString& kind, const QString& wanted)
{
    const QSignalBlocker blocker(picker);
    picker->clear();
    QString fallback;
    for (int row = 0; parent && row < parent->rowCount(); ++row) {
        const auto* child = parent->child(row);
        if (kind_of(child) != kind) {
            continue;
        }
        picker->addItem(lith_ui::icon(picker->property("icon").toString(), lith_ui::IconTone::Muted), child->text());
        if (fallback.isEmpty() || (is_system_schema(fallback) && !is_system_schema(child->text()))) {
            fallback = child->text();
        }
    }
    const auto chosen = picker->findText(wanted) >= 0 ? wanted : fallback;
    picker->setCurrentText(chosen);
    picker->setVisible(picker->count() > 0);
    return parent ? child_named(parent, kind, chosen) : nullptr;
}

void ConnectionSidebarWidget::sync()
{
    sync_timer_->stop();
    auto* connection = shown_connection();
    if (!connection && mode_ == ViewMode::Content && connection_model_->rowCount() > 0) {
        // The first start, or the connection was deleted.
        auto* first = connection_model_->item(0);
        connection = kind_of(first) == "connection" ? first : first->child(0);
        connection_id_ = connection ? connection->data(RoleConnectionId).toString() : QString();
    }
    const auto current = connection_tree_->currentIndex();
    if (connection && !current.isValid()) {
        connection_tree_->setCurrentIndex(connection->index());
        sync_timer_->stop();
    }
    show_connection();

    auto* database = sync_picker(database_picker_, connection, "database",
        databases_.value(connection_id_, connection ? connection->data(RoleDatabase).toString() : QString()));
    auto* shown = database;
    if (database) {
        connection_tree_->expand(database->index());
        auto* schema = sync_picker(schema_picker_, database, "schema",
            schemas_.value(connection_id_ + '\n' + database->text(), "public"));
        if (schema) {
            shown = schema;
            connection_tree_->expand(schema->index());
        }
    } else {
        schema_picker_->hide();
    }
    const bool ready = active_ && !connecting_ && shown;
    pickers_->setVisible(ready);
    if (shown) {
        const auto root = shown->index();
        if (connection_tree_->rootIndex() != root) {
            connection_tree_->setRootIndex(root);
        }
        apply_schema_filter(filter_edit_->text());
    }
    content_stack_->setCurrentIndex(mode_ == ViewMode::Loading ? LoadingPage
            : mode_ == ViewMode::Empty                         ? EmptyPage
            : ready                                            ? TreePage
            : active_ || connecting_                           ? ConnectingPage
                                                               : DisconnectedPage);
}

void ConnectionSidebarWidget::show_connection()
{
    const auto* connection = shown_connection();
    const auto name = connection ? connection->data(RoleBaseName).toString() : tr("No connection");
    const auto state = connecting_ ? tr("connecting...") : active_ ? tr("connected") : tr("not connected");
    // The read-only mark needs the room of the driver name.
    const auto detail = !connection ? tr("Create one to start")
        : is_read_only()            ? state
                                    : tr("%1, %2").arg(connection->data(RoleDriver).toString(), state);
    connection_name_->setText(name);
    connection_detail_->setText(detail);
    connection_icon_->setPixmap(connection ? connection->icon().pixmap(14, 14) : QPixmap());
    connection_icon_->setVisible(connection != nullptr);
    read_only_chip_->setVisible(is_read_only());
    connection_button_->setAccessibleName(tr("Connection: %1").arg(name));
    connection_button_->setAccessibleDescription(is_read_only() ? tr("%1, read-only").arg(detail) : detail);
}

void ConnectionSidebarWidget::fill_connection_menu()
{
    connection_menu_->clear();
    const auto add_connection = [this](const QStandardItem* item) {
        const auto id = item->data(RoleConnectionId).toString();
        auto* action = connection_menu_->addAction(item->icon(), QString(item->text()).replace('&', "&&"));
        if (id == connection_id_) {
            auto font = action->font();
            font.setBold(true);
            action->setFont(font);
        }
        connect(action, &QAction::triggered, this, [this, id]() { open_connection(id); });
    };
    for (int row = 0; row < connection_model_->rowCount(); ++row) {
        const auto* item = connection_model_->item(row);
        if (kind_of(item) == "connection") {
            add_connection(item);
            continue;
        }
        auto* heading = connection_menu_->addAction(QString(item->text()).replace('&', "&&"));
        heading->setEnabled(false);
        for (int child = 0; child < item->rowCount(); ++child) {
            add_connection(item->child(child));
        }
        connection_menu_->addSeparator();
    }
    connection_menu_->addSeparator();
    connect(connection_menu_->addAction(lith_ui::icon("plus"), tr("New Connection...")), &QAction::triggered, this,
        &ConnectionSidebarWidget::addConnectionRequested);
    const auto* connection = shown_connection();
    if (!connection) {
        return;
    }
    connection_menu_->addSeparator();
    const auto name = connection->data(RoleBaseName).toString().replace('&', "&&");
    if (active_ || connecting_) {
        connect(connection_menu_->addAction(connecting_ ? tr("Cancel Connecting") : tr("Disconnect \"%1\"").arg(name)),
            &QAction::triggered, this, &ConnectionSidebarWidget::disconnectRequested);
    } else {
        connect(connection_menu_->addAction(tr("Connect \"%1\"").arg(name)), &QAction::triggered, this,
            &ConnectionSidebarWidget::connectRequested);
    }
    auto* edit = connection_menu_->addAction(tr("Edit \"%1\"...").arg(name));
    auto* remove = connection_menu_->addAction(tr("Delete \"%1\"...").arg(name));
    edit->setEnabled(!connecting_);
    remove->setEnabled(!connecting_);
    connect(edit, &QAction::triggered, this, &ConnectionSidebarWidget::editConnectionRequested);
    connect(remove, &QAction::triggered, this, &ConnectionSidebarWidget::deleteConnectionRequested);
}

void ConnectionSidebarWidget::fill_schema_menu()
{
    schema_menu_->clear();
    connect(schema_menu_->addAction(lith_ui::icon("refresh"), tr("Refresh")), &QAction::triggered, this,
        &ConnectionSidebarWidget::refreshSchemaRequested);
    const auto* connection = shown_connection();
    if (!connection || is_read_only()) {
        return;
    }
    schema_menu_->addSeparator();
    connect(schema_menu_->addAction(lith_ui::icon("plus"), tr("New Table...")), &QAction::triggered, this,
        [this, node = QPersistentModelIndex(connection_tree_->rootIndex())]() {
            if (node.isValid()) {
                emit schemaActionRequested(SchemaAction::NewTable, node);
            }
        });
    if (connection->data(RoleDriver).toString() == "SQLite") {
        return;
    }
    schema_menu_->addSeparator();
    connect(schema_menu_->addAction(tr("New Database...")), &QAction::triggered, this,
        [this]() { emit createDatabaseRequested(connection_id_); });
    const auto database = database_picker_->currentText();
    connect(schema_menu_->addAction(tr("Drop Database \"%1\"...").arg(QString(database).replace('&', "&&"))),
        &QAction::triggered, this, [this, database]() { emit dropDatabaseRequested(connection_id_, database); });
}

/// Hides what does not match and returns whether the item stays visible.
bool ConnectionSidebarWidget::filter_item(QStandardItem* item, const QString& needle)
{
    QList<bool> matches;
    for (int row = 0; row < item->rowCount(); ++row) {
        matches.append(filter_item(item->child(row), needle));
    }
    const bool childMatches = matches.contains(true);
    const auto index = item->index();
    for (int row = 0; row < matches.size(); ++row) {
        connection_tree_->setRowHidden(row, index, childMatches && !matches.at(row));
    }
    if (childMatches && !needle.isEmpty()) {
        connection_tree_->expand(index);
    }
    const auto kind = kind_of(item);
    const bool named = kind != "group" && kind != "placeholder";
    return childMatches || (named && item->text().contains(needle, Qt::CaseInsensitive));
}

void ConnectionSidebarWidget::apply_schema_filter(const QString& text)
{
    const auto needle = text.trimmed();
    for (int row = 0; row < connection_model_->rowCount(); ++row) {
        filter_item(connection_model_->item(row), needle);
    }
    // Without any match below it, the shown schema would keep all of its groups.
    const auto root = connection_tree_->rootIndex();
    bool found = needle.isEmpty() || !root.isValid();
    for (int row = 0; root.isValid() && row < connection_model_->rowCount(root); ++row) {
        const bool visible = needle.isEmpty() || filter_item(connection_model_->itemFromIndex(connection_model_->index(row, 0, root)), needle);
        connection_tree_->setRowHidden(row, root, !visible);
        found = found || visible;
    }
    no_match_label_->setVisible(!found);
}

bool ConnectionSidebarWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == connection_tree_ && event->type() == QEvent::KeyPress) {
        const auto key = static_cast<QKeyEvent*>(event)->key();
        const auto index = connection_tree_->currentIndex();
        const auto kind = index.data(RoleKind).toString();
        if ((key == Qt::Key_Return || key == Qt::Key_Enter) && (kind == "table" || kind == "object")) {
            emit schemaActionRequested(SchemaAction::Open, index);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ConnectionSidebarWidget::show_context_menu(const QPoint& pos)
{
    const auto index = connection_tree_->indexAt(pos);
    const auto* item = index.isValid() ? connection_model_->itemFromIndex(index) : nullptr;
    if (!item) {
        return;
    }
    const auto kind = kind_of(item);
    const bool readOnly = is_read_only();

    QMenu menu(this);
    const auto add = [this, &menu, node = QPersistentModelIndex(index)](const QString& text, SchemaAction action) {
        connect(menu.addAction(text), &QAction::triggered, this, [this, node, action]() {
            if (node.isValid()) {
                emit schemaActionRequested(action, node);
            }
        });
    };
    if (kind == "group") {
        if (!readOnly && item->data(RoleGroup).toString() == "tables") {
            add(tr("New Table..."), SchemaAction::NewTable);
        }
        add(tr("Refresh"), SchemaAction::Refresh);
    } else if (kind == "table") {
        const auto objectKind = item->data(RoleObject).toJsonObject().value("kind").toString();
        add(objectKind.endsWith("view") ? tr("Open View") : tr("Open Table"), SchemaAction::Open);
        add(tr("View DDL"), SchemaAction::ViewDdl);
        menu.addSeparator();
        add(tr("Export..."), SchemaAction::Export);
        if (!readOnly && objectKind.endsWith("table")) {
            add(tr("Import CSV..."), SchemaAction::Import);
        }
        if (!readOnly && objectKind == "table") {
            menu.addSeparator();
            add(tr("Rename Table..."), SchemaAction::RenameTable);
            add(tr("Truncate Table..."), SchemaAction::TruncateTable);
            add(tr("Drop Table..."), SchemaAction::DropTable);
        }
    } else if (kind == "object") {
        add(tr("View DDL"), SchemaAction::ViewDdl);
    }
    if (!menu.isEmpty()) {
        menu.exec(connection_tree_->viewport()->mapToGlobal(pos));
    }
}
