#pragma once

#include <QList>
#include <QWidget>

class QLabel;
class QProgressBar;
class QStandardItemModel;
class QStackedWidget;
class QTableView;
class QToolButton;
class QJsonObject;

class TableStructureWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TableStructureWidget(QWidget* parent = nullptr);

    /// Makes every column of the grids wide enough for its text.
    void fit_columns();
    QTableView* columns_grid() const;
    QStandardItemModel* structure_model() const;
    QStandardItemModel* foreign_key_model() const;
    QStandardItemModel* index_model() const;
    QStackedWidget* foreign_key_stack() const;
    QStackedWidget* index_stack() const;
    QLabel* status_label() const;
    QProgressBar* spinner() const;
    /// Hides the actions that change the table, for example for a view.
    void set_editable(bool editable);

signals:
    void reloadRequested();
    void viewDdlRequested();
    void addColumnRequested();
    /// Rows are passed on the way the bridge described them.
    void editColumnRequested(const QJsonObject& column);
    void dropColumnRequested(const QJsonObject& column);
    void addForeignKeyRequested();
    void dropForeignKeyRequested(const QJsonObject& foreignKey);
    void addIndexRequested();
    void dropIndexRequested(const QJsonObject& index);

private:
    using RowSignal = void (TableStructureWidget::*)(const QJsonObject&);
    /// A section title with buttons. Buttons for a row are enabled while a row is selected.
    QWidget* make_section_header(const QString& title);
    void add_section_button(QWidget* header, const QString& text, const QString& name, void (TableStructureWidget::*signal)());
    void add_row_button(QWidget* header, const QString& text, const QString& name, QTableView* grid, RowSignal signal);

    QList<QWidget*> edit_buttons_;
    bool editable_ = true;
    QTableView* columns_grid_ = nullptr;
    QStandardItemModel* structure_model_ = nullptr;
    QStandardItemModel* foreign_key_model_ = nullptr;
    QStandardItemModel* index_model_ = nullptr;
    QStackedWidget* foreign_key_stack_ = nullptr;
    QStackedWidget* index_stack_ = nullptr;
    QLabel* status_label_ = nullptr;
    QProgressBar* spinner_ = nullptr;
};
