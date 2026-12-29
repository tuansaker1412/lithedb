#pragma once

#include "schema_change_dialog.h"

class QLineEdit;
class QTableWidget;

class CreateTableDialog : public SchemaChangeDialog
{
    Q_OBJECT

public:
    explicit CreateTableDialog(const lith_models::TableTarget& target, QWidget* parent = nullptr);

    QJsonObject change() const override;

private:
    int add_column(const QString& name);

    QLineEdit* name_edit_ = nullptr;
    QTableWidget* columns_ = nullptr;
};
