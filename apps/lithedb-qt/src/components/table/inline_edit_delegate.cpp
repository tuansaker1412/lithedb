#include "inline_edit_delegate.h"

#include "../../models/result_table_model.h"
#include "../../table_model_utils.h"
#include "../../theme.h"

#include <QPainter>

namespace {

using RowState = ResultTableModel::RowState;

RowState state_of(const QModelIndex& index)
{
    const auto* model = qobject_cast<const ResultTableModel*>(index.model());
    return model ? model->rowState(index.row()) : RowState::Unchanged;
}

QColor background_for(RowState state, bool dirty)
{
    switch (state) {
    case RowState::Added:
        return lith_theme::token_color("ROW_ADDED");
    case RowState::Deleted:
        return lith_theme::token_color("ROW_DELETED");
    case RowState::Edited:
        return lith_theme::token_color(dirty ? "CELL_EDITED" : "ROW_EDITED");
    case RowState::Unchanged:
        break;
    }
    return {};
}

} // namespace

void InlineEditDelegate::initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const
{
    QStyledItemDelegate::initStyleOption(option, index);
    if (index.data(lith_table::RoleCellIsNull).toBool()) {
        option->font.setItalic(true);
        option->palette.setColor(QPalette::Text, lith_theme::token_color("TEXT_MUTED"));
    }
    if (state_of(index) == RowState::Deleted) {
        option->font.setStrikeOut(true);
    } else if (index.data(lith_table::RoleCellDirty).toBool()) {
        option->font.setBold(true);
    }
}

void InlineEditDelegate::paint(
    QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    const auto background = background_for(state_of(index), index.data(lith_table::RoleCellDirty).toBool());
    if (background.isValid()) {
        painter->fillRect(option.rect, background);
    }
    QStyledItemDelegate::paint(painter, option, index);
}
