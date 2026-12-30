#pragma once

#include <QDialog>
#include <QJsonObject>
#include <QStringList>

class QComboBox;
class QLineEdit;

/// Describes a condition on one column, in the format of the `fetch-table` command.
class FilterDialog : public QDialog
{
    Q_OBJECT

public:
    FilterDialog(const QStringList& columns, const QString& column, QWidget* parent = nullptr);

    QJsonObject filter() const;
    /// A short text for a filter, such as `price > 10`.
    static QString describe(const QJsonObject& filter);

private:
    QComboBox* column_combo_ = nullptr;
    QComboBox* operator_combo_ = nullptr;
    QLineEdit* value_edit_ = nullptr;
};
