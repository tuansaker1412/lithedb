#include "typed_header_view.h"

#include "../../table_model_utils.h"
#include "../../theme.h"

#include <QPainter>

namespace {

constexpr int Margin = 9;
constexpr int Gap = 6;
constexpr int ArrowWidth = 20;
constexpr int MinTypeWidth = 24;

} // namespace

TypedHeaderView::TypedHeaderView(QWidget* parent)
    : QHeaderView(Qt::Horizontal, parent)
{
    setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
}

void TypedHeaderView::paintSection(QPainter* painter, const QRect& rect, int section) const
{
    painter->save();
    QHeaderView::paintSection(painter, rect, section);
    painter->restore();
    const auto type = model()->headerData(section, Qt::Horizontal, lith_table::RoleColumnType).toString();
    if (type.isEmpty()) {
        return;
    }
    auto light = font();
    light.setWeight(QFont::Normal);
    const QFontMetrics metrics(light);
    const int nameWidth = fontMetrics().horizontalAdvance(model()->headerData(section, Qt::Horizontal).toString());
    const bool sorted = isSortIndicatorShown() && sortIndicatorSection() == section;
    auto area = rect.adjusted(Margin + nameWidth + Gap, 0, -Margin - (sorted ? ArrowWidth : 0), -1);
    if (area.width() < MinTypeWidth) {
        return;
    }
    painter->save();
    painter->setFont(light);
    painter->setPen(lith_theme::token_color("TEXT_MUTED"));
    painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter, metrics.elidedText(type, Qt::ElideRight, area.width()));
    painter->restore();
}

QSize TypedHeaderView::sectionSizeFromContents(int section) const
{
    auto size = QHeaderView::sectionSizeFromContents(section);
    // The stylesheet takes this space without asking for it, which would cut off the name.
    size.rwidth() += Margin;
    const auto type = model()->headerData(section, Qt::Horizontal, lith_table::RoleColumnType).toString();
    if (!type.isEmpty()) {
        size.rwidth() += Gap + fontMetrics().horizontalAdvance(type);
    }
    return size;
}
