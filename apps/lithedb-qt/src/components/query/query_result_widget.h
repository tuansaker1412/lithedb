#pragma once

#include <QWidget>

class QLabel;
class QProgressBar;
class QStackedWidget;
class QTableView;
class QToolButton;
class ResultTableModel;

class QueryResultWidget : public QWidget
{
    Q_OBJECT

public:
    explicit QueryResultWidget(QWidget* parent = nullptr);

    QStackedWidget* stack() const;
    QTableView* grid() const;
    ResultTableModel* model() const;
    QLabel* status_label() const;
    QProgressBar* spinner() const;

    void show_loading();
    void show_rows(int rowCount, const QString& summary, bool truncated);
    void show_message(const QString& title, const QString& description, const QString& summary);

signals:
    void copyCellRequested();
    void copyRowJsonRequested();
    void copyRowCsvRequested();
    void exportCsvRequested();
    void openCellRequested(const QModelIndex& index);

private:
    QStackedWidget* stack_ = nullptr;
    QTableView* grid_ = nullptr;
    ResultTableModel* model_ = nullptr;
    QLabel* status_label_ = nullptr;
    QProgressBar* spinner_ = nullptr;
    QLabel* notice_label_ = nullptr;
    QWidget* message_page_ = nullptr;
};
