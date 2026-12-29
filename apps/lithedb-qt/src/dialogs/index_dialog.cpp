#include "index_dialog.h"

#include <QCheckBox>
#include <QJsonArray>
#include <QLineEdit>
#include <QListWidget>
#include <QVBoxLayout>

IndexDialog::IndexDialog(const lith_models::TableTarget& target, const QStringList& columns, QWidget* parent)
    : SchemaChangeDialog(target, tr("Add Index"), parent)
{
    name_edit_ = new QLineEdit(this);
    add_field(tr("Name"), name_edit_);
    columns_ = new QListWidget(this);
    columns_->setDragDropMode(QAbstractItemView::InternalMove);
    for (const auto& column : columns) {
        auto* item = new QListWidgetItem(column, columns_);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable | Qt::ItemIsDragEnabled);
        item->setCheckState(Qt::Unchecked);
    }
    add_field(tr("Columns"), columns_);
    add_note(tr("Drag columns to change their order in the index."));
    unique_check_ = new QCheckBox(tr("Unique"), this);
    form()->addWidget(unique_check_);

    // Suggest a name until the user types one.
    connect(columns_, &QListWidget::itemChanged, this, [this]() {
        if (!name_edit_->isModified()) {
            const auto picked = picked_columns();
            name_edit_->setText(picked.isEmpty() ? QString() : target_.table + '_' + picked.join('_') + "_idx");
        }
    });
}

QStringList IndexDialog::picked_columns() const
{
    QStringList picked;
    for (int row = 0; row < columns_->count(); ++row) {
        if (columns_->item(row)->checkState() == Qt::Checked) {
            picked.append(columns_->item(row)->text());
        }
    }
    return picked;
}

QJsonObject IndexDialog::change() const
{
    return {
        {"action", "create_index"},
        {"table", target_.reference()},
        {"name", name_edit_->text().trimmed()},
        {"columns", QJsonArray::fromStringList(picked_columns())},
        {"unique", unique_check_->isChecked()},
    };
}
