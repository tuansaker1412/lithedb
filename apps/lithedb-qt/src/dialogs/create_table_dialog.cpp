#include "create_table_dialog.h"

#include "../components/table/typed_header_view.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

enum Column { Name, Type, PrimaryKey, NotNull, AutoIncrement, Default, ColumnCount };

} // namespace

CreateTableDialog::CreateTableDialog(const lith_models::TableTarget& target, QWidget* parent)
    : SchemaChangeDialog(target, tr("New Table"), parent)
{
    resize(820, 520);
    name_edit_ = new QLineEdit(this);
    add_field(tr("Table name"), name_edit_);

    columns_ = new QTableWidget(0, ColumnCount, this);
    columns_->setHorizontalHeader(new TypedHeaderView(columns_));
    columns_->setHorizontalHeaderLabels(
        {tr("Name"), tr("Type"), tr("Key"), tr("Not null"), tr("Auto inc."), tr("Default (SQL)")});
    columns_->verticalHeader()->hide();
    columns_->verticalHeader()->setDefaultSectionSize(52);
    columns_->setSelectionBehavior(QAbstractItemView::SelectRows);
    columns_->setSelectionMode(QAbstractItemView::SingleSelection);
    columns_->setEditTriggers(QAbstractItemView::AllEditTriggers);
    auto* header = columns_->horizontalHeader();
    header->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    header->setSectionResizeMode(QHeaderView::ResizeToContents);
    header->setSectionResizeMode(Name, QHeaderView::Stretch);
    header->setSectionResizeMode(Default, QHeaderView::Stretch);
    header->setSectionResizeMode(Type, QHeaderView::Fixed);
    columns_->setColumnWidth(Type, 190);
    add_field(tr("Columns"), columns_);

    auto* actions = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add Column"), this);
    auto* remove = new QPushButton(tr("Remove Column"), this);
    for (auto* button : {add, remove}) {
        button->setAutoDefault(false);
        actions->addWidget(button);
    }
    actions->addStretch(1);
    form()->addLayout(actions);
    add_note(tr("Defaults are SQL, so put text in single quotes."));

    connect(add, &QPushButton::clicked, this, [this]() {
        const int row = add_column(QString());
        columns_->setCurrentCell(row, Name);
        columns_->editItem(columns_->item(row, Name));
    });
    connect(remove, &QPushButton::clicked, this, [this]() { columns_->removeRow(columns_->currentRow()); });

    const int id = add_column("id");
    qobject_cast<QComboBox*>(columns_->cellWidget(id, Type))
        ->setCurrentText(target.driver == "SQLite" ? "INTEGER" : "bigint");
    for (const int column : {PrimaryKey, NotNull, AutoIncrement}) {
        columns_->item(id, column)->setCheckState(Qt::Checked);
    }
    name_edit_->setFocus();
}

int CreateTableDialog::add_column(const QString& name)
{
    const int row = columns_->rowCount();
    columns_->insertRow(row);
    columns_->setItem(row, Name, new QTableWidgetItem(name));
    auto* type = make_type_combo(columns_);
    type->setAccessibleName(tr("Column type"));
    columns_->setCellWidget(row, Type, type);
    for (const int column : {PrimaryKey, NotNull, AutoIncrement}) {
        auto* item = new QTableWidgetItem;
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
        columns_->setItem(row, column, item);
    }
    columns_->setItem(row, Default, new QTableWidgetItem);
    return row;
}

QJsonObject CreateTableDialog::change() const
{
    QJsonArray columns;
    for (int row = 0; row < columns_->rowCount(); ++row) {
        const auto checked = [&](int column) { return columns_->item(row, column)->checkState() == Qt::Checked; };
        QJsonObject column{
            {"name", columns_->item(row, Name)->text().trimmed()},
            {"data_type", qobject_cast<QComboBox*>(columns_->cellWidget(row, Type))->currentText()},
            {"primary_key", checked(PrimaryKey)},
            {"nullable", !checked(NotNull)},
            {"auto_increment", checked(AutoIncrement)},
        };
        const auto value = columns_->item(row, Default)->text().trimmed();
        if (!value.isEmpty()) {
            column.insert("default_value", value);
        }
        columns.append(column);
    }
    auto table = target_.reference();
    table.insert("name", name_edit_->text().trimmed());
    return {{"action", "create_table"}, {"table", table}, {"columns", columns}};
}
