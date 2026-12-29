#pragma once

#include <QWidget>

class QLabel;
class QTableWidget;

/// Outcome of every statement of a script.
class ScriptLogWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ScriptLogWidget(QWidget* parent = nullptr);

    void start(int statementCount);
    void add_entry(const QString& sql, const QString& outcome, bool failed, QWidget* resultPage);
    void finish(const QString& summary);

signals:
    void resultRequested(QWidget* resultPage);

private:
    QLabel* summary_label_ = nullptr;
    QTableWidget* table_ = nullptr;
    int statement_count_ = 0;
};
