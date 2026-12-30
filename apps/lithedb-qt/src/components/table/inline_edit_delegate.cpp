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
    const bool dark = lith_theme::is_dark_mode();
    switch (state) {
    case RowState::Added:
        return dark ? QColor("#22382a") : QColor("#e0f2e4");
    case RowState::Deleted:
        return dark ? QColor("#4a2424") : QColor("#fbe0de");
    case RowState::Edited:
        if (dirty) {
            return dark ? QColor("#5a3d2a") : QColor("#f0d9b8");
        }
        return dark ? QColor("#3a2a1c") : QColor("#fbeee0");
    case RowState::Unchanged:
        break;
    }
    return {};
}

QColor muted_text_color()
{
    return lith_theme::is_dark_mode() ? QColor("#a89888") : QColor("#7a6b5c");
}

} // namespace

void InlineEditDelegate::initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const
{
    QStyledItemDelegate::initStyleOption(option, index);
    if (index.data(lith_table::RoleCellIsNull).toBool()) {
        option->font.setItalic(true);
        option->palette.setColor(QPalette::Text, muted_text_color());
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
