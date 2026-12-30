#include "table_data_widget.h"

#include "../../dialogs/filter_dialog.h"
#include "../../models/preferences.h"
#include "../../models/result_table_model.h"
#include "../../table_model_utils.h"
#include "../../ui_helpers.h"
#include "inline_edit_delegate.h"
#include "typed_header_view.h"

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
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

TableDataWidget::TableDataWidget(QWidget* parent)
    : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(build_tool_row());
    layout->addWidget(build_filter_chips());

    model_ = new ResultTableModel(this);
    grid_ = new QTableView(this);
    grid_->setObjectName("tableDataGrid");
    grid_->setModel(model_);
    grid_->setItemDelegate(new InlineEditDelegate(grid_));
    grid_->setHorizontalHeader(new TypedHeaderView(grid_));
    grid_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    grid_->horizontalHeader()->setStretchLastSection(true);
    grid_->horizontalHeader()->setMinimumSectionSize(96);
    grid_->horizontalHeader()->setDefaultSectionSize(150);
    grid_->horizontalHeader()->setSortIndicatorShown(true);
    grid_->horizontalHeader()->setSortIndicatorClearable(true);
    grid_->horizontalHeader()->setSectionsClickable(true);
    grid_->horizontalHeader()->setHighlightSections(false);
    grid_->verticalHeader()->hide();
    grid_->verticalHeader()->setDefaultSectionSize(29);
    grid_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    grid_->setSelectionBehavior(QAbstractItemView::SelectRows);
    grid_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    grid_->setSortingEnabled(false);
    grid_->setContextMenuPolicy(Qt::CustomContextMenu);
    grid_->setAccessibleName(tr("Table data grid"));
    grid_->setWhatsThis(tr("Double-click a cell or press F2 to edit it. Changes to any number of rows are kept until "
                           "you press Save. Right-click for filters, NULL and foreign keys."));

    stack_ = new QStackedWidget(this);
    stack_->addWidget(lith_ui::make_loading_state(tr("Loading rows"), QString()));
    stack_->addWidget(lith_ui::make_empty_state(
        tr("No rows here"), tr("The table is empty, or the filters hide every row."), "table"));
    stack_->addWidget(grid_);
    stack_->setCurrentIndex(1);
    // In a short window the rows give way before the bars do.
    stack_->setMinimumHeight(60);
    layout->addWidget(stack_, 1);
    changes_row_ = build_changes_row();
    layout->addWidget(changes_row_);
    layout->addWidget(build_footer_row());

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

QWidget* TableDataWidget::build_tool_row()
{
    QHBoxLayout* row = nullptr;
    auto* bar = lith_ui::make_row("toolRow", row, this);
    condition_edit_ = new QLineEdit(this);
    condition_edit_->setPlaceholderText(tr("Filter with SQL, such as city = 'Hanoi'"));
    condition_edit_->setToolTip(tr("A condition as after WHERE. Press Enter to use it."));
    condition_edit_->addAction(lith_ui::icon("filter", lith_ui::IconTone::Muted), QLineEdit::LeadingPosition);
    condition_edit_->setClearButtonEnabled(true);
    condition_edit_->setAccessibleName(tr("WHERE condition"));
    condition_edit_->setMinimumWidth(120);
    auto* add = lith_ui::make_button(tr("Add Filter"), "plus", this);
    auto* reload = lith_ui::make_icon_button("refresh", tr("Reload table data (F5)"), this);
    auto* exportButton = lith_ui::make_button(tr("Export"), "export", this);
    exportButton->setToolTip(tr("Save the rows of the table to a file"));
    auto* importButton = lith_ui::make_button(tr("Import"), "import", this);
    importButton->setToolTip(tr("Add the rows of a CSV file to the table"));
    edit_actions_.append(importButton);
    row->addWidget(condition_edit_, 1);
    row->addWidget(add);
    row->addWidget(reload);
    row->addWidget(exportButton);
    row->addWidget(importButton);
    connect(reload, &QToolButton::clicked, this, &TableDataWidget::reloadRequested);
    connect(exportButton, &QPushButton::clicked, this, &TableDataWidget::exportRequested);
    connect(importButton, &QPushButton::clicked, this, &TableDataWidget::importRequested);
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
    return bar;
}

QWidget* TableDataWidget::build_filter_chips()
{
    QHBoxLayout* chips = nullptr;
    filter_chips_ = lith_ui::make_row("toolRow", chips, this);
    chips->setContentsMargins(12, 5, 12, 5);
    chips->setSpacing(6);
    filter_chips_->hide();
    return filter_chips_;
}

QWidget* TableDataWidget::build_changes_row()
{
    QHBoxLayout* row = nullptr;
    auto* bar = lith_ui::make_row("changesRow", row, this);
    changes_label_ = new QLabel(bar);
    changes_label_->setObjectName("strongText");
    changes_detail_ = new QLabel(bar);
    changes_detail_->setObjectName("dimCaption");
    discard_button_ = lith_ui::make_button(tr("Discard"), QString(), bar);
    discard_button_->setToolTip(tr("Forget all changes that are not saved"));
    save_button_ = lith_ui::make_primary_button(tr("Save"), QString(), bar);
    save_button_->setToolTip(tr("Save all changes in one transaction"));
    row->addWidget(changes_label_);
    row->addWidget(changes_detail_);
    row->addStretch(1);
    row->addWidget(discard_button_);
    row->addWidget(save_button_);
    return bar;
}

QWidget* TableDataWidget::build_footer_row()
{
    QHBoxLayout* row = nullptr;
    auto* bar = lith_ui::make_row("footerRow", row, this);
    row->setContentsMargins(8, 4, 8, 4);
    auto* add = lith_ui::make_flat_button(tr("Add Row"), "plus", bar);
    add->setAccessibleName(tr("Add row"));
    auto* more = lith_ui::make_icon_button("more", tr("Actions for the selected rows"), bar);
    more->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(more);
    more->setMenu(menu);
    auto* duplicate = menu->addAction(lith_ui::icon("copy"), tr("Duplicate Row"));
    auto* form = menu->addAction(tr("Edit in Form..."));
    auto* remove = menu->addAction(tr("Delete Rows\tDel"));
    edit_actions_.append(add);
    edit_actions_.append(more);

    spinner_ = new QProgressBar(bar);
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedWidth(72);
    spinner_->hide();
    status_label_ = new QLabel(tr("No data loaded"), bar);
    status_label_->setObjectName("dimCaption");
    count_label_ = new QLabel(bar);
    count_label_->setObjectName("dimCaption");
    count_button_ = lith_ui::make_flat_button(tr("Count All"), QString(), bar);
    count_button_->setToolTip(tr("Count all rows that match the filters. This can take a while on a large table."));
    page_size_combo_ = new QComboBox(bar);
    for (const int size : lith_models::preferences::PageSizes) {
        page_size_combo_->addItem(QString::number(size));
    }
    page_size_combo_->setCurrentText(QString::number(lith_models::preferences::page_size()));
    page_size_combo_->setAccessibleName(tr("Rows per page"));
    page_size_combo_->setToolTip(tr("Rows per page"));
    prev_button_ = lith_ui::make_icon_button("chevron-left", tr("Previous page"), bar);
    next_button_ = lith_ui::make_icon_button("chevron-right", tr("Next page"), bar);
    prev_button_->setEnabled(false);
    next_button_->setEnabled(false);
    row->addWidget(add);
    row->addWidget(more);
    row->addStretch(1);
    row->addWidget(spinner_);
    row->addWidget(status_label_);
    row->addWidget(count_label_);
    row->addWidget(count_button_);
    row->addWidget(page_size_combo_);
    row->addWidget(prev_button_);
    row->addWidget(next_button_);

    connect(add, &QPushButton::clicked, this, [this]() { add_row(-1); });
    connect(duplicate, &QAction::triggered, this, [this]() {
        const auto rows = selected_rows();
        if (!rows.isEmpty()) {
            add_row(rows.first());
        }
    });
    connect(form, &QAction::triggered, this, &TableDataWidget::editInFormRequested);
    connect(remove, &QAction::triggered, this, &TableDataWidget::delete_selected_rows);
    return bar;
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
    auto* chips = static_cast<QHBoxLayout*>(filter_chips_->layout());
    while (auto* item = chips->takeAt(0)) {
        if (item->widget()) {
            item->widget()->hide();
            item->widget()->deleteLater();
        }
        delete item;
    }
    for (int position = 0; position < filters_.size(); ++position) {
        const auto text = FilterDialog::describe(filters_.at(position).toObject());
        auto* chip = new QPushButton(text + QStringLiteral("  \u00d7"), filter_chips_);
        chip->setObjectName("filterChip");
        chip->setAccessibleName(tr("Remove filter: %1").arg(text));
        chip->setToolTip(tr("Remove this filter"));
        chips->addWidget(chip);
        connect(chip, &QPushButton::clicked, this, [this, position]() {
            filters_.removeAt(position);
            show_filters();
            emit queryChanged();
        });
    }
    chips->addStretch(1);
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
            column.type = type;
            column.number = lith_table::is_numeric_type(type);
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
    int edited = 0;
    int added = 0;
    int deleted = 0;
    for (int row = 0; count > 0 && row < model_->rowCount(); ++row) {
        const auto state = model_->rowState(row);
        edited += state == ResultTableModel::RowState::Edited;
        added += state == ResultTableModel::RowState::Added;
        deleted += state == ResultTableModel::RowState::Deleted;
    }
    QStringList parts;
    for (const auto& [number, text] :
        {std::pair(edited, tr("%1 edited")), std::pair(added, tr("%1 added")), std::pair(deleted, tr("%1 deleted"))}) {
        if (number > 0) {
            parts.append(text.arg(number));
        }
    }
    changes_row_->setVisible(count > 0 || saving_);
    changes_label_->setText(saving_ ? tr("Saving...") : count == 1 ? tr("1 unsaved row") : tr("%1 unsaved rows").arg(count));
    changes_detail_->setText(saving_ ? QString() : parts.join(", "));
    save_button_->setText(saving_ ? tr("Stop") : count == 1 ? tr("Save 1 Row") : tr("Save %1 Rows").arg(count));
    discard_button_->setVisible(count > 0 && !saving_);
}

void TableDataWidget::show_loading(bool loading)
{
    ready_ = false;
    spinner_->setVisible(loading);
    if (loading) {
        status_label_->setText(tr("Loading..."));
    }
}

void TableDataWidget::show_range(quint64 first, int count)
{
    range_text_ = count == 0 ? tr("No rows") : tr("Rows %1 to %2").arg(first).arg(first + count - 1);
    restore_range();
}

void TableDataWidget::restore_range()
{
    ready_ = true;
    status_label_->setText(range_text_);
}

bool TableDataWidget::is_ready() const { return ready_; }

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
    count_button_->setText(counting ? tr("Stop") : tr("Count All"));
    if (counting) {
        count_label_->setText(tr("Counting..."));
    }
}

void TableDataWidget::show_count(qint64 count)
{
    count_label_->setText(count < 0 ? QString()
            : count == 1            ? tr("of 1")
                                    : tr("of %1").arg(QLocale().toString(count)));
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
