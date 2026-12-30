#pragma once

#include "../models/table_target.h"

#include <QDialog>
#include <QJsonObject>

class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

/// Base of the export and import dialogs: a file, options, progress and a Stop button.
class TransferDialog : public QDialog
{
    Q_OBJECT

public:
    /// The options in the format of the bridge command.
    virtual QJsonObject options() const = 0;

    const lith_models::TableTarget& target() const;
    void show_error(const QString& error);
    void show_progress(qint64 rows);
    void set_running(bool running);
    void reject() override;

signals:
    void startRequested();
    void stopRequested();

protected:
    TransferDialog(
        const lith_models::TableTarget& target, const QString& title, const QString& startText, QWidget* parent);

    virtual QString choose_file() = 0;
    /// Called when the start button is pressed. Returns false to stay in the dialog.
    virtual bool confirm_start();
    virtual void file_changed() {}
    QString path() const;
    void set_path(const QString& path);
    QComboBox* make_delimiter_combo();
    void set_ready(bool ready);

    lith_models::TableTarget target_;
    QVBoxLayout* content_ = nullptr;
    QFormLayout* form_ = nullptr;

private:
    void update_buttons();

    bool running_ = false;
    bool ready_ = true;
    QWidget* body_ = nullptr;
    QLineEdit* path_edit_ = nullptr;
    QLabel* error_label_ = nullptr;
    QLabel* status_label_ = nullptr;
    QPushButton* start_button_ = nullptr;
    QPushButton* close_button_ = nullptr;
};
