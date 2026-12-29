#pragma once

#include "../models/table_target.h"

#include <QDialog>
#include <QJsonObject>
#include <QStringList>

class QComboBox;
class QLabel;
class QPushButton;
class QVBoxLayout;

/// Base of the forms that describe a schema change. The bridge turns the change into SQL,
/// which the user reviews before anything runs.
class SchemaChangeDialog : public QDialog
{
    Q_OBJECT

public:
    /// The change in the format of the `build-ddl` command.
    virtual QJsonObject change() const = 0;

    const lith_models::TableTarget& target() const;
    void show_error(const QString& error);
    void set_busy(bool busy);

signals:
    void reviewRequested();

protected:
    SchemaChangeDialog(const lith_models::TableTarget& target, const QString& title, QWidget* parent);

    QVBoxLayout* form() const;
    void add_field(const QString& caption, QWidget* field);
    QLabel* add_note(const QString& text);
    /// An editable list of the common column types of the engine.
    QComboBox* make_type_combo(QWidget* parent) const;

    lith_models::TableTarget target_;

private:
    QVBoxLayout* form_ = nullptr;
    QLabel* error_label_ = nullptr;
    QPushButton* review_button_ = nullptr;
};
