#include "foreign_key_dialog.h"

#include "../components/table/typed_header_view.h"

#include <QComboBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

ForeignKeyDialog::ForeignKeyDialog(
    const lith_models::TableTarget& target, const QStringList& columns, QWidget* parent)
    : SchemaChangeDialog(target, tr("Add Foreign Key"), parent)
    , columns_(columns)
{
    resize(560, 700);
    name_edit_ = new QLineEdit(this);
    name_edit_->setPlaceholderText(tr("Named by the server when empty"));
    add_field(tr("Name"), name_edit_);
    if (target.driver == "PostgreSQL") {
        schema_combo_ = new QComboBox(this);
        schema_combo_->addItem(target.schema);
        add_field(tr("Referenced schema"), schema_combo_);
        connect(schema_combo_, &QComboBox::currentTextChanged, this, &ForeignKeyDialog::tablesRequested);
    }
    table_combo_ = new QComboBox(this);
    add_field(tr("Referenced table"), table_combo_);
    connect(table_combo_, &QComboBox::currentTextChanged, this, [this](const QString& table) {
        set_referenced_columns(schema(), table, {});
        if (!table.isEmpty()) {
            emit columnsRequested(schema(), table);
        }
    });

    pairs_ = new QTableWidget(0, 2, this);
    pairs_->setHorizontalHeader(new TypedHeaderView(pairs_));
    pairs_->setHorizontalHeaderLabels({tr("Column"), tr("Referenced column")});
    pairs_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    pairs_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    pairs_->verticalHeader()->hide();
    pairs_->verticalHeader()->setDefaultSectionSize(52);
    pairs_->setMinimumHeight(150);
    pairs_->setSelectionBehavior(QAbstractItemView::SelectRows);
    add_field(tr("Columns"), pairs_);
    auto* actions = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add Pair"), this);
    auto* remove = new QPushButton(tr("Remove Pair"), this);
    for (auto* button : {add, remove}) {
        button->setAutoDefault(false);
        actions->addWidget(button);
    }
    actions->addStretch(1);
    form()->addLayout(actions);
    connect(add, &QPushButton::clicked, this, [this]() { add_pair(); });
    connect(remove, &QPushButton::clicked, this, [this]() {
        if (pairs_->rowCount() > 1) {
            pairs_->removeRow(pairs_->currentRow() < 0 ? pairs_->rowCount() - 1 : pairs_->currentRow());
        }
    });

    auto* rules = new QGridLayout;
    const auto rule = [&](const QString& caption, int column) {
        auto* label = new QLabel(caption, this);
        label->setObjectName("fieldCaption");
        auto* combo = new QComboBox(this);
        combo->addItems({"NO ACTION", "RESTRICT", "CASCADE", "SET NULL", "SET DEFAULT"});
        combo->setAccessibleName(caption);
        rules->addWidget(label, 0, column);
        rules->addWidget(combo, 1, column);
        return combo;
    };
    on_delete_ = rule(tr("On delete"), 0);
    on_update_ = rule(tr("On update"), 1);
    form()->addLayout(rules);
    add_pair();
}

QString ForeignKeyDialog::schema() const
{
    return schema_combo_ ? schema_combo_->currentText() : QString();
}

QComboBox* ForeignKeyDialog::cell(int row, int column) const
{
    return qobject_cast<QComboBox*>(pairs_->cellWidget(row, column));
}

void ForeignKeyDialog::add_pair()
{
    const int row = pairs_->rowCount();
    pairs_->insertRow(row);
    const QStringList* choices[] = {&columns_, &referenced_columns_};
    for (int column = 0; column < 2; ++column) {
        auto* combo = new QComboBox(pairs_);
        combo->addItems(*choices[column]);
        combo->setAccessibleName(pairs_->horizontalHeaderItem(column)->text());
        pairs_->setCellWidget(row, column, combo);
    }
}

void ForeignKeyDialog::load()
{
    if (schema_combo_) {
        emit schemasRequested();
    }
    emit tablesRequested(schema());
}

void ForeignKeyDialog::set_schemas(const QStringList& schemas)
{
    const auto current = schema_combo_->currentText();
    const QSignalBlocker blocker(schema_combo_);
    schema_combo_->clear();
    schema_combo_->addItems(schemas);
    schema_combo_->setCurrentText(current);
}

void ForeignKeyDialog::set_tables(const QString& schema, const QStringList& tables)
{
    if (schema == this->schema()) {
        table_combo_->clear();
        table_combo_->addItems(tables);
    }
}

void ForeignKeyDialog::set_referenced_columns(
    const QString& schema, const QString& table, const QStringList& columns)
{
    if (schema != this->schema() || table != table_combo_->currentText()) {
        return;
    }
    referenced_columns_ = columns;
    for (int row = 0; row < pairs_->rowCount(); ++row) {
        cell(row, 1)->clear();
        cell(row, 1)->addItems(columns);
    }
}

QJsonObject ForeignKeyDialog::change() const
{
    QJsonArray columns;
    QJsonArray referenced;
    for (int row = 0; row < pairs_->rowCount(); ++row) {
        columns.append(cell(row, 0)->currentText());
        referenced.append(cell(row, 1)->currentText());
    }
    // NO ACTION is the default, so it is left out of the SQL.
    const auto action = [](const QComboBox* combo) {
        return combo->currentIndex() == 0 ? QString() : combo->currentText();
    };
    return {
        {"action", "add_foreign_key"},
        {"table", target_.reference()},
        {"name", name_edit_->text().trimmed()},
        {"columns", columns},
        {"referenced_table", QJsonObject{{"schema", schema()}, {"name", table_combo_->currentText()}}},
        {"referenced_columns", referenced},
        {"on_delete", action(on_delete_)},
        {"on_update", action(on_update_)},
    };
}
