#include "mainwindow.h"

#include "bridge_client.h"
#include "components/query/query_editor_tab_widget.h"
#include "mainwindow/mainwindow_shared.h"

#include <QCloseEvent>
#include <QLabel>
#include <QMenuBar>
#include <QProgressBar>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>

using namespace lith_mainwindow;

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    setWindowTitle("LitheDB");
    resize(1200, 800);
    setMinimumSize(900, 540);

    build_menus();
    build_central_layout();
    seed_sidebar();
    seed_tabs();

    top_left_corner_hint_ = lith_mainwindow::make_corner_hint(this, "topLeftCornerHint");
    top_right_corner_hint_ = lith_mainwindow::make_corner_hint(this, "topRightCornerHint");
    bottom_left_corner_hint_ = lith_mainwindow::make_corner_hint(this, "bottomLeftCornerHint");
    bottom_right_corner_hint_ = lith_mainwindow::make_corner_hint(this, "bottomRightCornerHint");
    constexpr int cornerHintSize = 18;
    top_left_corner_hint_->setGeometry(6, 6, cornerHintSize, cornerHintSize);
    top_right_corner_hint_->setGeometry(width() - cornerHintSize - 6, 6, cornerHintSize, cornerHintSize);
    bottom_left_corner_hint_->setGeometry(6, height() - cornerHintSize - 6, cornerHintSize, cornerHintSize);
    bottom_right_corner_hint_->setGeometry(width() - cornerHintSize - 6, height() - cornerHintSize - 6, cornerHintSize, cornerHintSize);

    status_label_ = new QLabel(tr("Ready"));
    statusBar()->addWidget(status_label_, 1);
    
    status_progress_ = new QProgressBar();
    status_progress_->setRange(0, 0);
    status_progress_->setTextVisible(false);
    status_progress_->setFixedWidth(120);
    status_progress_->hide();
    statusBar()->addPermanentWidget(status_progress_);
    
    install_resize_tracking(this);
    if (centralWidget()) {
        install_resize_tracking(centralWidget());
    }
    install_resize_tracking(menuBar());
    install_resize_tracking(statusBar());
    install_splitter_resize_cursors();
    BridgeClient::instance()->start();
    load_connections();
    restore_workspace();

    QSettings settings;
    if (settings.contains("window/geometry")) {
        restoreGeometry(settings.value("window/geometry").toByteArray());
    }
    if (settings.contains("window/mainSplitter")) {
        main_splitter_->restoreState(settings.value("window/mainSplitter").toByteArray());
    }
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (!confirm_discard_transactions(QString(), tr("Quitting"))) {
        event->ignore();
        return;
    }
    save_workspace();
    BridgeClient::instance()->stop();
    QSettings settings;
    settings.setValue("window/geometry", saveGeometry());
    settings.setValue("window/mainSplitter", main_splitter_->saveState());
    if (last_query_tab_) {
        settings.setValue(ResultSplitterSetting, last_query_tab_->splitter()->saveState());
    }
    QMainWindow::closeEvent(event);
}
