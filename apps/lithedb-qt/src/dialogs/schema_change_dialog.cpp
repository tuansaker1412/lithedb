#include "schema_change_dialog.h"

#include "../ui_helpers.h"

#include <QComboBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

namespace {

QStringList column_types(const QString& driver)
{
    if (driver == "SQLite") {
        return {"INTEGER", "TEXT", "REAL", "NUMERIC", "BLOB", "DATE", "DATETIME", "BOOLEAN"};
    }
    if (driver == "MySQL") {
        return {"int", "bigint", "smallint", "tinyint(1)", "decimal(10,2)", "double", "varchar(255)", "char(36)",
            "text", "longtext", "date", "time", "datetime", "timestamp", "json", "blob"};
    }
    return {"integer", "bigint", "smallint", "numeric(10,2)", "double precision", "text", "varchar(255)", "boolean",
        "date", "time", "timestamp", "timestamptz", "uuid", "jsonb", "bytea", "inet"};
}

} // namespace

SchemaChangeDialog::SchemaChangeDialog(
    const lith_models::TableTarget& target, const QString& title, QWidget* parent)
    : QDialog(parent)
    , target_(target)
{
    setWindowTitle(title);
    setModal(true);
    setMinimumWidth(480);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);

    auto* titleLabel = new QLabel(title, this);
    titleLabel->setObjectName("windowTitle");
    layout->addWidget(titleLabel);
    QStringList path{target.database, target.schema, target.table};
    path.removeAll(QString());
    auto* pathLabel = new QLabel(path.join(" / "), this);
    pathLabel->setObjectName("dimCaption");
    pathLabel->setTextFormat(Qt::PlainText);
    layout->addWidget(pathLabel);

    layout->addWidget(lith_ui::create_dialog_card(this, form_), 1);

    error_label_ = new QLabel(this);
    error_label_->setObjectName("dangerBanner");
    error_label_->setAccessibleName(tr("Error"));
    error_label_->setTextFormat(Qt::PlainText);
    error_label_->setWordWrap(true);
    error_label_->hide();
    layout->addWidget(error_label_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    review_button_ = buttons->addButton(tr("Review SQL..."), QDialogButtonBox::ActionRole);
    review_button_->setObjectName("accentPillButton");
    review_button_->style()->unpolish(review_button_);
    review_button_->style()->polish(review_button_);
    review_button_->setDefault(true);
    layout->addWidget(buttons);
    connect(review_button_, &QPushButton::clicked, this, [this]() {
        show_error(QString());
        emit reviewRequested();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

const lith_models::TableTarget& SchemaChangeDialog::target() const { return target_; }

QVBoxLayout* SchemaChangeDialog::form() const { return form_; }

void SchemaChangeDialog::show_error(const QString& error)
{
    error_label_->setText(error);
    error_label_->setVisible(!error.isEmpty());
}

void SchemaChangeDialog::set_busy(bool busy)
{
    review_button_->setEnabled(!busy);
}

void SchemaChangeDialog::add_field(const QString& caption, QWidget* field)
{
    auto* label = new QLabel(caption, this);
    label->setObjectName("fieldCaption");
    label->setBuddy(field);
    field->setAccessibleName(caption);
    form_->addWidget(label);
    form_->addWidget(field);
}

QLabel* SchemaChangeDialog::add_note(const QString& text)
{
    auto* note = new QLabel(text, this);
    note->setObjectName("dimCaption");
    note->setWordWrap(true);
    form_->addWidget(note);
    return note;
}

QComboBox* SchemaChangeDialog::make_type_combo(QWidget* parent) const
{
    auto* combo = new QComboBox(parent);
    combo->setEditable(true);
    combo->setInsertPolicy(QComboBox::NoInsert);
    combo->addItems(column_types(target_.driver));
    // Completing inline would turn a typed "char" into "char(36)".
    combo->setCompleter(nullptr);
    return combo;
}
