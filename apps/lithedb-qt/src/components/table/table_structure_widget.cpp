#include "table_structure_widget.h"

#include "../../ui_helpers.h"
#include "typed_header_view.h"

#include <QAbstractItemView>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSizePolicy>
#include <QSplitter>
#include <QStandardItemModel>
#include <QStackedWidget>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

TableStructureWidget::TableStructureWidget(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    QHBoxLayout* toolbarLayout = nullptr;
    auto* toolbar = lith_ui::make_row("toolRow", toolbarLayout, this);
    auto* reload = lith_ui::make_icon_button("refresh", tr("Reload structure"), toolbar);
    status_label_ = new QLabel(toolbar);
    status_label_->setObjectName("dimCaption");
    spinner_ = new QProgressBar(toolbar);
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedWidth(72);
    spinner_->hide();
    auto* ddl = lith_ui::make_button(tr("View DDL"), "code", toolbar);
    ddl->setAccessibleName(tr("View the SQL definition of the table"));
    toolbarLayout->addWidget(status_label_);
    toolbarLayout->addWidget(spinner_);
    toolbarLayout->addStretch(1);
    toolbarLayout->addWidget(reload);
    toolbarLayout->addWidget(ddl);
    connect(ddl, &QPushButton::clicked, this, &TableStructureWidget::viewDdlRequested);

    auto* columnsTitle = make_section_header(tr("Columns"));
    structure_model_ = new QStandardItemModel(this);
    columns_grid_ = new QTableView(this);
    columns_grid_->setModel(structure_model_);
    columns_grid_->setHorizontalHeader(new TypedHeaderView(columns_grid_));
    columns_grid_->horizontalHeader()->setStretchLastSection(true);
    columns_grid_->verticalHeader()->hide();
    columns_grid_->verticalHeader()->setDefaultSectionSize(29);
    columns_grid_->setSelectionBehavior(QAbstractItemView::SelectRows);
    columns_grid_->setSelectionMode(QAbstractItemView::SingleSelection);
    columns_grid_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    columns_grid_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    columns_grid_->setMinimumHeight(200);
    columns_grid_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    columns_grid_->setAccessibleName(tr("Table columns"));
    columns_grid_->setWhatsThis(tr("Lists all columns in this table with their data types, nullability, and constraints"));

    auto* fkTitle = make_section_header(tr("Foreign Keys"));
    foreign_key_model_ = new QStandardItemModel(this);
    auto* foreignKeyGrid = new QTableView(this);
    foreignKeyGrid->setModel(foreign_key_model_);
    foreignKeyGrid->setHorizontalHeader(new TypedHeaderView(foreignKeyGrid));
    foreignKeyGrid->horizontalHeader()->setStretchLastSection(true);
    foreignKeyGrid->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    foreignKeyGrid->verticalHeader()->hide();
    foreignKeyGrid->verticalHeader()->setDefaultSectionSize(29);
    foreignKeyGrid->setSelectionBehavior(QAbstractItemView::SelectRows);
    foreignKeyGrid->setSelectionMode(QAbstractItemView::SingleSelection);
    foreignKeyGrid->setEditTriggers(QAbstractItemView::NoEditTriggers);
    foreignKeyGrid->setMinimumHeight(140);
    foreignKeyGrid->setAccessibleName(tr("Foreign keys"));
    foreignKeyGrid->setWhatsThis(tr("Lists foreign key constraints defined on this table"));
    foreign_key_stack_ = new QStackedWidget(this);
    foreign_key_stack_->addWidget(lith_ui::make_loading_state(tr("Loading foreign keys"), QString()));
    foreign_key_stack_->addWidget(
        lith_ui::make_empty_state(tr("No foreign keys"), tr("This table does not refer to other tables."))
    );
    foreign_key_stack_->addWidget(foreignKeyGrid);
    foreign_key_stack_->setCurrentIndex(1);

    auto* indexTitle = make_section_header(tr("Indexes"));
    index_model_ = new QStandardItemModel(this);
    auto* indexGrid = new QTableView(this);
    indexGrid->setModel(index_model_);
    indexGrid->setHorizontalHeader(new TypedHeaderView(indexGrid));
    indexGrid->horizontalHeader()->setStretchLastSection(true);
    indexGrid->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    indexGrid->verticalHeader()->hide();
    indexGrid->verticalHeader()->setDefaultSectionSize(29);
    indexGrid->setSelectionBehavior(QAbstractItemView::SelectRows);
    indexGrid->setSelectionMode(QAbstractItemView::SingleSelection);
    indexGrid->setEditTriggers(QAbstractItemView::NoEditTriggers);
    indexGrid->setMinimumHeight(140);
    indexGrid->setAccessibleName(tr("Indexes"));
    indexGrid->setWhatsThis(tr("Lists indexes defined on this table"));
    index_stack_ = new QStackedWidget(this);
    index_stack_->addWidget(lith_ui::make_loading_state(tr("Loading indexes"), QString()));
    index_stack_->addWidget(
        lith_ui::make_empty_state(tr("No indexes"), tr("Add one to make searches in this table faster."))
    );
    index_stack_->addWidget(indexGrid);
    index_stack_->setCurrentIndex(1);

    auto* columnsSection = new QWidget(this);
    auto* columnsLayout = new QVBoxLayout(columnsSection);
    columnsLayout->setContentsMargins(12, 10, 12, 12);
    columnsLayout->setSpacing(8);
    columnsLayout->addWidget(columnsTitle);
    columnsLayout->addWidget(columns_grid_, 1);

    auto* fkSection = new QWidget(this);
    auto* fkLayout = new QVBoxLayout(fkSection);
    fkLayout->setContentsMargins(12, 10, 12, 12);
    fkLayout->setSpacing(8);
    fkLayout->addWidget(fkTitle);
    fkLayout->addWidget(foreign_key_stack_, 1);

    auto* indexSection = new QWidget(this);
    auto* indexLayout = new QVBoxLayout(indexSection);
    indexLayout->setContentsMargins(12, 10, 12, 12);
    indexLayout->setSpacing(8);
    indexLayout->addWidget(indexTitle);
    indexLayout->addWidget(index_stack_, 1);

    auto* lowerSplitter = new QSplitter(Qt::Horizontal, this);
    lowerSplitter->setChildrenCollapsible(false);
    lowerSplitter->setHandleWidth(1);
    lowerSplitter->addWidget(fkSection);
    lowerSplitter->addWidget(indexSection);
    lowerSplitter->setStretchFactor(0, 1);
    lowerSplitter->setStretchFactor(1, 1);
    lowerSplitter->setSizes({1, 1});

    auto* structureSplitter = new QSplitter(Qt::Vertical, this);
    structureSplitter->setChildrenCollapsible(false);
    structureSplitter->setHandleWidth(1);
    structureSplitter->addWidget(columnsSection);
    structureSplitter->addWidget(lowerSplitter);
    structureSplitter->setStretchFactor(0, 3);
    structureSplitter->setStretchFactor(1, 2);
    structureSplitter->setSizes({420, 240});

    using Self = TableStructureWidget;
    add_section_button(columnsTitle, tr("Add"), tr("Add column"), &Self::addColumnRequested);
    add_row_button(columnsTitle, tr("Edit"), tr("Edit column"), columns_grid_, &Self::editColumnRequested);
    add_row_button(columnsTitle, tr("Drop"), tr("Drop column"), columns_grid_, &Self::dropColumnRequested);
    add_section_button(fkTitle, tr("Add"), tr("Add foreign key"), &Self::addForeignKeyRequested);
    add_row_button(fkTitle, tr("Drop"), tr("Drop foreign key"), foreignKeyGrid, &Self::dropForeignKeyRequested);
    add_section_button(indexTitle, tr("Add"), tr("Add index"), &Self::addIndexRequested);
    add_row_button(indexTitle, tr("Drop"), tr("Drop index"), indexGrid, &Self::dropIndexRequested);
    connect(columns_grid_, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
        if (editable_) {
            emit editColumnRequested(index.siblingAtColumn(0).data(Qt::UserRole).toJsonObject());
        }
    });

    layout->addWidget(toolbar);
    // The sections keep a usable height in a short pane, so the page scrolls instead.
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(structureSplitter);
    layout->addWidget(scroll, 1);

    connect(reload, &QToolButton::clicked, this, &TableStructureWidget::reloadRequested);
}

QWidget* TableStructureWidget::make_section_header(const QString& title)
{
    auto* header = new QWidget(this);
    auto* layout = new QHBoxLayout(header);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    auto* label = new QLabel(title, header);
    label->setObjectName("sectionTitle");
    layout->addWidget(label);
    layout->addStretch(1);
    return header;
}

void TableStructureWidget::add_section_button(
    QWidget* header, const QString& text, const QString& name, void (TableStructureWidget::*signal)())
{
    auto* button = new QPushButton(text, header);
    button->setAccessibleName(name);
    button->setToolTip(name);
    header->layout()->addWidget(button);
    edit_buttons_.append(button);
    connect(button, &QPushButton::clicked, this, signal);
}

void TableStructureWidget::add_row_button(
    QWidget* header, const QString& text, const QString& name, QTableView* grid, RowSignal signal)
{
    auto* button = new QPushButton(text, header);
    button->setAccessibleName(name);
    button->setToolTip(name);
    button->setEnabled(false);
    header->layout()->addWidget(button);
    edit_buttons_.append(button);
    const auto update = [button, grid]() { button->setEnabled(grid->selectionModel()->hasSelection()); };
    connect(grid->selectionModel(), &QItemSelectionModel::selectionChanged, button, update);
    // Clearing the model drops the selection without a selection signal.
    connect(grid->model(), &QAbstractItemModel::modelReset, button, [button]() { button->setEnabled(false); });
    connect(button, &QPushButton::clicked, this, [this, grid, signal]() {
        const auto rows = grid->selectionModel()->selectedRows();
        if (!rows.isEmpty()) {
            emit (this->*signal)(rows.first().data(Qt::UserRole).toJsonObject());
        }
    });
}

void TableStructureWidget::set_editable(bool editable)
{
    editable_ = editable;
    for (auto* button : edit_buttons_) {
        button->setVisible(editable);
    }
}

void TableStructureWidget::fit_columns()
{
    for (auto* grid : findChildren<QTableView*>()) {
        grid->resizeColumnsToContents();
    }
}

QTableView* TableStructureWidget::columns_grid() const { return columns_grid_; }
QStandardItemModel* TableStructureWidget::structure_model() const { return structure_model_; }
QStandardItemModel* TableStructureWidget::foreign_key_model() const { return foreign_key_model_; }
QStandardItemModel* TableStructureWidget::index_model() const { return index_model_; }
QStackedWidget* TableStructureWidget::foreign_key_stack() const { return foreign_key_stack_; }
QStackedWidget* TableStructureWidget::index_stack() const { return index_stack_; }
QLabel* TableStructureWidget::status_label() const { return status_label_; }
QProgressBar* TableStructureWidget::spinner() const { return spinner_; }
