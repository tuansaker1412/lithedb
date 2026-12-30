#include "notice_bar.h"

#include "../ui_helpers.h"

#include <QAccessible>
#include <QHBoxLayout>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

constexpr int MaxTextLength = 600;

} // namespace

NoticeBar::NoticeBar(QWidget* parent)
    : QWidget(parent)
{
    setObjectName("noticeBar");
    setAttribute(Qt::WA_StyledBackground);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(14, 8, 8, 8);
    layout->setSpacing(10);
    auto* picture = new QLabel(this);
    picture->setPixmap(lith_ui::icon("warning", QColor("#d9534a")).pixmap(18, 18));
    auto* text = new QVBoxLayout;
    text->setSpacing(2);
    title_label_ = new QLabel(this);
    title_label_->setObjectName("strongText");
    text_label_ = new QLabel(this);
    text_label_->setObjectName("noticeText");
    for (auto* label : {title_label_, text_label_}) {
        label->setTextFormat(Qt::PlainText);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(true);
        text->addWidget(label);
    }
    auto* close = lith_ui::make_icon_button("close", tr("Close message"), this);
    layout->addWidget(picture, 0, Qt::AlignTop);
    layout->addLayout(text, 1);
    layout->addWidget(close, 0, Qt::AlignTop);
    connect(close, &QToolButton::clicked, this, &QWidget::hide);
    hide();
}

void NoticeBar::show_message(const QString& title, const QString& text)
{
    title_label_->setText(title);
    text_label_->setText(text.size() > MaxTextLength ? text.left(MaxTextLength) + QChar(0x2026) : text);
    text_label_->setToolTip(text.size() > MaxTextLength ? text : QString());
    text_label_->setVisible(!text.isEmpty());
    setAccessibleName(title + ". " + text);
    show();
    QAccessibleEvent event(this, QAccessible::Alert);
    QAccessible::updateAccessibility(&event);
}
