#pragma once

#include <QDialog>
#include <QStringList>

class QCheckBox;
class QLabel;
class QPushButton;
class QVBoxLayout;
class SqlEditor;

/// Shows SQL. After `make_runnable` it also asks to run exactly the statements shown.
class SqlPreviewDialog : public QDialog
{
    Q_OBJECT

public:
    SqlPreviewDialog(const QString& title, const QString& caption, QWidget* parent = nullptr);

    void set_sql(const QString& sql);
    void set_statements(const QStringList& statements);
    QStringList statements() const;

    void make_runnable(const QString& runText, bool destructive);
    void show_warning(const QString& warning);
    void show_error(const QString& error);
    /// An option that changes the statements. They cannot be run until new ones are set.
    QCheckBox* add_option(const QString& text);
    void set_running(bool running);

    void reject() override;

signals:
    void runRequested();
    void stopRequested();
    void editRequested(const QString& sql);

private:
    QStringList statements_;
    bool running_ = false;
    QVBoxLayout* layout_ = nullptr;
    QLabel* warning_label_ = nullptr;
    QLabel* error_label_ = nullptr;
    QLabel* status_label_ = nullptr;
    SqlEditor* editor_ = nullptr;
    QCheckBox* option_ = nullptr;
    QPushButton* edit_button_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* close_button_ = nullptr;
};
