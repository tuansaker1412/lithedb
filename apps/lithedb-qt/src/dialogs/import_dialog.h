#pragma once

#include "transfer_dialog.h"

#include <QJsonArray>

class QCheckBox;
class QTableWidget;

/// Maps the columns of a CSV file to the columns of a table.
class ImportDialog : public TransferDialog
{
    Q_OBJECT

public:
    /// `columns` are described the way the bridge does.
    ImportDialog(const lith_models::TableTarget& target, const QJsonArray& columns, QWidget* parent = nullptr);

    QJsonObject options() const override;
    /// Shows the first rows of the file at `path`.
    void set_preview(const QString& path, const QJsonObject& preview);

signals:
    /// Without a delimiter it is detected.
    void previewRequested(const QString& path, const QString& delimiter);

protected:
    QString choose_file() override;
    void file_changed() override;

private:
    void fill_mapping();
    void show_samples();
    QComboBox* source_combo(int row) const;

    QJsonArray columns_;
    QJsonArray rows_;
    QString previewed_path_;
    QComboBox* delimiter_combo_ = nullptr;
    QCheckBox* header_check_ = nullptr;
    QCheckBox* null_check_ = nullptr;
    QTableWidget* mapping_ = nullptr;
};
