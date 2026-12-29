#pragma once

#include "schema_change_dialog.h"

class QCheckBox;
class QLineEdit;
class QListWidget;

class IndexDialog : public SchemaChangeDialog
{
    Q_OBJECT

public:
    IndexDialog(const lith_models::TableTarget& target, const QStringList& columns, QWidget* parent = nullptr);

    QJsonObject change() const override;

private:
    QStringList picked_columns() const;

    QLineEdit* name_edit_ = nullptr;
    QListWidget* columns_ = nullptr;
    QCheckBox* unique_check_ = nullptr;
};
