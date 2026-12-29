#include "column_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QVBoxLayout>

ColumnDialog::ColumnDialog(const lith_models::TableTarget& target, const QJsonObject& column, QWidget* parent)
    : SchemaChangeDialog(target, column.isEmpty() ? tr("Add Column") : tr("Edit Column"), parent)
    , original_(column)
{
    name_edit_ = new QLineEdit(column.value("name").toString(), this);
    add_field(tr("Name"), name_edit_);
    type_combo_ = make_type_combo(this);
    if (!column.isEmpty()) {
        type_combo_->setCurrentText(column.value("data_type").toString());
    }
    add_field(tr("Type"), type_combo_);
    default_edit_ = new QLineEdit(column.value("default_value").toString(), this);
    default_edit_->setPlaceholderText(tr("No default"));
    add_field(tr("Default (SQL)"), default_edit_);
    nullable_check_ = new QCheckBox(tr("Allow NULL"), this);
    nullable_check_->setChecked(column.value("nullable").toBool(true));
    form()->addWidget(nullable_check_);

    if (target.driver == "SQLite" && !column.isEmpty()) {
        for (QWidget* field : QList<QWidget*>{type_combo_, default_edit_, nullable_check_}) {
            field->setEnabled(false);
        }
        add_note(tr("SQLite can only rename an existing column."));
    } else {
        add_note(tr("The default is SQL, so put text in single quotes."));
    }
}

QJsonObject ColumnDialog::change() const
{
    const auto name = name_edit_->text().trimmed();
    const auto type = type_combo_->currentText().trimmed();
    const auto value = default_edit_->text().trimmed();
    const bool nullable = nullable_check_->isChecked();
    QJsonObject change{{"table", target_.reference()}};
    if (original_.isEmpty()) {
        QJsonObject column{{"name", name}, {"data_type", type}, {"nullable", nullable}};
        if (!value.isEmpty()) {
            column.insert("default_value", value);
        }
        change.insert("action", "add_column");
        change.insert("column", column);
        return change;
    }
    // Only what was edited is sent, so the rest keeps the value it has on the server.
    change.insert("action", "alter_column");
    change.insert("column", original_.value("name"));
    if (name != original_.value("name").toString()) {
        change.insert("new_name", name);
    }
    if (type != original_.value("data_type").toString()) {
        change.insert("data_type", type);
    }
    if (nullable != original_.value("nullable").toBool()) {
        change.insert("nullable", nullable);
    }
    if (value != original_.value("default_value").toString().trimmed()) {
        if (value.isEmpty()) {
            change.insert("drop_default", true);
        } else {
            change.insert("set_default", value);
        }
    }
    return change;
}
