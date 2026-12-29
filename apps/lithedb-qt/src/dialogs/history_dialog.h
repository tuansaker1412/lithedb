#pragma once

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <functional>

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTimer;

class HistoryDialog : public QDialog
{
    Q_OBJECT

public:
    explicit HistoryDialog(QWidget* parent = nullptr);

    /// `connection_name` turns a connection id into the name shown to the user.
    void set_entries(const QJsonArray& entries, const std::function<QString(const QString&)>& connection_name);

signals:
    void searchRequested(const QString& text);
    void clearRequested();
    void openRequested(const QJsonObject& entry);

private:
    void open_current();

    QLineEdit* search_edit_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* empty_label_ = nullptr;
    QPushButton* open_button_ = nullptr;
    QTimer* search_timer_ = nullptr;
};
