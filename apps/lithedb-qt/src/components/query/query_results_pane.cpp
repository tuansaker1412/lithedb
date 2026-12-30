#include "query_results_pane.h"

#include "../../ui_helpers.h"
#include "query_result_widget.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QProgressBar>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

QueryResultsPane::QueryResultsPane(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    QHBoxLayout* headerLayout = nullptr;
    auto* header = lith_ui::make_row("resultHeader", headerLayout, this);
    header->setFixedHeight(36);
    headerLayout->setContentsMargins(12, 0, 8, 0);
    tabs_ = new QTabBar(header);
    tabs_->setDrawBase(false);
    tabs_->setExpanding(false);
    tabs_->setTabsClosable(true);
    tabs_->setUsesScrollButtons(true);
    tabs_->setElideMode(Qt::ElideNone);
    tabs_->setAccessibleName(tr("Results"));
    spinner_ = new QProgressBar(header);
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedWidth(72);
    spinner_->hide();
    status_label_ = new QLabel(tr("Ready to run"), header);
    status_label_->setObjectName("dimCaption");
    status_label_->setTextFormat(Qt::PlainText);
    status_label_->setAccessibleName(tr("Query status"));
    copy_button_ = lith_ui::make_icon_button("copy", tr("Copy from the result"), header);
    copy_button_->setPopupMode(QToolButton::InstantPopup);
    auto* copyMenu = new QMenu(copy_button_);
    const auto add_copy = [this, copyMenu](const QString& text, void (QueryResultWidget::*request)()) {
        connect(copyMenu->addAction(text), &QAction::triggered, this, [this, request]() {
            if (auto* result = current_result()) {
                emit (result->*request)();
            }
        });
    };
    add_copy(tr("Copy Cell"), &QueryResultWidget::copyCellRequested);
    add_copy(tr("Copy Row as JSON"), &QueryResultWidget::copyRowJsonRequested);
    add_copy(tr("Copy Row as CSV"), &QueryResultWidget::copyRowCsvRequested);
    copy_button_->setMenu(copyMenu);
    export_button_ = lith_ui::make_icon_button("export", tr("Export results as CSV"), header);
    connect(export_button_, &QToolButton::clicked, this, [this]() {
        if (auto* result = current_result()) {
            emit result->exportCsvRequested();
        }
    });
    headerLayout->addWidget(tabs_, 1);
    headerLayout->addWidget(spinner_);
    headerLayout->addWidget(status_label_);
    headerLayout->addWidget(copy_button_);
    headerLayout->addWidget(export_button_);

    pages_ = new QStackedWidget(this);
    placeholder_ = lith_ui::make_empty_state(
        tr("No results yet"), tr("Run a query with Ctrl+Enter. Its rows appear here."), "play");
    pages_->addWidget(placeholder_);
    layout->addWidget(header);
    layout->addWidget(pages_, 1);

    connect(tabs_, &QTabBar::currentChanged, this, [this](int index) {
        // The first tab becomes current before add_page() has set its page.
        auto* page = index < 0 ? placeholder_ : tabs_->tabData(index).value<QWidget*>();
        if (page) {
            pages_->setCurrentWidget(page);
        }
        update_actions();
    });
    connect(tabs_, &QTabBar::tabCloseRequested, this, &QueryResultsPane::remove_page);
    update_actions();
}

QLabel* QueryResultsPane::status_label() const { return status_label_; }
QProgressBar* QueryResultsPane::spinner() const { return spinner_; }

void QueryResultsPane::clear()
{
    while (tabs_->count() > 0) {
        remove_page(tabs_->count() - 1);
    }
}

void QueryResultsPane::remove_page(int index)
{
    auto* page = tabs_->tabData(index).value<QWidget*>();
    tabs_->removeTab(index);
    pages_->removeWidget(page);
    page->hide();
    page->deleteLater();
    if (tabs_->count() == 0) {
        pages_->setCurrentWidget(placeholder_);
    }
    update_actions();
}

void QueryResultsPane::add_page(QWidget* page, const QString& title)
{
    pages_->addWidget(page);
    if (auto* result = qobject_cast<QueryResultWidget*>(page)) {
        connect(result, &QueryResultWidget::contentChanged, this, &QueryResultsPane::update_actions);
    }
    const int index = tabs_->addTab(QString(title).replace('&', "&&"));
    tabs_->setTabData(index, QVariant::fromValue(page));
    if (tabs_->currentIndex() == index) {
        pages_->setCurrentWidget(page);
        update_actions();
    }
}

void QueryResultsPane::set_current(QWidget* page)
{
    for (int index = 0; index < tabs_->count(); ++index) {
        if (tabs_->tabData(index).value<QWidget*>() == page) {
            tabs_->setCurrentIndex(index);
        }
    }
}

QueryResultWidget* QueryResultsPane::current_result() const
{
    return qobject_cast<QueryResultWidget*>(pages_->currentWidget());
}

void QueryResultsPane::update_actions()
{
    const auto* result = current_result();
    const bool rows = result && result->has_rows();
    copy_button_->setEnabled(rows);
    export_button_->setEnabled(rows);
}
