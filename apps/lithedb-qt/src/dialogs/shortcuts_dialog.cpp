#include "shortcuts_dialog.h"

#include "../ui_helpers.h"

#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

ShortcutsDialog::ShortcutsDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Keyboard Shortcuts"));
    setModal(true);
    resize(440, 0);
    setMinimumWidth(440);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);

    auto* titleLabel = new QLabel(tr("Keyboard Shortcuts"), this);
    titleLabel->setObjectName("windowTitle");
    titleLabel->setAccessibleName(tr("Keyboard Shortcuts"));
    layout->addWidget(titleLabel);

    QVBoxLayout* cardLayout = nullptr;
    auto* card = lith_ui::create_dialog_card(this, cardLayout);
    cardLayout->setSpacing(2);

    const struct { const char* key; const char* label; } shortcuts[] = {
        {"Ctrl+T", QT_TR_NOOP("New query tab")},
        {"Ctrl+W", QT_TR_NOOP("Close tab")},
        {"Ctrl+Enter", QT_TR_NOOP("Run selection or statement at cursor")},
        {"Ctrl+Shift+Enter", QT_TR_NOOP("Run all statements in the tab")},
        {"Ctrl+.", QT_TR_NOOP("Stop running query")},
        {"Ctrl+Space", QT_TR_NOOP("Show SQL completions")},
        {"Ctrl+F / Ctrl+H", QT_TR_NOOP("Find / replace in the SQL editor")},
        {"Ctrl+Shift+F", QT_TR_NOOP("Format SQL")},
        {"Ctrl+Shift+H", QT_TR_NOOP("Query history")},
        {"Ctrl+O / Ctrl+S", QT_TR_NOOP("Open / save SQL file")},
        {"Ctrl+R", QT_TR_NOOP("Refresh schema")},
        {"Ctrl+Shift+C", QT_TR_NOOP("New connection")},
        {"Ctrl+F", QT_TR_NOOP("Find a table (outside the SQL editor)")},
        {"F5", QT_TR_NOOP("Reload table data")},
        {"F1", QT_TR_NOOP("Show this list")},
    };

    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(24);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);
    for (const auto& entry : shortcuts) {
        auto* key = new QLabel(QString::fromLatin1(entry.key), card);
        key->setObjectName("shortcutKey");
        key->setAccessibleName(QString::fromLatin1(entry.key));
        auto* desc = new QLabel(tr(entry.label), card);
        desc->setAccessibleName(tr(entry.label));
        const int row = grid->rowCount();
        grid->addWidget(key, row, 0, Qt::AlignLeft);
        grid->addWidget(desc, row, 1);
    }
    cardLayout->addLayout(grid);
    layout->addWidget(card);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    buttons->button(QDialogButtonBox::Close)->setAccessibleName(tr("Close shortcuts dialog"));
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}
