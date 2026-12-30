#pragma once

#include "transfer_dialog.h"

class QCheckBox;

class ExportDialog : public TransferDialog
{
    Q_OBJECT

public:
    /// With `filtered` set, the user can export only the rows that match the current filters.
    ExportDialog(const lith_models::TableTarget& target, bool filtered, QWidget* parent = nullptr);

    QJsonObject options() const override;
    bool only_filtered() const;

protected:
    QString choose_file() override;
    bool confirm_start() override;

private:
    QString suffix() const;
    void use_suffix();

    QString confirmed_path_;
    QComboBox* format_combo_ = nullptr;
    QComboBox* rows_combo_ = nullptr;
    QComboBox* delimiter_combo_ = nullptr;
    QCheckBox* header_check_ = nullptr;
    QCheckBox* mark_check_ = nullptr;
};
