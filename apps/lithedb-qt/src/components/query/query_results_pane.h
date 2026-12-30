#pragma once

#include <QList>
#include <QWidget>

class QLabel;
class QMenu;
class QProgressBar;
class QStackedWidget;
class QTabBar;
class QToolButton;
class QueryResultWidget;

/// The results of the last run of one SQL tab, below its editor.
class QueryResultsPane : public QWidget
{
    Q_OBJECT

public:
    explicit QueryResultsPane(QWidget* parent = nullptr);

    /// Removes the results of the previous run.
    void clear();
    void add_page(QWidget* page, const QString& title);
    void set_current(QWidget* page);
    /// The result on screen, or null when it is the log of a script or nothing.
    QueryResultWidget* current_result() const;

    QLabel* status_label() const;
    QProgressBar* spinner() const;

private:
    void remove_page(int index);
    void update_actions();

    QTabBar* tabs_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    QWidget* placeholder_ = nullptr;
    QLabel* status_label_ = nullptr;
    QProgressBar* spinner_ = nullptr;
    QToolButton* copy_button_ = nullptr;
    QToolButton* export_button_ = nullptr;
};
