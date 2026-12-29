#pragma once

#include <QString>
#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class SqlSyntaxHighlighter;

class QueryEditorTabWidget : public QWidget
{
    Q_OBJECT

public:
    explicit QueryEditorTabWidget(QWidget* parent = nullptr);

    QComboBox* connection_combo() const;
    QComboBox* database_combo() const;
    QPlainTextEdit* editor() const;
    QPushButton* run_button() const;
    QPushButton* stop_button() const;
    /// Identifies the dedicated database session of this tab in the bridge.
    QString session_id() const;
    bool is_running() const;
    void set_running(bool running);
    QProgressBar* spinner() const;
    QLabel* status_label() const;

private:
    QComboBox* connection_combo_ = nullptr;
    QComboBox* database_combo_ = nullptr;
    QPlainTextEdit* editor_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* stop_button_ = nullptr;
    QString session_id_;
    bool running_ = false;
    QProgressBar* spinner_ = nullptr;
    QLabel* status_label_ = nullptr;
    SqlSyntaxHighlighter* highlighter_ = nullptr;
};
