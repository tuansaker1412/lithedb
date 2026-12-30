#include "script_log_widget.h"

#include "../table/typed_header_view.h"

#include <QHeaderView>
#include <QLabel>
#include <QPointer>
#include <QTableWidget>
#include <QVBoxLayout>

ScriptLogWidget::ScriptLogWidget(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    summary_label_ = new QLabel(this);
    summary_label_->setObjectName("dimCaption");
    summary_label_->setContentsMargins(12, 7, 12, 7);
    layout->addWidget(summary_label_);

    table_ = new QTableWidget(0, 3, this);
    table_->setHorizontalHeader(new TypedHeaderView(table_));
    table_->setHorizontalHeaderLabels({tr("#"), tr("Statement"), tr("Result")});
    table_->setAccessibleName(tr("Script results"));
    table_->setWhatsThis(tr("The outcome of every statement in the script. Double-click a statement that returned rows to open its result."));
    table_->verticalHeader()->hide();
    table_->setObjectName("scriptLog");
    table_->verticalHeader()->setDefaultSectionSize(29);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setWordWrap(false);
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    layout->addWidget(table_, 1);

    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        const auto page = table_->item(row, 0)->data(Qt::UserRole).value<QPointer<QWidget>>();
        if (page) {
            emit resultRequested(page);
        }
    });
}

void ScriptLogWidget::start(int statementCount)
{
    statement_count_ = statementCount;
    table_->setRowCount(0);
    summary_label_->show();
    summary_label_->setText(tr("Running statement 1 of %1...").arg(statementCount));
}

void ScriptLogWidget::add_entry(const QString& sql, const QString& outcome, bool failed, QWidget* resultPage)
{
    const int row = table_->rowCount();
    table_->insertRow(row);
    auto* number = new QTableWidgetItem(QString::number(row + 1));
    number->setData(Qt::UserRole, QVariant::fromValue(QPointer<QWidget>(resultPage)));
    auto* statement = new QTableWidgetItem(sql.simplified().left(300));
    statement->setToolTip(sql.left(2000));
    auto* result = new QTableWidgetItem(outcome);
    result->setToolTip(outcome);
    if (failed) {
        auto font = result->font();
        font.setBold(true);
        result->setFont(font);
    }
    table_->setItem(row, 0, number);
    table_->setItem(row, 1, statement);
    table_->setItem(row, 2, result);
    table_->scrollToBottom();
    if (row + 1 < statement_count_) {
        summary_label_->setText(tr("Running statement %1 of %2...").arg(row + 2).arg(statement_count_));
    }
}

void ScriptLogWidget::finish(const QString& summary)
{
    // The header of the results shows the summary.
    summary_label_->setText(summary);
    summary_label_->hide();
}
