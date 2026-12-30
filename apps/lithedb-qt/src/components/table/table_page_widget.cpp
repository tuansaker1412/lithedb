#include "table_page_widget.h"

#include "table_data_widget.h"
#include "table_structure_widget.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QTabWidget>
#include <QVBoxLayout>

TablePageWidget::TablePageWidget(const lith_models::TableTarget& target, QWidget* parent)
    : QWidget(parent)
    , target_(target)
{
    auto* pageLayout = new QVBoxLayout(this);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);

    auto* detailRow = new QWidget(this);
    auto* detailLayout = new QHBoxLayout(detailRow);
    detailLayout->setContentsMargins(10, 8, 10, 2);
    detailLayout->setSpacing(8);
    QStringList path{target.database, target.schema, target.table};
    path.removeAll(QString());
    detail_label_ = new QLabel(target.read_only ? tr("%1 (read-only)").arg(path.join('.')) : path.join('.'), detailRow);
    detail_label_->setTextFormat(Qt::PlainText);
    detail_label_->setObjectName("dimCaption");
    detailLayout->addWidget(detail_label_);
    detailLayout->addStretch(1);

    auto* innerTabs = new QTabWidget(this);
    innerTabs->setDocumentMode(true);
    data_widget_ = new TableDataWidget(innerTabs);
    structure_widget_ = new TableStructureWidget(innerTabs);
    structure_widget_->set_editable(!target.is_view && !target.read_only);
    data_widget_->set_read_only(target.read_only);
    innerTabs->addTab(data_widget_, "Data");
    innerTabs->addTab(structure_widget_, "Structure");

    pageLayout->addWidget(detailRow);
    pageLayout->addWidget(innerTabs, 1);
}

const lith_models::TableTarget& TablePageWidget::target() const { return target_; }
QString TablePageWidget::connection_id() const { return target_.connection_id; }
QString TablePageWidget::driver() const { return target_.driver; }
QString TablePageWidget::database() const { return target_.database; }
QString TablePageWidget::table() const { return target_.table; }
quint64 TablePageWidget::current_page() const { return current_page_; }
void TablePageWidget::set_current_page(quint64 page) { current_page_ = page; }
int TablePageWidget::begin_load() { return ++load_; }
int TablePageWidget::current_load() const { return load_; }
QLabel* TablePageWidget::detail_label() const { return detail_label_; }
TableDataWidget* TablePageWidget::data_widget() const { return data_widget_; }
TableStructureWidget* TablePageWidget::structure_widget() const { return structure_widget_; }
