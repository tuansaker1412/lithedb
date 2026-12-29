#pragma once

#include "schema_change_dialog.h"

class QCheckBox;
class QComboBox;
class QLineEdit;

/// Adds a column, or edits `column` when it is given as the bridge described it.
class ColumnDialog : public SchemaChangeDialog
{
    Q_OBJECT

public:
    ColumnDialog(const lith_models::TableTarget& target, const QJsonObject& column, QWidget* parent = nullptr);

    QJsonObject change() const override;

private:
    QJsonObject original_;
    QLineEdit* name_edit_ = nullptr;
    QComboBox* type_combo_ = nullptr;
    QCheckBox* nullable_check_ = nullptr;
    QLineEdit* default_edit_ = nullptr;
};
