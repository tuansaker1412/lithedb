#include "table_data_widget.h"

#include "../../dialogs/filter_dialog.h"
#include "../../models/result_table_model.h"
#include "../../table_model_utils.h"
#include "../../ui_helpers.h"
#include "inline_edit_delegate.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStyle>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

TableDataWidget::TableDataWidget(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    auto* toolbar = new QWidget(this);
    toolbar->setObjectName("panelToolbar");
    auto* toolbarLayout = new QVBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(10, 8, 10, 8);
    toolbarLayout->setSpacing(8);
    auto* pageRow = new QHBoxLayout;
    auto* actionRow = new QHBoxLayout;
    for (auto* row : {pageRow, actionRow}) {
        row->setSpacing(8);
        toolbarLayout->addLayout(row);
    }

    const auto icon_button = [this](
                                 QHBoxLayout* row, const QString& icon, QStyle::StandardPixmap fallback,
                                 const QString& name, const QString& text = {}) {
        auto* button = lith_ui::make_flat_icon_button(icon, fallback, name, text);
        button->setAccessibleName(name);
        row->addWidget(button);
        return button;
    };

    auto* reload = icon_button(pageRow, "view-refresh-symbolic", QStyle::SP_BrowserReload, tr("Reload table data (F5)"));
    prev_button_ = icon_button(pageRow, "go-previous-symbolic", QStyle::SP_ArrowBack, tr("Previous page"));
    next_button_ = icon_button(pageRow, "go-next-symbolic", QStyle::SP_ArrowForward, tr("Next page"));
    prev_button_->setEnabled(false);
    next_button_->setEnabled(false);
    auto* pageSizeLabel = new QLabel(tr("Rows:"), this);
    pageSizeLabel->setObjectName("dimCaption");
    page_size_combo_ = new QComboBox(this);
    page_size_combo_->addItems({"25", "50", "100", "200"});
    page_size_combo_->setCurrentText("100");
    page_size_combo_->setAccessibleName(tr("Rows per page"));
    page_size_combo_->setToolTip(tr("Rows per page"));
    count_button_ = new QPushButton(tr("Count Rows"), this);
    count_button_->setObjectName("pillButton");
    count_button_->setToolTip(tr("Count all rows that match the filters. This can take a while on a large table."));
    count_label_ = new QLabel(this);
    count_label_->setObjectName("dimCaption");
    spinner_ = new QProgressBar(this);
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedWidth(96);
    spinner_->hide();
    status_label_ = new QLabel(tr("No data loaded"), this);
    status_label_->setObjectName("dimCaption");
    pageRow->addWidget(pageSizeLabel);
    pageRow->addWidget(page_size_combo_);
    pageRow->addWidget(count_button_);
    pageRow->addWidget(count_label_);
    pageRow->addStretch(1);
    pageRow->addWidget(spinner_);
    pageRow->addWidget(status_label_);

    auto* add = icon_button(actionRow, "list-add-symbolic", QStyle::SP_FileDialogNewFolder, tr("Add row"));
    auto* duplicate =
        icon_button(actionRow, "edit-copy-symbolic", QStyle::SP_FileDialogContentsView, tr("Duplicate selected row"));
    auto* form = icon_button(
        actionRow, "document-edit-symbolic", QStyle::SP_FileDialogDetailedView, tr("Edit selected row in a form"));
    auto* remove =
        icon_button(actionRow, "user-trash-symbolic", QStyle::SP_TrashIcon, tr("Delete selected rows"));
    edit_actions_ = {add, duplicate, form, remove};
    build_filter_row(actionRow);
    auto* exportButton = new QPushButton(tr("Export..."), this);
    exportButton->setToolTip(tr("Save all rows of the table to a file"));
    auto* importButton = new QPushButton(tr("Import CSV..."), this);
    edit_actions_.append(importButton);
    importButton->setToolTip(tr("Add the rows of a CSV file to the table"));
    discard_button_ = new QPushButton(tr("Discard"), this);
    save_button_ = new QPushButton(tr("Save"), this);
    for (auto* button : {exportButton, importButton, discard_button_}) {
        button->setObjectName("pillButton");
    }
    save_button_->setObjectName("accentPillButton");
    save_button_->setToolTip(tr("Save all changes in one transaction"));
    actionRow->addWidget(exportButton);
    actionRow->addWidget(importButton);
    pageRow->addWidget(discard_button_);
    pageRow->addWidget(save_button_);

    model_ = new ResultTableModel(this);
    grid_ = new QTableView(this);
    grid_->setObjectName("tableDataGrid");
    grid_->setModel(model_);
    grid_->setItemDelegate(new InlineEditDelegate(grid_));
    grid_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    grid_->horizontalHeader()->setStretchLastSection(true);
    grid_->horizontalHeader()->setMinimumSectionSize(96);
    grid_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    grid_->horizontalHeader()->setSortIndicatorShown(true);
    grid_->horizontalHeader()->setSortIndicatorClearable(true);
    grid_->horizontalHeader()->setSectionsClickable(true);
    grid_->verticalHeader()->hide();
    grid_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    grid_->setSelectionBehavior(QAbstractItemView::SelectRows);
    grid_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    grid_->setShowGrid(false);
    grid_->setSortingEnabled(false);
    grid_->setContextMenuPolicy(Qt::CustomContextMenu);
    grid_->setAccessibleName(tr("Table data grid"));
    grid_->setWhatsThis(tr("Double-click a cell or press F2 to edit it. Changes to any number of rows are kept until "
                           "you press Save. Right-click for filters, NULL and foreign keys."));

    stack_ = new QStackedWidget(this);
    stack_->addWidget(lith_ui::make_loading_state("Loading table rows", "Fetching the current page and keeping the window responsive."));
    stack_->addWidget(lith_ui::make_empty_state(
        "No rows on this page",
        "Try another page, change the filters, or insert a new row.",
        "view-list-symbolic",
        QStyle::SP_FileDialogListView));
    stack_->addWidget(grid_);
    stack_->setCurrentIndex(1);
    // In a short pane the rows give way before the toolbar does.
    stack_->setMinimumHeight(60);
    toolbar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    layout->addWidget(toolbar);
    layout->addWidget(stack_, 1);

    connect(reload, &QToolButton::clicked, this, &TableDataWidget::reloadRequested);
    connect(prev_button_, &QToolButton::clicked, this, &TableDataWidget::previousPageRequested);
    connect(next_button_, &QToolButton::clicked, this, &TableDataWidget::nextPageRequested);
    connect(page_size_combo_, &QComboBox::currentTextChanged, this, [this](const QString& text) {
        emit pageSizeChanged(text.toInt());
    });
    connect(count_button_, &QPushButton::clicked, this, [this]() {
        if (counting_) {
            emit stopCountRequested();
        } else {
            emit countRequested();
        }
    });
    connect(grid_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this, [this](int section, Qt::SortOrder order) {
        sort_column_ = section < 0 ? QString() : model_->headerData(section, Qt::Horizontal).toString();
        sort_descending_ = order == Qt::DescendingOrder;
        emit queryChanged();
    });
    connect(add, &QToolButton::clicked, this, [this]() { add_row(-1); });
    connect(duplicate, &QToolButton::clicked, this, [this]() {
        const auto rows = selected_rows();
        if (!rows.isEmpty()) {
            add_row(rows.first());
        }
    });
    connect(form, &QToolButton::clicked, this, &TableDataWidget::editInFormRequested);
    connect(remove, &QToolButton::clicked, this, &TableDataWidget::delete_selected_rows);
    connect(exportButton, &QPushButton::clicked, this, &TableDataWidget::exportRequested);
    connect(importButton, &QPushButton::clicked, this, &TableDataWidget::importRequested);
    connect(discard_button_, &QPushButton::clicked, this, [this]() {
        prepare_for_model_reset();
        model_->discardChanges();
    });
    connect(save_button_, &QPushButton::clicked, this, [this]() {
        if (saving_) {
            emit stopSaveRequested();
            return;
        }
        // Moving the focus writes an open editor to the model.
        grid_->setFocus(Qt::OtherFocusReason);
        emit saveRequested();
    });
    connect(model_, &ResultTableModel::changesChanged, this, &TableDataWidget::update_change_buttons);
    connect(model_, &QAbstractItemModel::modelAboutToBeReset, this, &TableDataWidget::prepare_for_model_reset);
    connect(grid_, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
        if (!(model_->flags(index) & Qt::ItemIsEditable)) {
            emit openCellRequested(index);
        }
    });
    connect(grid_, &QTableView::customContextMenuRequested, this, &TableDataWidget::show_context_menu);
    grid_->installEventFilter(this);
    update_change_buttons();
}

bool TableDataWidget::eventFilter(QObject* watched, QEvent* event)
{
    // An open cell editor has the focus itself, so these keys only reach the grid outside of it.
    if (watched == grid_ && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Delete && key->modifiers() == Qt::NoModifier) {
            delete_selected_rows();
            return true;
        }
        if (key->key() == Qt::Key_Backspace && key->modifiers() == Qt::ControlModifier) {
            set_selected_cells({}, true);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

QToolButton* TableDataWidget::prev_button() const { return prev_button_; }
QToolButton* TableDataWidget::next_button() const { return next_button_; }
QTableView* TableDataWidget::grid() const { return grid_; }
ResultTableModel* TableDataWidget::model() const { return model_; }
QLabel* TableDataWidget::status_label() const { return status_label_; }
QProgressBar* TableDataWidget::spinner() const { return spinner_; }
QStackedWidget* TableDataWidget::stack() const { return stack_; }
QComboBox* TableDataWidget::page_size_combo() const { return page_size_combo_; }

void TableDataWidget::build_filter_row(QHBoxLayout* row)
{
    condition_edit_ = new QLineEdit(this);
    condition_edit_->setPlaceholderText(tr("WHERE condition in SQL, then Enter"));
    condition_edit_->setClearButtonEnabled(true);
    condition_edit_->setAccessibleName(tr("WHERE condition"));
    condition_edit_->setMinimumWidth(200);
    filter_chips_ = new QWidget(this);
    auto* chips = new QHBoxLayout(filter_chips_);
    chips->setContentsMargins(0, 0, 0, 0);
    chips->setSpacing(6);
    auto* add = new QPushButton(tr("Add Filter..."), this);
    add->setObjectName("pillButton");
    row->addWidget(condition_edit_, 1);
    row->addWidget(filter_chips_);
    row->addWidget(add);
    connect(condition_edit_, &QLineEdit::returnPressed, this, &TableDataWidget::queryChanged);
    connect(condition_edit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        // The clear button has no signal of its own.
        if (text.isEmpty() && !loaded_query_.value("condition").toString().isEmpty() && condition_edit_->hasFocus()) {
            emit queryChanged();
        }
    });
    connect(add, &QPushButton::clicked, this, [this]() {
        const auto current = grid_->currentIndex();
        add_filter_from_dialog(current.isValid() ? column_names().value(current.column()) : QString());
    });
}

QStringList TableDataWidget::column_names() const
{
    QStringList names;
    for (int column = 0; column < model_->columnCount(); ++column) {
        names.append(model_->headerData(column, Qt::Horizontal).toString());
    }
    return names;
}

QJsonObject TableDataWidget::query() const
{
    return {
        {"filters", filters_},
        {"condition", condition_edit_->text().trimmed()},
        {"sort_column", sort_column_},
        {"descending", sort_descending_},
    };
}

void TableDataWidget::set_query(const QJsonObject& query)
{
    filters_ = query.value("filters").toArray();
    sort_column_ = query.value("sort_column").toString();
    sort_descending_ = query.value("descending").toBool();
    const QSignalBlocker blocker(condition_edit_);
    condition_edit_->setText(query.value("condition").toString());
    show_filters();
    show_sort();
}

QJsonObject TableDataWidget::loaded_query() const { return loaded_query_; }

bool TableDataWidget::is_filtered() const
{
    return !loaded_query_.value("filters").toArray().isEmpty()
        || !loaded_query_.value("condition").toString().isEmpty();
}

void TableDataWidget::query_loaded(const QJsonObject& query)
{
    const auto rows_of = [](const QJsonObject& q) { return QJsonArray{q.value("filters"), q.value("condition")}; };
    if (rows_of(query) != rows_of(loaded_query_)) {
        show_count(-1);
    }
    loaded_query_ = query;
    show_sort();
}

void TableDataWidget::restore_query()
{
    set_query(loaded_query_);
}

void TableDataWidget::forget_column(const QString& column)
{
    auto query = loaded_query_;
    if (query.value("sort_column").toString() == column) {
        query.insert("sort_column", QString());
    }
    QJsonArray filters;
    for (const auto& filter : query.value("filters").toArray()) {
        if (filter.toObject().value("column").toString() != column) {
            filters.append(filter);
        }
    }
    query.insert("filters", filters);
    set_query(query);
}

void TableDataWidget::show_sort()
{
    auto* header = grid_->horizontalHeader();
    const QSignalBlocker blocker(header);
    const int section = sort_column_.isEmpty() ? -1 : static_cast<int>(column_names().indexOf(sort_column_));
    header->setSortIndicator(section, sort_descending_ ? Qt::DescendingOrder : Qt::AscendingOrder);
    header->viewport()->update();
}

void TableDataWidget::show_filters()
{
    auto* chips = filter_chips_->layout();
    while (auto* item = chips->takeAt(0)) {
        item->widget()->hide();
        item->widget()->deleteLater();
        delete item;
    }
    for (int position = 0; position < filters_.size(); ++position) {
        const auto text = FilterDialog::describe(filters_.at(position).toObject());
        auto* chip = new QPushButton(text + QStringLiteral("  \u00d7"), filter_chips_);
        chip->setObjectName("pillButton");
        chip->setAccessibleName(tr("Remove filter: %1").arg(text));
        chip->setToolTip(tr("Remove this filter"));
        chips->addWidget(chip);
        connect(chip, &QPushButton::clicked, this, [this, position]() {
            filters_.removeAt(position);
            show_filters();
            emit queryChanged();
        });
    }
    filter_chips_->setVisible(!filters_.isEmpty());
}

void TableDataWidget::add_filter(const QString& column, const QString& name, const QString& value)
{
    filters_.append(QJsonObject{{"column", column}, {"operator", name}, {"value", value}});
    show_filters();
    emit queryChanged();
}

void TableDataWidget::add_filter_from_dialog(const QString& column)
{
    FilterDialog dialog(column_names(), column, this);
    if (dialog.exec() == QDialog::Accepted) {
        const auto filter = dialog.filter();
        add_filter(filter.value("column").toString(), filter.value("operator").toString(), filter.value("value").toString());
    }
}

void TableDataWidget::set_structure(const QStandardItemModel* structure, const QJsonArray& foreignKeys)
{
    foreign_keys_ = foreignKeys;
    QVector<ResultTableModel::ColumnTraits> traits;
    for (const auto& name : column_names()) {
        ResultTableModel::ColumnTraits column;
        for (int row = 0; row < structure->rowCount(); ++row) {
            const auto info = structure->item(row, 0)->data(Qt::UserRole).toJsonObject();
            if (info.value("name").toString() != name) {
                continue;
            }
            const auto type = info.value("data_type").toString();
            const bool generated = read_only_ || info.value("generated").toBool();
            const bool key = info.value("is_primary_key").toBool() || info.value("auto_increment").toBool();
            column.editable_when_added = !generated;
            column.editable = !generated && !key && !lith_table::is_binary_type(type);
            column.text = type.isEmpty() || type.startsWith("enum")
                || (lith_table::is_text_like_type(type) && !lith_table::is_json_type(type));
            break;
        }
        traits.append(column);
    }
    model_->setColumnTraits(traits);
}

void TableDataWidget::set_read_only(bool readOnly)
{
    read_only_ = readOnly;
    for (auto* action : edit_actions_) {
        action->setVisible(!readOnly);
    }
}

bool TableDataWidget::has_changes() const
{
    return model_->changedRowCount() > 0;
}

QList<int> TableDataWidget::selected_rows() const
{
    QList<int> rows;
    for (const auto& index : grid_->selectionModel()->selectedRows()) {
        rows.append(index.row());
    }
    if (rows.isEmpty() && grid_->currentIndex().isValid()) {
        rows.append(grid_->currentIndex().row());
    }
    std::sort(rows.begin(), rows.end());
    return rows;
}

void TableDataWidget::add_row(int copyFrom)
{
    if (model_->columnCount() == 0 || saving_ || read_only_) {
        return;
    }
    prepare_for_model_reset();
    const int row = model_->addRow(copyFrom);
    stack_->setCurrentWidget(grid_);
    for (int column = 0; column < model_->columnCount(); ++column) {
        const auto index = model_->index(row, column);
        if (model_->flags(index) & Qt::ItemIsEditable) {
            grid_->setCurrentIndex(index);
            grid_->scrollTo(index);
            grid_->edit(index);
            break;
        }
    }
}

void TableDataWidget::delete_selected_rows()
{
    if (!saving_ && !read_only_) {
        prepare_for_model_reset();
        model_->deleteRows(selected_rows());
    }
}

void TableDataWidget::set_selected_cells(const QString& text, bool isNull)
{
    const int column = grid_->currentIndex().column();
    for (const int row : selected_rows()) {
        if (!saving_ && model_->flags(model_->index(row, column)) & Qt::ItemIsEditable) {
            model_->setCell(row, column, text, isNull);
        }
    }
}

void TableDataWidget::add_follow_actions(QMenu* menu, const QModelIndex& index)
{
    const auto names = column_names();
    for (const auto& value : foreign_keys_) {
        const auto key = value.toObject();
        if (key.value("column").toString() != names.at(index.column()) || model_->cellIsNull(index.row(), index.column())) {
            continue;
        }
        // A foreign key can span several columns, one entry each.
        QJsonArray filters;
        for (const auto& other : foreign_keys_) {
            const auto part = other.toObject();
            const int column = static_cast<int>(names.indexOf(part.value("column").toString()));
            if (part.value("name") == key.value("name") && column >= 0) {
                filters.append(QJsonObject{
                    {"column", part.value("referenced_column")},
                    {"operator", "equals"},
                    {"value", model_->cellText(index.row(), column)},
                });
            }
        }
        const auto table = key.value("referenced_table").toString();
        const QJsonObject target{
            {"schema", key.value("referenced_schema")}, {"table", table}, {"filters", filters}};
        connect(menu->addAction(tr("Go to Row in \"%1\"").arg(table)), &QAction::triggered, this,
            [this, target]() { emit followRequested(target); });
    }
}

void TableDataWidget::show_context_menu(const QPoint& pos)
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
    const auto name = column_names().at(index.column());
    const bool isNull = model_->cellIsNull(index.row(), index.column());
    const auto text = model_->cellText(index.row(), index.column());
    add_follow_actions(&menu, index);
    if (isNull) {
        menu.addAction(tr("Show Only NULL"), this, [=]() { add_filter(name, "is_null", {}); });
        menu.addAction(tr("Hide NULL"), this, [=]() { add_filter(name, "is_not_null", {}); });
    } else {
        menu.addAction(tr("Show Only This Value"), this, [=]() { add_filter(name, "equals", text); });
        menu.addAction(tr("Hide This Value"), this, [=]() { add_filter(name, "not_equals", text); });
    }
    menu.addAction(tr("Filter \"%1\"...").arg(name), this, [=]() { add_filter_from_dialog(name); });
    menu.addSeparator();
    menu.addAction(tr("View Value..."), this, [=]() { emit openCellRequested(index); });
    menu.addAction(tr("Copy Cell"), this, &TableDataWidget::copyCellRequested);
    menu.addAction(tr("Copy Row as JSON"), this, &TableDataWidget::copyRowJsonRequested);
    menu.addAction(tr("Copy Row as CSV"), this, &TableDataWidget::copyRowCsvRequested);
    menu.addSeparator();
    if (!saving_ && !read_only_) {
        if (model_->flags(index) & Qt::ItemIsEditable) {
            menu.addAction(tr("Set NULL\tCtrl+Backspace"), this, [this]() { set_selected_cells({}, true); });
            menu.addAction(tr("Set Empty Text"), this, [this]() { set_selected_cells({}, false); });
        }
        menu.addSeparator();
        if (model_->rowState(index.row()) != ResultTableModel::RowState::Added) {
            menu.addAction(tr("Edit in Form..."), this, &TableDataWidget::editInFormRequested);
        }
        menu.addAction(tr("Duplicate Row"), this, [=]() { add_row(index.row()); });
        menu.addAction(tr("Delete Rows\tDel"), this, &TableDataWidget::delete_selected_rows);
        if (model_->rowState(index.row()) != ResultTableModel::RowState::Unchanged) {
            menu.addAction(tr("Undo Changes to Row"), this, [=]() { model_->revertRow(index.row()); });
        }
    }
    menu.exec(grid_->viewport()->mapToGlobal(pos));
}

void TableDataWidget::update_change_buttons()
{
    const int count = model_->changedRowCount();
    save_button_->setVisible(count > 0 || saving_);
    save_button_->setText(saving_ ? tr("Stop") : count == 1 ? tr("Save 1 Row") : tr("Save %1 Rows").arg(count));
    discard_button_->setVisible(count > 0 && !saving_);
}

void TableDataWidget::set_saving(bool saving)
{
    saving_ = saving;
    grid_->setEnabled(!saving);
    for (auto* action : edit_actions_) {
        action->setEnabled(!saving);
    }
    spinner_->setVisible(saving);
    update_change_buttons();
}

void TableDataWidget::set_counting(bool counting)
{
    counting_ = counting;
    count_button_->setText(counting ? tr("Stop") : tr("Count Rows"));
    if (counting) {
        count_label_->setText(tr("Counting..."));
    }
}

void TableDataWidget::show_count(qint64 count)
{
    count_label_->setText(count < 0 ? QString()
            : count == 1            ? tr("1 row in total")
                                    : tr("%1 rows in total").arg(QLocale().toString(count)));
}

void TableDataWidget::prepare_for_model_reset()
{
    // An open editor belongs to the viewport. Moving the focus lets the view commit and close
    // it before its row disappears.
    const auto* focus = QApplication::focusWidget();
    if (focus && focus != grid_->viewport() && grid_->viewport()->isAncestorOf(focus)) {
        grid_->setFocus(Qt::OtherFocusReason);
    }
}
