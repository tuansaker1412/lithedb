#include "table_page_widget.h"

#include "table_data_widget.h"
#include "table_structure_widget.h"
#include "../../ui_helpers.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

TablePageWidget::TablePageWidget(const lith_models::TableTarget& target, QWidget* parent)
    : QWidget(parent)
    , target_(target)
{
    auto* pageLayout = new QVBoxLayout(this);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);

    auto* innerTabs = new QTabWidget(this);
    innerTabs->setObjectName("sectionTabs");
    innerTabs->setAttribute(Qt::WA_StyledBackground);
    innerTabs->tabBar()->setDrawBase(false);
    innerTabs->tabBar()->setAccessibleName(tr("Parts of the table"));
    data_widget_ = new TableDataWidget(innerTabs);
    structure_widget_ = new TableStructureWidget(innerTabs);
    structure_widget_->set_editable(!target.is_view && !target.read_only);
    data_widget_->set_read_only(target.read_only);
    innerTabs->addTab(data_widget_, tr("Data"));
    innerTabs->addTab(structure_widget_, tr("Structure"));

    auto* detail = new QWidget(innerTabs);
    auto* detailLayout = new QHBoxLayout(detail);
    // The style puts the corner at the bottom of the tab bar.
    detailLayout->setContentsMargins(0, 0, 12, 6);
    detailLayout->setSpacing(8);
    QStringList path{target.database, target.schema, target.table};
    path.removeAll(QString());
    auto* pathLabel = new QLabel(path.join(" / "), detail);
    pathLabel->setTextFormat(Qt::PlainText);
    pathLabel->setObjectName("dimCaption");
    detailLayout->addWidget(pathLabel);
    if (target.read_only) {
        detailLayout->addWidget(lith_ui::make_read_only_chip(detail));
    }
    innerTabs->setCornerWidget(detail, Qt::TopRightCorner);
    pageLayout->addWidget(innerTabs, 1);
}

const lith_models::TableTarget& TablePageWidget::target() const { return target_; }
QString TablePageWidget::connection_id() const { return target_.connection_id; }
QString TablePageWidget::driver() const { return target_.driver; }
QString TablePageWidget::database() const { return target_.database; }
QString TablePageWidget::table() const { return target_.table; }
quint64 TablePageWidget::current_page() const { return current_page_; }
void TablePageWidget::set_current_page(quint64 page) { current_page_ = page; }
quint64 TablePageWidget::page_size() const { return page_size_; }
void TablePageWidget::set_page_size(quint64 size) { page_size_ = size; }
int TablePageWidget::begin_load() { return ++load_; }
int TablePageWidget::current_load() const { return load_; }
TableDataWidget* TablePageWidget::data_widget() const { return data_widget_; }
TableStructureWidget* TablePageWidget::structure_widget() const { return structure_widget_; }
