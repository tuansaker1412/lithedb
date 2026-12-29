#pragma once

#include <QString>
#include <QWidget>

class FindReplaceBar;
class QCheckBox;
class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;
class SqlEditor;
class SqlSyntaxHighlighter;

class QueryEditorTabWidget : public QWidget
{
    Q_OBJECT

public:
    explicit QueryEditorTabWidget(QWidget* parent = nullptr);

    QComboBox* connection_combo() const;
    QComboBox* database_combo() const;
    SqlEditor* editor() const;
    FindReplaceBar* find_bar() const;
    QPushButton* run_button() const;
    QPushButton* run_script_button() const;
    QPushButton* stop_button() const;
    QPushButton* commit_button() const;
    QPushButton* rollback_button() const;
    QCheckBox* autocommit_check() const;
    QProgressBar* spinner() const;
    QLabel* status_label() const;

    /// Identifies the dedicated database session of this tab in the bridge.
    QString session_id() const;
    bool is_running() const;
    void set_running(bool running);
    bool stop_requested() const;
    void request_stop();

    /// Transaction state reported by the bridge: "none", "open" or "failed".
    void set_transaction(const QString& state);
    bool has_open_transaction() const;
    /// The connection cannot change while a query runs or a transaction is open.
    bool can_switch_database() const;

    /// The user's choice, kept while the connection is unavailable.
    QString preferred_connection() const;
    QString preferred_database() const;
    void set_preferred_target(const QString& connectionId, const QString& database);

    QString file_path() const;
    void set_file_path(const QString& path);
    bool uses_crlf() const;
    void set_uses_crlf(bool crlf);

private:
    void update_controls();

    QComboBox* connection_combo_ = nullptr;
    QComboBox* database_combo_ = nullptr;
    SqlEditor* editor_ = nullptr;
    FindReplaceBar* find_bar_ = nullptr;
    QPushButton* run_button_ = nullptr;
    QPushButton* run_script_button_ = nullptr;
    QPushButton* stop_button_ = nullptr;
    QPushButton* commit_button_ = nullptr;
    QPushButton* rollback_button_ = nullptr;
    QCheckBox* autocommit_check_ = nullptr;
    QLabel* transaction_label_ = nullptr;
    QProgressBar* spinner_ = nullptr;
    QLabel* status_label_ = nullptr;
    SqlSyntaxHighlighter* highlighter_ = nullptr;
    QString session_id_;
    QString transaction_ = QStringLiteral("none");
    QString preferred_connection_;
    QString preferred_database_;
    QString file_path_;
    bool uses_crlf_ = false;
    bool running_ = false;
    bool stop_requested_ = false;
};
