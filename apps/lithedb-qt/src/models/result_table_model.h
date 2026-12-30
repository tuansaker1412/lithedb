#pragma once

#include <QAbstractTableModel>
#include <QJsonArray>
#include <QStringList>
#include <QTimer>
#include <QVector>

/// Compact result grid model (no per-cell QStandardItem).
/// Edits, new rows and deleted rows are kept here until they are saved or discarded.
class ResultTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum class RowState { Unchanged, Edited, Added, Deleted };

    /// What the grid may do with a column.
    struct ColumnTraits {
        bool editable = false;
        /// A new row has no key yet, so more columns can be filled in.
        bool editable_when_added = false;
        /// Text columns can hold an empty string and the word NULL.
        bool text = true;
        /// Numbers are aligned to the right.
        bool number = false;
        QString type;
    };

    explicit ResultTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role = Qt::EditRole) override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    void clear();

    /// Replace contents from bridge query/table payload.
    /// When progressive is true, first batch paints immediately; remainder fills in timer batches.
    void setFromQueryPayload(const QJsonArray& columns, const QJsonArray& rows, bool progressive = true);

    /// The value as text; empty for NULL.
    QString cellText(int row, int column) const;
    bool cellIsNull(int row, int column) const;
    bool cellIsDirty(int row, int column) const;
    QString cellOriginalText(int row, int column) const;
    bool cellOriginalIsNull(int row, int column) const;
    /// True for a value of a new row that is left to the database.
    bool cellIsUnset(int row, int column) const;

    void setColumnTraits(const QVector<ColumnTraits>& traits);
    void setCell(int row, int column, const QString& text, bool isNull);
    RowState rowState(int row) const;
    /// Adds a row, optionally with the values of another one, and returns its position.
    int addRow(int copyFrom = -1);
    /// Marks rows for deletion. Rows that were never saved disappear at once.
    void deleteRows(QList<int> rows);
    /// Undoes everything that happened to one row.
    void revertRow(int row);
    int changedRowCount() const;
    void discardChanges();

    bool isProgressivelyLoading() const { return progressive_pending_; }

signals:
    void progressiveLoadFinished();
    void changesChanged();

private:
    struct Cell {
        QString text;
        bool isNull = false;
        bool dirty = false;
        bool unset = false;
        QString originalText;
        bool originalIsNull = false;
    };
    struct Row {
        QVector<Cell> cells;
        bool added = false;
        bool deleted = false;
    };

    bool contains(int row, int column) const;
    void cancelProgressiveLoad();
    void appendParsedRows(const QVector<Row>& rows);
    void scheduleNextProgressiveBatch();
    void flushProgressiveBatch();
    void restore(Row& row);
    static Cell cellFromJson(const QJsonValue& value);

    QStringList headers_;
    QVector<Row> rows_;
    QVector<ColumnTraits> traits_;

    QVector<Row> progressive_remaining_;
    bool progressive_pending_ = false;
    QTimer* progressive_timer_ = nullptr;

    static constexpr int kProgressiveFirstBatch = 25;
    static constexpr int kProgressiveBatchSize = 50;
};
