#include "result_table_model.h"

#include "../table_model_utils.h"

#include <QJsonValue>

#include <algorithm>

ResultTableModel::ResultTableModel(QObject* parent)
    : QAbstractTableModel(parent)
{
    progressive_timer_ = new QTimer(this);
    progressive_timer_->setSingleShot(true);
    connect(progressive_timer_, &QTimer::timeout, this, &ResultTableModel::flushProgressiveBatch);
}

int ResultTableModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : rows_.size();
}

int ResultTableModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : headers_.size();
}

bool ResultTableModel::contains(int row, int column) const
{
    return row >= 0 && row < rows_.size() && column >= 0 && column < headers_.size();
}

QVariant ResultTableModel::data(const QModelIndex& index, int role) const
{
    if (!contains(index.row(), index.column())) {
        return {};
    }
    const Cell& cell = rows_.at(index.row()).cells.at(index.column());
    switch (role) {
    case Qt::DisplayRole:
        return cell.unset ? QStringLiteral("DEFAULT") : cell.isNull ? QStringLiteral("NULL") : cell.text;
    case Qt::EditRole:
        return cell.text;
    case Qt::ToolTipRole:
        if (!cell.dirty || rows_.at(index.row()).added) {
            return {};
        }
        return tr("Original: %1").arg(cell.originalIsNull ? QStringLiteral("NULL") : cell.originalText);
    case Qt::TextAlignmentRole:
        return QVariant::fromValue(
            Qt::Alignment(traits_.value(index.column()).number ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    case lith_table::RoleCellIsNull:
        return cell.isNull || cell.unset;
    case lith_table::RoleCellDirty:
        return cell.dirty;
    default:
        return {};
    }
}

bool ResultTableModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if (role != Qt::EditRole || !contains(index.row(), index.column())) {
        return false;
    }
    const auto text = value.toString();
    const Cell& cell = rows_.at(index.row()).cells.at(index.column());
    // Opening and closing the editor of a NULL cell must not turn it into an empty string.
    if (text == cell.text) {
        return false;
    }
    const bool isText = traits_.value(index.column()).text;
    const bool isNull = !isText
        && (text.trimmed().isEmpty() || text.trimmed().compare("NULL", Qt::CaseInsensitive) == 0);
    setCell(index.row(), index.column(), text, isNull);
    return true;
}

void ResultTableModel::setCell(int row, int column, const QString& text, bool isNull)
{
    if (!contains(row, column)) {
        return;
    }
    Cell& cell = rows_[row].cells[column];
    cell.text = isNull ? QString() : text;
    cell.isNull = isNull;
    cell.unset = false;
    cell.dirty = rows_.at(row).added || cell.text != cell.originalText || cell.isNull != cell.originalIsNull;
    emit dataChanged(index(row, column), index(row, column));
    emit changesChanged();
}

QVariant ResultTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role == lith_table::RoleColumnType && orientation == Qt::Horizontal) {
        return traits_.value(section).type;
    }
    if (role != Qt::DisplayRole) {
        return {};
    }
    if (orientation == Qt::Horizontal) {
        return headers_.value(section);
    }
    return section + 1;
}

Qt::ItemFlags ResultTableModel::flags(const QModelIndex& index) const
{
    if (!contains(index.row(), index.column())) {
        return Qt::NoItemFlags;
    }
    Qt::ItemFlags result = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    const Row& row = rows_.at(index.row());
    const auto traits = traits_.value(index.column());
    if (!row.deleted && (row.added ? traits.editable_when_added : traits.editable)) {
        result |= Qt::ItemIsEditable;
    }
    return result;
}

void ResultTableModel::clear()
{
    cancelProgressiveLoad();
    beginResetModel();
    headers_.clear();
    rows_.clear();
    endResetModel();
    emit changesChanged();
}

ResultTableModel::Cell ResultTableModel::cellFromJson(const QJsonValue& value)
{
    Cell cell;
    cell.isNull = value.isNull() || value.isUndefined();
    cell.text = cell.isNull ? QString() : lith_table::format_cell_display(value);
    cell.originalText = cell.text;
    cell.originalIsNull = cell.isNull;
    return cell;
}

void ResultTableModel::setFromQueryPayload(const QJsonArray& columns, const QJsonArray& rows, bool progressive)
{
    cancelProgressiveLoad();

    QStringList headers;
    headers.reserve(columns.size());
    for (const auto& column : columns) {
        headers.append(column.toString());
    }

    QVector<Row> parsed;
    parsed.reserve(rows.size());
    for (const auto& rowValue : rows) {
        const auto cellsJson = rowValue.toArray();
        Row row;
        row.cells.reserve(headers.size());
        for (int c = 0; c < headers.size(); ++c) {
            row.cells.append(cellFromJson(cellsJson.at(c)));
        }
        parsed.append(std::move(row));
    }

    beginResetModel();
    headers_ = headers;
    rows_.clear();
    endResetModel();
    emit changesChanged();

    if (parsed.isEmpty() || !progressive || parsed.size() <= kProgressiveFirstBatch) {
        appendParsedRows(parsed);
        emit progressiveLoadFinished();
        return;
    }

    progressive_remaining_ = parsed.mid(kProgressiveFirstBatch);
    progressive_pending_ = true;
    appendParsedRows(parsed.mid(0, kProgressiveFirstBatch));
    scheduleNextProgressiveBatch();
}

void ResultTableModel::appendParsedRows(const QVector<Row>& newRows)
{
    if (newRows.isEmpty()) {
        return;
    }
    beginInsertRows(QModelIndex(), rows_.size(), rows_.size() + newRows.size() - 1);
    rows_ += newRows;
    endInsertRows();
}

void ResultTableModel::cancelProgressiveLoad()
{
    progressive_timer_->stop();
    progressive_remaining_.clear();
    progressive_pending_ = false;
}

void ResultTableModel::scheduleNextProgressiveBatch()
{
    if (progressive_remaining_.isEmpty()) {
        progressive_pending_ = false;
        emit progressiveLoadFinished();
        return;
    }
    progressive_timer_->start(0);
}

void ResultTableModel::flushProgressiveBatch()
{
    const auto batch = progressive_remaining_.mid(0, kProgressiveBatchSize);
    progressive_remaining_.remove(0, batch.size());
    appendParsedRows(batch);
    scheduleNextProgressiveBatch();
}

QString ResultTableModel::cellText(int row, int column) const
{
    return contains(row, column) ? rows_.at(row).cells.at(column).text : QString();
}

bool ResultTableModel::cellIsNull(int row, int column) const
{
    return contains(row, column) && rows_.at(row).cells.at(column).isNull;
}

bool ResultTableModel::cellIsDirty(int row, int column) const
{
    return contains(row, column) && rows_.at(row).cells.at(column).dirty;
}

QString ResultTableModel::cellOriginalText(int row, int column) const
{
    return contains(row, column) ? rows_.at(row).cells.at(column).originalText : QString();
}

bool ResultTableModel::cellOriginalIsNull(int row, int column) const
{
    return contains(row, column) && rows_.at(row).cells.at(column).originalIsNull;
}

bool ResultTableModel::cellIsUnset(int row, int column) const
{
    return contains(row, column) && rows_.at(row).cells.at(column).unset;
}

void ResultTableModel::setColumnTraits(const QVector<ColumnTraits>& traits)
{
    traits_ = traits;
    if (!headers_.isEmpty()) {
        emit headerDataChanged(Qt::Horizontal, 0, static_cast<int>(headers_.size()) - 1);
    }
    if (!rows_.isEmpty() && !headers_.isEmpty()) {
        emit dataChanged(
            index(0, 0), index(rowCount() - 1, columnCount() - 1), {Qt::TextAlignmentRole});
    }
}

ResultTableModel::RowState ResultTableModel::rowState(int row) const
{
    if (row < 0 || row >= rows_.size()) {
        return RowState::Unchanged;
    }
    const Row& current = rows_.at(row);
    if (current.deleted) {
        return RowState::Deleted;
    }
    if (current.added) {
        return RowState::Added;
    }
    const bool edited = std::any_of(
        current.cells.begin(), current.cells.end(), [](const Cell& cell) { return cell.dirty; });
    return edited ? RowState::Edited : RowState::Unchanged;
}

int ResultTableModel::addRow(int copyFrom)
{
    // The rows that are still arriving would otherwise end up below the new one.
    while (progressive_pending_) {
        progressive_timer_->stop();
        flushProgressiveBatch();
    }
    Row row;
    row.added = true;
    for (int column = 0; column < headers_.size(); ++column) {
        Cell cell;
        const auto traits = traits_.value(column);
        // Keys and values computed by the database are not copied.
        const bool copy = copyFrom >= 0 && copyFrom < rows_.size() && traits.editable;
        if (copy) {
            const Cell& source = rows_.at(copyFrom).cells.at(column);
            cell.text = source.text;
            cell.isNull = source.isNull;
            cell.dirty = true;
        }
        cell.unset = !copy || rows_.at(copyFrom).cells.at(column).unset;
        row.cells.append(cell);
    }
    appendParsedRows({row});
    emit changesChanged();
    return rows_.size() - 1;
}

void ResultTableModel::deleteRows(QList<int> rows)
{
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (const int row : rows) {
        if (row < 0 || row >= rows_.size()) {
            continue;
        }
        if (rows_.at(row).added) {
            beginRemoveRows(QModelIndex(), row, row);
            rows_.remove(row);
            endRemoveRows();
        } else {
            restore(rows_[row]);
            rows_[row].deleted = true;
            emit dataChanged(index(row, 0), index(row, headers_.size() - 1));
        }
    }
    emit changesChanged();
}

void ResultTableModel::restore(Row& row)
{
    row.deleted = false;
    for (auto& cell : row.cells) {
        cell.text = cell.originalText;
        cell.isNull = cell.originalIsNull;
        cell.dirty = false;
    }
}

void ResultTableModel::revertRow(int row)
{
    if (row < 0 || row >= rows_.size()) {
        return;
    }
    if (rows_.at(row).added) {
        deleteRows({row});
        return;
    }
    restore(rows_[row]);
    emit dataChanged(index(row, 0), index(row, headers_.size() - 1));
    emit changesChanged();
}

int ResultTableModel::changedRowCount() const
{
    int count = 0;
    for (int row = 0; row < rows_.size(); ++row) {
        count += rowState(row) != RowState::Unchanged;
    }
    return count;
}

void ResultTableModel::discardChanges()
{
    for (int row = rows_.size() - 1; row >= 0; --row) {
        if (rowState(row) != RowState::Unchanged) {
            revertRow(row);
        }
    }
}
