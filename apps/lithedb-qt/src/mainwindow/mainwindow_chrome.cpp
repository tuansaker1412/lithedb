#include "../mainwindow.h"

#include "../components/notice_bar.h"
#include "../components/query/query_editor_tab_widget.h"
#include "../components/sidebar/connection_sidebar_widget.h"
#include "../components/welcome_widget.h"
#include "../dialogs/about_dialog.h"
#include "../dialogs/preferences_dialog.h"
#include "../dialogs/shortcuts_dialog.h"
#include "mainwindow_shared.h"

#include "../theme.h"
#include "../ui_helpers.h"
#include "../models/connection_tree_roles.h"

#include <QAction>
#include <QCursor>
#include <QEvent>
#include <QHeaderView>
#include <QHoverEvent>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPoint>
#include <QProgressBar>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardItem>
#include <QStatusBar>
#include <QTabBar>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>

using namespace lith_mainwindow;
using namespace lith_models;

namespace {

constexpr int SplitterWidth = 5;

} // namespace

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    auto* watchedWidget = qobject_cast<QWidget*>(watched);
    auto* watchedHeader = qobject_cast<QHeaderView*>(watched);

    if (watchedHeader && watchedHeader->orientation() == Qt::Horizontal) {
        auto update_header_cursor = [watchedHeader](const QPoint& pos) {
            constexpr int hotZonePx = 6;
            if (watchedHeader->count() <= 0) {
                watchedHeader->unsetCursor();
                return;
            }

            bool nearBoundary = false;
            for (int section = 0; section < watchedHeader->count(); ++section) {
                const int rightEdge = watchedHeader->sectionViewportPosition(section)
                    + watchedHeader->sectionSize(section);
                if (std::abs(pos.x() - rightEdge) <= hotZonePx) {
                    nearBoundary = true;
                    break;
                }
            }

            if (nearBoundary) {
                watchedHeader->setCursor(Qt::SplitHCursor);
            } else {
                watchedHeader->unsetCursor();
            }
        };

        switch (event->type()) {
        case QEvent::MouseMove: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            update_header_cursor(mouse->position().toPoint());
            break;
        }
        case QEvent::HoverMove: {
            auto* hover = static_cast<QHoverEvent*>(event);
            update_header_cursor(hover->position().toPoint());
            break;
        }
        case QEvent::Leave:
        case QEvent::HoverLeave:
            watchedHeader->unsetCursor();
            break;
        default:
            break;
        }
    }

    if (watchedWidget && !watchedHeader) {
        switch (event->type()) {
        case QEvent::MouseMove: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            update_resize_affordance(watchedWidget, mouse->position().toPoint());
            break;
        }
        case QEvent::HoverMove: {
            auto* hover = static_cast<QHoverEvent*>(event);
            update_resize_affordance(watchedWidget, hover->position().toPoint());
            break;
        }
        case QEvent::Leave:
        case QEvent::HoverLeave:
            clear_resize_affordance(watchedWidget);
            break;
        case QEvent::MouseButtonPress: {
            auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                update_resize_affordance(watchedWidget, mouse->position().toPoint());
                if (start_window_resize(active_resize_edges_)) {
                    return true;
                }
            }
            break;
        }
        case QEvent::Resize:
            if (watchedWidget == this) {
                constexpr int cornerHintSize = 18;
                if (top_left_corner_hint_) {
                    top_left_corner_hint_->setGeometry(6, 6, cornerHintSize, cornerHintSize);
                }
                if (top_right_corner_hint_) {
                    top_right_corner_hint_->setGeometry(width() - cornerHintSize - 6, 6, cornerHintSize, cornerHintSize);
                }
                if (bottom_left_corner_hint_) {
                    bottom_left_corner_hint_->setGeometry(6, height() - cornerHintSize - 6, cornerHintSize, cornerHintSize);
                }
                if (bottom_right_corner_hint_) {
                    bottom_right_corner_hint_->setGeometry(width() - cornerHintSize - 6, height() - cornerHintSize - 6, cornerHintSize, cornerHintSize);
                }
            }
            break;
        default:
            break;
        }
    }

    if (watched == tabs_->tabBar() && event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const int index = tabs_->tabBar()->tabAt(mouse->position().toPoint());
        if (mouse->button() == Qt::MiddleButton && index >= 0) {
            close_tab(index);
            return true;
        }
    }

    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::install_resize_tracking(QWidget* widget)
{
    if (!widget) {
        return;
    }
    widget->setMouseTracking(true);
    widget->setAttribute(Qt::WA_Hover, true);
    widget->installEventFilter(this);
    const auto children = widget->findChildren<QWidget*>();
    for (auto* child : children) {
        child->setMouseTracking(true);
        child->setAttribute(Qt::WA_Hover, true);
        child->installEventFilter(this);
    }
}

void MainWindow::install_splitter_resize_cursors()
{
    const auto splitters = findChildren<QSplitter*>();
    for (auto* splitter : splitters) {
        if (!splitter) {
            continue;
        }

        splitter->setHandleWidth(SplitterWidth);
        for (int index = 1; index < splitter->count(); ++index) {
            auto* handle = splitter->handle(index);
            if (!handle) {
                continue;
            }

            const auto cursor = splitter->orientation() == Qt::Horizontal
                ? Qt::SizeHorCursor
                : Qt::SizeVerCursor;
            handle->setCursor(cursor);
        }
    }
}

Qt::Edges MainWindow::resize_edges_for_pos(const QPoint& pos) const
{
    if (isMaximized() || isFullScreen()) {
        return Qt::Edges();
    }

    constexpr int edgeZone = 4;
    Qt::Edges edges;
    if (pos.x() >= 0 && pos.x() < edgeZone) {
        edges |= Qt::LeftEdge;
    } else if (pos.x() >= width() - edgeZone && pos.x() < width()) {
        edges |= Qt::RightEdge;
    }

    if (pos.y() >= height() - edgeZone && pos.y() < height()) {
        edges |= Qt::BottomEdge;
    }

    return edges;
}

Qt::Edges MainWindow::resize_edges_for_widget_pos(QWidget* watched, const QPoint& localPos) const
{
    if (!watched) {
        return Qt::Edges();
    }

    constexpr int edgeZone = 4;
    const QRect localRect = watched->rect();
    if (!localRect.contains(localPos)) {
        return Qt::Edges();
    }

    const QPoint windowPos = watched == this ? localPos : watched->mapTo(this, localPos);
    const Qt::Edges windowEdges = resize_edges_for_pos(windowPos);
    if (windowEdges == Qt::Edges()) {
        return Qt::Edges();
    }

    Qt::Edges edges;
    if (windowEdges.testFlag(Qt::LeftEdge) && localPos.x() < edgeZone) {
        edges |= Qt::LeftEdge;
    }
    if (windowEdges.testFlag(Qt::RightEdge) && localPos.x() >= localRect.width() - edgeZone) {
        edges |= Qt::RightEdge;
    }
    if (windowEdges.testFlag(Qt::BottomEdge) && localPos.y() >= localRect.height() - edgeZone) {
        edges |= Qt::BottomEdge;
    }

    return edges;
}

void MainWindow::update_resize_affordance(QWidget* watched, const QPoint& localPos)
{
    if (!watched) {
        return;
    }

    const auto edges = resize_edges_for_widget_pos(watched, localPos);
    active_resize_edges_ = edges;

    if (edges == Qt::Edges()) {
        clear_resize_affordance(watched);
        return;
    }

    const auto cursorShape = lith_mainwindow::cursor_shape_for_edges(edges);
    if (resize_cursor_widget_ && resize_cursor_widget_ != watched) {
        resize_cursor_widget_->unsetCursor();
    }
    setCursor(cursorShape);
    watched->setCursor(cursorShape);
    resize_cursor_widget_ = watched;
}

void MainWindow::clear_resize_affordance(QWidget* watched)
{
    active_resize_edges_ = Qt::Edges();
    const QPoint globalPos = QCursor::pos();
    const QPoint localPos = mapFromGlobal(globalPos);
    if (resize_edges_for_pos(localPos) == Qt::Edges()) {
        unsetCursor();
        if (resize_cursor_widget_) {
            resize_cursor_widget_->unsetCursor();
            resize_cursor_widget_ = nullptr;
        }
        if (watched) {
            watched->unsetCursor();
        }
    }
    if (top_left_corner_hint_) {
        top_left_corner_hint_->hide();
    }
    if (top_right_corner_hint_) {
        top_right_corner_hint_->hide();
    }
    if (bottom_left_corner_hint_) {
        bottom_left_corner_hint_->hide();
    }
    if (bottom_right_corner_hint_) {
        bottom_right_corner_hint_->hide();
    }
}

bool MainWindow::start_window_resize(Qt::Edges edges)
{
    if (edges == Qt::Edges() || isMaximized() || isFullScreen() || !windowHandle()) {
        return false;
    }
    return windowHandle()->startSystemResize(edges);
}

void MainWindow::build_menus()
{
    auto* newQueryAction = new QAction(tr("New Query Tab"), this);
    newQueryAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_T));
    newQueryAction->setShortcutContext(Qt::WindowShortcut);
    addAction(newQueryAction);

    auto* closeQueryAction = new QAction(tr("Close Tab"), this);
    closeQueryAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_W));
    closeQueryAction->setShortcutContext(Qt::WindowShortcut);
    addAction(closeQueryAction);

    auto* newConnectionAction = new QAction(tr("New Connection..."), this);
    newConnectionAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    newConnectionAction->setShortcutContext(Qt::WindowShortcut);
    addAction(newConnectionAction);

    auto* manageConnectionsAction = new QAction(tr("Edit Connection..."), this);
    addAction(manageConnectionsAction);
    auto* newDatabaseAction = new QAction(tr("New Database..."), this);
    newDatabaseAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    newDatabaseAction->setShortcutContext(Qt::WindowShortcut);
    addAction(newDatabaseAction);
    auto* dropDatabaseAction = new QAction(tr("Drop Database..."), this);
    dropDatabaseAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
    dropDatabaseAction->setShortcutContext(Qt::WindowShortcut);
    addAction(dropDatabaseAction);

    auto* refreshSchemaAction = new QAction(tr("Refresh Schema"), this);
    refreshSchemaAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
    refreshSchemaAction->setShortcutContext(Qt::WindowShortcut);
    addAction(refreshSchemaAction);

    auto* reloadTableAction = new QAction(tr("Reload Active Table"), this);
    reloadTableAction->setShortcut(QKeySequence(Qt::Key_F5));
    reloadTableAction->setShortcutContext(Qt::WindowShortcut);
    addAction(reloadTableAction);

    auto* focusFilterAction = new QAction(tr("Find Table"), this);
    focusFilterAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
    focusFilterAction->setShortcutContext(Qt::WindowShortcut);
    addAction(focusFilterAction);
    connect(focusFilterAction, &QAction::triggered, this, [this]() {
        sidebar_->filter_edit()->setFocus();
        sidebar_->filter_edit()->selectAll();
    });

    auto* preferencesAction = new QAction(tr("Preferences"), this);
    addAction(preferencesAction);

    auto* shortcutsAction = new QAction(tr("Keyboard Shortcuts"), this);
    shortcutsAction->setShortcut(QKeySequence(Qt::Key_F1));
    shortcutsAction->setShortcutContext(Qt::WindowShortcut);
    addAction(shortcutsAction);

    auto* aboutAction = new QAction(tr("About"), this);
    addAction(aboutAction);

    auto* quitAction = new QAction(tr("Quit"), this);
    quitAction->setShortcut(QKeySequence::Quit);
    addAction(quitAction);

    auto* fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->addAction(newConnectionAction);
    fileMenu->addAction(manageConnectionsAction);
    fileMenu->addSeparator();
    fileMenu->addAction(newQueryAction);
    fileMenu->addAction(closeQueryAction);
    fileMenu->addSeparator();
    fileMenu->addAction(quitAction);

    auto* databaseMenu = menuBar()->addMenu(tr("&Database"));
    databaseMenu->addAction(newDatabaseAction);
    databaseMenu->addAction(dropDatabaseAction);

    build_query_menu();

    auto* viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->addAction(refreshSchemaAction);
    viewMenu->addAction(reloadTableAction);
    viewMenu->addAction(focusFilterAction);
    viewMenu->addSeparator();
    viewMenu->addAction(preferencesAction);

    auto* helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->addAction(shortcutsAction);
    helpMenu->addAction(aboutAction);

    connect(newConnectionAction, &QAction::triggered, this, [this]() { open_connection_dialog(); });
    connect(newDatabaseAction, &QAction::triggered, this, [this]() { create_database_dialog(); });
    connect(dropDatabaseAction, &QAction::triggered, this, [this]() { drop_database_dialog(); });
    connect(manageConnectionsAction, &QAction::triggered, this, [this]() {
        const auto* selected = selected_connection_item();
        if (selected) {
            open_connection_dialog(selected->data(RoleConnectionId).toString());
            return;
        }
        const auto connections = connection_items();
        if (!connections.isEmpty()) {
            sidebar_->tree_view()->setCurrentIndex(connections.first()->index());
            refresh_connection_buttons();
            open_connection_dialog(connections.first()->data(RoleConnectionId).toString());
            return;
        }
        open_connection_dialog();
    });
    connect(refreshSchemaAction, &QAction::triggered, this, [this]() { refresh_schema(); });
    connect(reloadTableAction, &QAction::triggered, this, [this]() { reload_current_table(); });
    connect(preferencesAction, &QAction::triggered, this, [this]() { show_preferences_dialog(); });
    connect(shortcutsAction, &QAction::triggered, this, [this]() { show_shortcuts_dialog(); });
    connect(aboutAction, &QAction::triggered, this, [this]() { show_about_dialog(); });
    connect(quitAction, &QAction::triggered, this, [this]() { close(); });
    connect(newQueryAction, &QAction::triggered, this, [this]() { create_query_tab_here(); });
    connect(closeQueryAction, &QAction::triggered, this, [this]() { close_tab(tabs_->currentIndex()); });
}

void MainWindow::build_central_layout()
{
    main_splitter_ = new QSplitter(Qt::Horizontal, this);
    main_splitter_->setObjectName("mainSplitter");
    sidebar_ = new ConnectionSidebarWidget(main_splitter_);
    sidebar_->setMinimumWidth(MinSidebarWidth);

    auto* workspace = new QWidget(main_splitter_);
    workspace->setMinimumWidth(MinWorkspaceWidth);
    auto* layout = new QVBoxLayout(workspace);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    notice_ = new NoticeBar(workspace);
    welcome_ = new WelcomeWidget(workspace);
    tabs_ = new QTabWidget(workspace);
    tabs_->setObjectName("workspaceTabs");
    tabs_->setAttribute(Qt::WA_StyledBackground);
    tabs_->setTabsClosable(true);
    tabs_->setUsesScrollButtons(true);
    tabs_->setElideMode(Qt::ElideNone);
    tabs_->setIconSize(QSize(16, 16));
    tabs_->tabBar()->setMovable(true);
    tabs_->tabBar()->setDrawBase(false);
    tabs_->tabBar()->setAccessibleName(tr("Open tabs"));
    auto* add = lith_ui::make_icon_button("plus", tr("New Query Tab (Ctrl+T)"), tabs_);
    tabs_->setCornerWidget(add, Qt::TopRightCorner);
    connect(add, &QToolButton::clicked, this, [this]() { create_query_tab_here(); });
    workspace_stack_ = new QStackedWidget(workspace);
    workspace_stack_->addWidget(welcome_);
    workspace_stack_->addWidget(tabs_);
    layout->addWidget(notice_);
    layout->addWidget(workspace_stack_, 1);

    main_splitter_->addWidget(sidebar_);
    main_splitter_->addWidget(workspace);
    main_splitter_->setChildrenCollapsible(false);
    main_splitter_->setStretchFactor(0, 0);
    main_splitter_->setStretchFactor(1, 1);
    main_splitter_->setSizes({250, 950});
    setCentralWidget(main_splitter_);
}

void MainWindow::seed_tabs()
{
    connect(tabs_, &QTabWidget::tabCloseRequested, this, &MainWindow::close_tab);
    connect(tabs_->tabBar(), &QTabBar::tabMoved, this, [this]() { schedule_workspace_save(); });
    connect(tabs_, &QTabWidget::currentChanged, this, [this]() {
        sync_current_table_page();
        if (auto* tab = current_query_tab()) {
            last_query_tab_ = tab;
        }
    });
    tabs_->tabBar()->installEventFilter(this);
    connect(welcome_, &WelcomeWidget::newQueryRequested, this, [this]() { create_query_tab_here(); });
    connect(welcome_, &WelcomeWidget::connectionRequested, sidebar_, &ConnectionSidebarWidget::open_connection);
    connect(welcome_, &WelcomeWidget::newConnectionRequested, this, [this](const QString& driver) {
        open_connection_dialog(QString(), driver);
    });
    update_workspace();
}

void MainWindow::update_workspace()
{
    workspace_stack_->setCurrentWidget(tabs_->count() > 0 ? static_cast<QWidget*>(tabs_) : welcome_);
}

void MainWindow::close_tab(int index)
{
    auto* page = tabs_->widget(index);
    if (query_tab_for_page(page)) {
        remove_query_tab_page(page);
    } else {
        close_data_tab(index);
    }
}

void MainWindow::show_welcome_connections()
{
    QList<WelcomeWidget::Connection> connections;
    for (const auto* item : connection_items()) {
        const auto settings = item->data(RoleSettings).toJsonObject();
        const auto options = settings.value("options").toObject();
        const auto driver = settings.value("driver").toString();
        const auto place = driver == "SQLite"
            ? settings.value("database").toString()
            : QString("%1:%2").arg(settings.value("host").toString()).arg(settings.value("port").toInt());
        connections.append({
            item->data(RoleConnectionId).toString(),
            item->data(RoleBaseName).toString(),
            tr("%1, %2").arg(driver, place),
            item->icon(),
            options.value("read_only").toBool(),
        });
    }
    welcome_->set_connections(connections);
}

void MainWindow::show_notice(const QString& title, const QString& text)
{
    notice_->show_message(title, text.trimmed());
}

void MainWindow::refresh_schema()
{
    if (connected_connection_ids_.isEmpty()) {
        load_connections();
        status_label_->setText(tr("Connections refreshed"));
        return;
    }

    const auto* selected = selected_connection_item();
    const auto selectedId = selected ? selected->data(RoleConnectionId).toString() : QString();
    load_schema_for_connection(is_connected(selectedId) ? selectedId : *connected_connection_ids_.begin());
}

void MainWindow::show_preferences_dialog()
{
    PreferencesDialog dialog(this);
    connect(&dialog, &PreferencesDialog::theme_mode_changed, this, [this](lith_theme::ThemeMode mode) {
        lith_theme::apply_theme_mode(mode);
        lith_theme::save_theme_mode();
        status_label_->setText(
            mode == lith_theme::ThemeMode::FollowSystem
                ? tr("The theme follows the system")
                : mode == lith_theme::ThemeMode::ForceLight ? tr("Light theme")
                                                            : tr("Dark theme")
        );
    });
    dialog.exec();
}

void MainWindow::show_about_dialog()
{
    AboutDialog dialog(this);
    dialog.exec();
}

void MainWindow::show_shortcuts_dialog()
{
    ShortcutsDialog dialog(this);
    dialog.exec();
}
