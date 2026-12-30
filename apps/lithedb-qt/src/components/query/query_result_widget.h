#pragma once

#include <QWidget>

class QLabel;
class QStackedWidget;
class QTableView;
class ResultTableModel;

/// The rows or the message of one statement.
class QueryResultWidget : public QWidget
{
    Q_OBJECT

public:
    explicit QueryResultWidget(QWidget* parent = nullptr);

    QTableView* grid() const;
    ResultTableModel* model() const;
    bool has_rows() const;

    void show_loading();
    void show_rows(int rowCount, bool truncated);
    void show_message(const QString& title, const QString& description);

signals:
    void copyCellRequested();
    void copyRowJsonRequested();
    void copyRowCsvRequested();
    void exportCsvRequested();
    void openCellRequested(const QModelIndex& index);
    void contentChanged();

private:
    void show_context_menu(const QPoint& pos);

    QStackedWidget* stack_ = nullptr;
    QTableView* grid_ = nullptr;
    ResultTableModel* model_ = nullptr;
    QLabel* notice_label_ = nullptr;
    QWidget* message_page_ = nullptr;
};
