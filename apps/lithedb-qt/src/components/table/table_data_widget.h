#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QWidget>

class QLabel;
class QLineEdit;
class QMenu;
class QProgressBar;
class QPushButton;
class QStandardItemModel;
class QStackedWidget;
class QTableView;
class QToolButton;
class QComboBox;
class ResultTableModel;

class TableDataWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TableDataWidget(QWidget* parent = nullptr);

    QToolButton* prev_button() const;
    QToolButton* next_button() const;
    QTableView* grid() const;
    ResultTableModel* model() const;
    QLabel* status_label() const;
    QProgressBar* spinner() const;
    QStackedWidget* stack() const;
    QComboBox* page_size_combo() const;

    /// Which rows are shown and in what order, in the format of the `fetch-table` command.
    QJsonObject query() const;
    void set_query(const QJsonObject& query);
    /// The query of the rows on screen.
    QJsonObject loaded_query() const;
    bool is_filtered() const;
    /// Remembers the query of the rows on screen.
    void query_loaded(const QJsonObject& query);
    /// Goes back to the query of the rows on screen, when the new one could not be used.
    void restore_query();
    /// Sorting and filtering by a column that is gone would fail.
    void forget_column(const QString& column);

    /// Tells the grid which columns can be edited and how.
    void set_structure(const QStandardItemModel* structure, const QJsonArray& foreignKeys);
    /// Hides everything that changes rows.
    void set_read_only(bool readOnly);
    bool has_changes() const;
    QList<int> selected_rows() const;
    void set_saving(bool saving);
    void set_counting(bool counting);
    void show_loading(bool loading);
    /// Shows which rows are on screen. The page is ready from then on.
    void show_range(quint64 first, int count);
    /// The rows on screen stayed, because others could not be loaded.
    void restore_range();
    bool is_ready() const;
    /// Shows the number of matching rows; a negative number hides it.
    void show_count(qint64 count);
    /// Close open cell editor before model reset/delete.
    void prepare_for_model_reset();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

signals:
    void reloadRequested();
    void previousPageRequested();
    void nextPageRequested();
    void queryChanged();
    void pageSizeChanged(int new_size);
    void countRequested();
    void stopCountRequested();
    void editInFormRequested();
    void copyCellRequested();
    void copyRowJsonRequested();
    void copyRowCsvRequested();
    void exportRequested();
    void importRequested();
    void openCellRequested(const QModelIndex& index);
    void saveRequested();
    void stopSaveRequested();
    /// The row a foreign key points to: {schema, table, filters}.
    void followRequested(const QJsonObject& target);

private:
    QWidget* build_tool_row();
    QWidget* build_filter_chips();
    QWidget* build_changes_row();
    QWidget* build_footer_row();
    void show_context_menu(const QPoint& pos);
    void add_filter(const QString& column, const QString& name, const QString& value);
    void add_filter_from_dialog(const QString& column);
    void add_follow_actions(QMenu* menu, const QModelIndex& index);
    void show_filters();
    void show_sort();
    void add_row(int copyFrom);
    void delete_selected_rows();
    void set_selected_cells(const QString& text, bool isNull);
    void update_change_buttons();
    QStringList column_names() const;

    QToolButton* prev_button_ = nullptr;
    QToolButton* next_button_ = nullptr;
    QTableView* grid_ = nullptr;
    ResultTableModel* model_ = nullptr;
    QLabel* status_label_ = nullptr;
    QProgressBar* spinner_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QComboBox* page_size_combo_ = nullptr;
    QLineEdit* condition_edit_ = nullptr;
    QWidget* filter_chips_ = nullptr;
    QPushButton* count_button_ = nullptr;
    QLabel* count_label_ = nullptr;
    QPushButton* save_button_ = nullptr;
    QPushButton* discard_button_ = nullptr;
    QWidget* changes_row_ = nullptr;
    QLabel* changes_label_ = nullptr;
    QLabel* changes_detail_ = nullptr;
    QList<QWidget*> edit_actions_;

    QJsonArray filters_;
    QString sort_column_;
    bool sort_descending_ = false;
    QJsonObject loaded_query_;
    QJsonArray foreign_keys_;
    bool ready_ = false;
    QString range_text_;
    bool counting_ = false;
    bool saving_ = false;
    bool read_only_ = false;
};
