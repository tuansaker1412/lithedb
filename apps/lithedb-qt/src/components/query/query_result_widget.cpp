#include "query_result_widget.h"

#include "../../models/result_table_model.h"
#include "../../ui_helpers.h"
#include "../table/inline_edit_delegate.h"
#include "../table/typed_header_view.h"

#include <QAbstractItemView>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QStackedWidget>
#include <QTableView>
#include <QVBoxLayout>

QueryResultWidget::QueryResultWidget(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    model_ = new ResultTableModel(this);
    grid_ = new QTableView(this);
    grid_->setObjectName("resultGrid");
    grid_->setModel(model_);
    grid_->setItemDelegate(new InlineEditDelegate(grid_));
    grid_->setHorizontalHeader(new TypedHeaderView(grid_));
    grid_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    grid_->horizontalHeader()->setStretchLastSection(true);
    grid_->horizontalHeader()->setMinimumSectionSize(96);
    grid_->horizontalHeader()->setDefaultSectionSize(150);
    grid_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    grid_->verticalHeader()->hide();
    grid_->verticalHeader()->setDefaultSectionSize(29);
    grid_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    grid_->setSelectionBehavior(QAbstractItemView::SelectRows);
    grid_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    grid_->setContextMenuPolicy(Qt::CustomContextMenu);
    grid_->setAccessibleName(tr("Query result data grid"));
    grid_->setWhatsThis(tr("The rows of your query. Double-click a cell to see its full value, or right-click to copy."));

    stack_ = new QStackedWidget(this);
    stack_->addWidget(lith_ui::make_loading_state(tr("Running query"), tr("Waiting for the database.")));
    stack_->addWidget(grid_);
    message_page_ = lith_ui::make_empty_state(QString(), QString());
    auto* description = message_page_->findChild<QLabel*>("placeholderDescription");
    description->setTextFormat(Qt::PlainText);
    description->setTextInteractionFlags(Qt::TextSelectableByMouse);
    stack_->addWidget(message_page_);

    notice_label_ = new QLabel(this);
    notice_label_->setObjectName("noticeBanner");
    notice_label_->setWordWrap(true);
    notice_label_->hide();
    layout->addWidget(notice_label_);
    layout->addWidget(stack_, 1);

    connect(grid_, &QTableView::doubleClicked, this, &QueryResultWidget::openCellRequested);
    connect(grid_, &QTableView::customContextMenuRequested, this, &QueryResultWidget::show_context_menu);
}

QTableView* QueryResultWidget::grid() const { return grid_; }
ResultTableModel* QueryResultWidget::model() const { return model_; }
bool QueryResultWidget::has_rows() const { return stack_->currentWidget() == grid_; }

void QueryResultWidget::show_loading()
{
    notice_label_->hide();
    stack_->setCurrentIndex(0);
    emit contentChanged();
}

void QueryResultWidget::show_rows(int rowCount, bool truncated)
{
    if (rowCount == 0) {
        show_message(tr("No rows"), tr("The query worked, but nothing matches it."));
        return;
    }
    notice_label_->setText(
        tr("Only the first %1 rows are shown and exported. Add a filter or LIMIT to see other rows.").arg(rowCount));
    notice_label_->setVisible(truncated);
    stack_->setCurrentWidget(grid_);
    emit contentChanged();
}

void QueryResultWidget::show_message(const QString& title, const QString& description)
{
    notice_label_->hide();
    message_page_->findChild<QLabel*>("placeholderTitle")->setText(title);
    message_page_->findChild<QLabel*>("placeholderDescription")->setText(description);
    stack_->setCurrentWidget(message_page_);
    emit contentChanged();
}

void QueryResultWidget::show_context_menu(const QPoint& pos)
{
    const auto index = grid_->indexAt(pos);
    if (!index.isValid()) {
        return;
    }
    if (!grid_->selectionModel()->isSelected(index)) {
        grid_->selectRow(index.row());
    }
    grid_->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
    QMenu menu(grid_);
    menu.addAction(tr("View Value..."), this, [this, index]() { emit openCellRequested(index); });
    menu.addSeparator();
    menu.addAction(tr("Copy Cell"), this, &QueryResultWidget::copyCellRequested);
    menu.addAction(tr("Copy Row as JSON"), this, &QueryResultWidget::copyRowJsonRequested);
    menu.addAction(tr("Copy Row as CSV"), this, &QueryResultWidget::copyRowCsvRequested);
    menu.exec(grid_->viewport()->mapToGlobal(pos));
}
