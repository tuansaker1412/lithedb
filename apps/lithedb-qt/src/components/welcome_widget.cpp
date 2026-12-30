#include "welcome_widget.h"

#include "../theme.h"
#include "../ui_helpers.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace {

constexpr int ContentWidth = 680;

QLabel* make_label(const QString& text, const QString& role, QWidget* parent)
{
    auto* label = new QLabel(text, parent);
    label->setObjectName(role);
    label->setTextFormat(Qt::PlainText);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    return label;
}

} // namespace

WelcomeWidget::WelcomeWidget(QWidget* parent)
    : QWidget(parent)
{
    auto* start = new QWidget;
    auto* layout = new QVBoxLayout(start);
    layout->setContentsMargins(0, 24, 0, 24);
    layout->setSpacing(12);
    layout->addStretch(1);
    auto* top = new QHBoxLayout;
    top->setSpacing(16);
    auto* logo = new QLabel(start);
    logo->setPixmap(lith_theme::app_logo_pixmap(QSize(56, 56)));
    auto* titles = new QVBoxLayout;
    titles->setSpacing(2);
    titles->addWidget(make_label(tr("Connect to a database"), "welcomeTitle", start));
    titles->addWidget(make_label(tr("Pick the kind of database you want to open."), "welcomeText", start));
    top->addWidget(logo);
    top->addLayout(titles, 1);
    layout->addLayout(top);
    layout->addSpacing(10);

    auto* engines = new QHBoxLayout;
    engines->setSpacing(12);
    const std::pair<QString, QString> choices[] = {
        {"PostgreSQL", tr("Server or SSH tunnel")},
        {"MySQL", tr("Server or SSH tunnel")},
        {"SQLite", tr("Open a file")},
    };
    for (const auto& [driver, hint] : choices) {
        auto* button = new QPushButton(start);
        button->setObjectName("engineButton");
        button->setAccessibleName(tr("New %1 connection").arg(driver));
        auto* text = new QVBoxLayout(button);
        text->setContentsMargins(16, 12, 16, 12);
        text->setSpacing(2);
        text->addWidget(make_label(driver, "sectionTitle", button));
        text->addWidget(make_label(hint, "dimCaption", button));
        engines->addWidget(button, 1);
        connect(button, &QPushButton::clicked, this, [this, driver = driver]() { emit newConnectionRequested(driver); });
    }
    layout->addLayout(engines);
    layout->addSpacing(14);

    list_title_ = make_label(tr("Your connections"), "sectionTitle", start);
    layout->addWidget(list_title_);
    list_ = new QWidget(start);
    list_layout_ = new QVBoxLayout(list_);
    list_layout_->setContentsMargins(0, 0, 0, 0);
    list_layout_->setSpacing(2);
    layout->addWidget(list_);
    layout->addStretch(1);
    start->setMaximumWidth(ContentWidth);

    auto* centered = new QWidget;
    auto* centeredLayout = new QHBoxLayout(centered);
    centeredLayout->setContentsMargins(24, 0, 24, 0);
    centeredLayout->addStretch(1);
    centeredLayout->addWidget(start, 100);
    centeredLayout->addStretch(1);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(centered);
    scroll->viewport()->setAutoFillBackground(false);
    centered->setAutoFillBackground(false);

    auto* next = lith_ui::make_empty_state(
        tr("You are connected"), tr("Double-click a table on the left to see its rows, or write a query."), "table");
    auto* nextLayout = static_cast<QVBoxLayout*>(next->layout());
    auto* query = lith_ui::make_primary_button(tr("New Query"), "plus", next);
    query->setToolTip(tr("New Query Tab (Ctrl+T)"));
    nextLayout->insertWidget(nextLayout->count() - 1, query, 0, Qt::AlignHCenter);
    connect(query, &QPushButton::clicked, this, &WelcomeWidget::newQueryRequested);

    pages_ = new QStackedWidget(this);
    pages_->addWidget(scroll);
    pages_->addWidget(next);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(pages_);
    set_connections({});
}

void WelcomeWidget::set_connections(const QList<Connection>& connections)
{
    while (auto* item = list_layout_->takeAt(0)) {
        item->widget()->hide();
        item->widget()->deleteLater();
        delete item;
    }
    for (const auto& connection : connections) {
        auto* button = new QPushButton(list_);
        button->setObjectName("recentButton");
        button->setAccessibleName(tr("Open %1").arg(connection.name));
        auto* row = new QHBoxLayout(button);
        row->setContentsMargins(12, 0, 12, 0);
        row->setSpacing(10);
        auto* picture = make_label(QString(), "dimCaption", button);
        picture->setPixmap(connection.icon.pixmap(14, 14));
        auto* detail = make_label(connection.detail, "dimCaption", button);
        detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        row->addWidget(picture);
        row->addWidget(make_label(connection.name, "strongText", button));
        row->addWidget(detail, 1);
        if (connection.read_only) {
            auto* chip = lith_ui::make_read_only_chip(button);
            chip->setAttribute(Qt::WA_TransparentForMouseEvents);
            row->addWidget(chip);
        }
        list_layout_->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, id = connection.id]() { emit connectionRequested(id); });
    }
    list_title_->setVisible(!connections.isEmpty());
    list_->setVisible(!connections.isEmpty());
}

void WelcomeWidget::set_connected(bool connected)
{
    pages_->setCurrentIndex(connected ? 1 : 0);
}
