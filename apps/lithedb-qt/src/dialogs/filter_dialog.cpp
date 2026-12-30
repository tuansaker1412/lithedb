#include "filter_dialog.h"

#include "../ui_helpers.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

struct Operator {
    const char* name;
    const char* label;
    const char* symbol;
};

constexpr Operator Operators[] = {
    {"equals", "is equal to", "="},
    {"not_equals", "is not equal to", "\u2260"},
    {"contains", "contains", "contains"},
    {"starts_with", "starts with", "starts with"},
    {"less", "is less than", "<"},
    {"less_or_equal", "is at most", "\u2264"},
    {"greater", "is greater than", ">"},
    {"greater_or_equal", "is at least", "\u2265"},
    {"is_null", "is NULL", "is NULL"},
    {"is_not_null", "is not NULL", "is not NULL"},
};

bool takes_value(const QString& name)
{
    return name != "is_null" && name != "is_not_null";
}

} // namespace

FilterDialog::FilterDialog(const QStringList& columns, const QString& column, QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Add Filter"));
    setModal(true);
    setMinimumWidth(420);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);
    auto* titleLabel = new QLabel(tr("Add Filter"), this);
    titleLabel->setObjectName("windowTitle");
    layout->addWidget(titleLabel);
    auto* form = new QFormLayout;
    form->setVerticalSpacing(10);
    column_combo_ = new QComboBox(this);
    column_combo_->addItems(columns);
    column_combo_->setCurrentText(column);
    operator_combo_ = new QComboBox(this);
    for (const auto& entry : Operators) {
        operator_combo_->addItem(tr(entry.label), QString(entry.name));
    }
    value_edit_ = new QLineEdit(this);
    form->addRow(tr("Column"), column_combo_);
    form->addRow(tr("Condition"), operator_combo_);
    form->addRow(tr("Value"), value_edit_);
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Add Filter"));
    lith_ui::set_role(buttons->button(QDialogButtonBox::Ok), "primaryButton");
    layout->addWidget(buttons);
    connect(operator_combo_, &QComboBox::currentIndexChanged, this, [this]() {
        value_edit_->setEnabled(takes_value(operator_combo_->currentData().toString()));
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    value_edit_->setFocus();
}

QJsonObject FilterDialog::filter() const
{
    return {
        {"column", column_combo_->currentText()},
        {"operator", operator_combo_->currentData().toString()},
        {"value", value_edit_->text()},
    };
}

QString FilterDialog::describe(const QJsonObject& filter)
{
    const auto name = filter.value("operator").toString();
    QString text = filter.value("column").toString();
    for (const auto& entry : Operators) {
        if (name == entry.name) {
            text += ' ' + QString::fromUtf8(entry.symbol);
        }
    }
    if (takes_value(name)) {
        auto value = filter.value("value").toString().simplified();
        text += ' ' + (value.size() > 30 ? value.left(29) + QChar(0x2026) : value);
    }
    return text;
}
