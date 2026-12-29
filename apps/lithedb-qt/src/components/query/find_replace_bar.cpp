#include "find_replace_bar.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QVBoxLayout>

FindReplaceBar::FindReplaceBar(QPlainTextEdit* editor, QWidget* parent)
    : QWidget(parent)
    , editor_(editor)
{
    setObjectName("panelToolbar");
    setAttribute(Qt::WA_StyledBackground);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setSpacing(6);

    const auto make_button = [this](const QString& text, const QString& name) {
        auto* button = new QPushButton(text, this);
        button->setObjectName("toolButton");
        button->setAccessibleName(name);
        button->setAutoDefault(false);
        return button;
    };

    auto* findRow = new QHBoxLayout;
    find_edit_ = new QLineEdit(this);
    find_edit_->setPlaceholderText(tr("Find"));
    find_edit_->setAccessibleName(tr("Find text"));
    find_edit_->setClearButtonEnabled(true);
    match_case_ = new QCheckBox(tr("Match case"), this);
    message_ = new QLabel(this);
    message_->setObjectName("dimCaption");
    auto* previous = make_button(tr("Previous"), tr("Find previous match"));
    auto* next = make_button(tr("Next"), tr("Find next match"));
    auto* close = make_button(tr("Close"), tr("Close find bar"));
    findRow->addWidget(find_edit_, 1);
    findRow->addWidget(match_case_);
    findRow->addWidget(message_);
    findRow->addWidget(previous);
    findRow->addWidget(next);
    findRow->addWidget(close);
    layout->addLayout(findRow);

    replace_row_ = new QWidget(this);
    auto* replaceRow = new QHBoxLayout(replace_row_);
    replaceRow->setContentsMargins(0, 0, 0, 0);
    replace_edit_ = new QLineEdit(replace_row_);
    replace_edit_->setPlaceholderText(tr("Replace with"));
    replace_edit_->setAccessibleName(tr("Replacement text"));
    auto* replace = make_button(tr("Replace"), tr("Replace this match"));
    auto* replaceAll = make_button(tr("Replace All"), tr("Replace all matches"));
    replaceRow->addWidget(replace_edit_, 1);
    replaceRow->addWidget(replace);
    replaceRow->addWidget(replaceAll);
    layout->addWidget(replace_row_);

    connect(find_edit_, &QLineEdit::textEdited, this, [this]() { find(false, true); });
    connect(match_case_, &QCheckBox::toggled, this, [this]() { find(false, true); });
    connect(next, &QPushButton::clicked, this, &FindReplaceBar::find_next);
    connect(previous, &QPushButton::clicked, this, &FindReplaceBar::find_previous);
    connect(replace, &QPushButton::clicked, this, &FindReplaceBar::replace_current);
    connect(replaceAll, &QPushButton::clicked, this, &FindReplaceBar::replace_all);
    connect(close, &QPushButton::clicked, this, [this]() {
        hide();
        editor_->setFocus();
    });
    hide();
}

void FindReplaceBar::open(bool withReplace)
{
    const auto selected = editor_->textCursor().selectedText();
    if (!selected.isEmpty() && !selected.contains(QChar::ParagraphSeparator)) {
        find_edit_->setText(selected);
    }
    message_->clear();
    replace_row_->setVisible(withReplace);
    show();
    find_edit_->setFocus();
    find_edit_->selectAll();
}

void FindReplaceBar::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        hide();
        editor_->setFocus();
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && !(event->modifiers() & Qt::ControlModifier)) {
        if (replace_edit_->hasFocus()) {
            replace_current();
        } else if (event->modifiers() & Qt::ShiftModifier) {
            find_previous();
        } else {
            find_next();
        }
        return;
    }
    QWidget::keyPressEvent(event);
}

void FindReplaceBar::find_next() { find(false); }

void FindReplaceBar::find_previous() { find(true); }

bool FindReplaceBar::find(bool backward, bool fromSelectionStart)
{
    const auto text = find_edit_->text();
    message_->clear();
    if (text.isEmpty()) {
        return false;
    }
    QTextDocument::FindFlags flags;
    flags.setFlag(QTextDocument::FindBackward, backward);
    flags.setFlag(QTextDocument::FindCaseSensitively, match_case_->isChecked());

    auto start = editor_->textCursor();
    if (fromSelectionStart) {
        start.setPosition(start.selectionStart());
    }
    auto match = editor_->document()->find(text, start, flags);
    if (match.isNull()) {
        start.movePosition(backward ? QTextCursor::End : QTextCursor::Start);
        match = editor_->document()->find(text, start, flags);
    }
    if (match.isNull()) {
        message_->setText(tr("No matches"));
        return false;
    }
    editor_->setTextCursor(match);
    return true;
}

bool FindReplaceBar::selection_matches() const
{
    const auto selected = editor_->textCursor().selectedText();
    return !selected.isEmpty()
        && selected.compare(find_edit_->text(), match_case_->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive) == 0;
}

void FindReplaceBar::replace_current()
{
    if (selection_matches()) {
        editor_->textCursor().insertText(replace_edit_->text());
    }
    find(false);
}

void FindReplaceBar::replace_all()
{
    const auto text = find_edit_->text();
    if (text.isEmpty()) {
        return;
    }
    QTextDocument::FindFlags flags;
    flags.setFlag(QTextDocument::FindCaseSensitively, match_case_->isChecked());
    int count = 0;
    QTextCursor edit(editor_->document());
    edit.beginEditBlock();
    auto match = editor_->document()->find(text, 0, flags);
    while (!match.isNull()) {
        match.insertText(replace_edit_->text());
        ++count;
        match = editor_->document()->find(text, match, flags);
    }
    edit.endEditBlock();
    message_->setText(count == 0 ? tr("No matches") : tr("%1 replaced").arg(count));
}
