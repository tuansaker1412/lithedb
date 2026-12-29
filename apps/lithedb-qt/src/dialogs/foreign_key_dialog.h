#pragma once

#include "schema_change_dialog.h"

class QComboBox;
class QLineEdit;
class QTableWidget;

class ForeignKeyDialog : public SchemaChangeDialog
{
    Q_OBJECT

public:
    ForeignKeyDialog(const lith_models::TableTarget& target, const QStringList& columns, QWidget* parent = nullptr);

    QJsonObject change() const override;

    /// Asks for the first lists. Call it once the signals are connected.
    void load();
    void set_schemas(const QStringList& schemas);
    void set_tables(const QString& schema, const QStringList& tables);
    void set_referenced_columns(const QString& schema, const QString& table, const QStringList& columns);

signals:
    void schemasRequested();
    void tablesRequested(const QString& schema);
    void columnsRequested(const QString& schema, const QString& table);

private:
    void add_pair();
    QString schema() const;
    QComboBox* cell(int row, int column) const;

    QStringList columns_;
    QStringList referenced_columns_;
    QLineEdit* name_edit_ = nullptr;
    QComboBox* schema_combo_ = nullptr;
    QComboBox* table_combo_ = nullptr;
    QTableWidget* pairs_ = nullptr;
    QComboBox* on_delete_ = nullptr;
    QComboBox* on_update_ = nullptr;
};
