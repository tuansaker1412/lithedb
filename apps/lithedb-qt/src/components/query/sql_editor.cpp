#include "sql_editor.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QStringListModel>
#include <QTextBlock>

using lith_models::SqlTable;

namespace {

constexpr int MinAutomaticPrefix = 2;
constexpr int MaxCompletions = 200;
constexpr int LineNumberPadding = 8;

class LineNumberArea : public QWidget
{
public:
    explicit LineNumberArea(SqlEditor* editor)
        : QWidget(editor)
        , editor_(editor)
    {
    }

    QSize sizeHint() const override { return {editor_->line_number_width(), 0}; }

protected:
    void paintEvent(QPaintEvent* event) override { editor_->paint_line_numbers(event); }

private:
    SqlEditor* editor_;
};

const QStringList& sql_keywords()
{
    static const QStringList keywords = QStringLiteral(
        "ADD ALL ALTER ANALYZE AND ANY AS ASC AVG BEGIN BETWEEN BIGINT BOOLEAN BY CASCADE CASE CAST CHECK "
        "COALESCE COLUMN COMMIT CONSTRAINT COUNT CREATE CROSS CURRENT_DATE CURRENT_TIMESTAMP DATABASE DATE "
        "DECIMAL DEFAULT DELETE DESC DISTINCT DROP ELSE END EXCEPT EXISTS EXPLAIN FALSE FOREIGN FROM FULL "
        "FUNCTION GRANT GROUP HAVING IN INDEX INNER INSERT INTEGER INTERSECT INTO IS JOIN KEY LEFT LIKE "
        "LIMIT MAX MIN NATURAL NOT NULL NULLIF NUMERIC OFFSET ON OR ORDER OUTER OVER PARTITION PRIMARY "
        "PROCEDURE REFERENCES RENAME RETURNING REVOKE RIGHT ROLLBACK ROW_NUMBER SAVEPOINT SELECT SET SUM "
        "TABLE TEMPORARY TEXT THEN TIMESTAMP TRIGGER TRUE TRUNCATE UNION UNIQUE UPDATE USING VALUES VARCHAR "
        "VIEW WHEN WHERE WITH").split(' ');
    return keywords;
}

QString unquoted(QString name)
{
    if (name.size() >= 2 && (name.startsWith('"') || name.startsWith('`'))) {
        name = name.mid(1, name.size() - 2);
    }
    return name;
}

} // namespace

SqlEditor::SqlEditor(QWidget* parent)
    : QPlainTextEdit(parent)
    , line_numbers_(new LineNumberArea(this))
    , completer_(new QCompleter(this))
    , completion_model_(new QStringListModel(this))
{
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setTabStopDistance(fontMetrics().horizontalAdvance(' ') * 4);
    setLineWrapMode(QPlainTextEdit::NoWrap);

    completer_->setWidget(this);
    completer_->setModel(completion_model_);
    completer_->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
    completer_->popup()->setObjectName("completionPopup");
    connect(completer_, qOverload<const QString&>(&QCompleter::activated), this, &SqlEditor::insert_completion);

    connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) { update_line_number_geometry(); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy) {
        if (dy != 0) {
            line_numbers_->scroll(0, dy);
        } else {
            line_numbers_->update(0, rect.y(), line_numbers_->width(), rect.height());
        }
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this]() {
        highlight_current_line();
        line_numbers_->update();
    });
    update_line_number_geometry();
    highlight_current_line();
}

QCompleter* SqlEditor::completer() const { return completer_; }

void SqlEditor::set_completion_schema(lith_models::SqlCompletionSchemaPtr schema)
{
    schema_ = std::move(schema);
}

void SqlEditor::replace_range(int start, int end, const QString& text)
{
    QTextCursor cursor(document());
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    cursor.insertText(text);
}

int SqlEditor::line_number_width() const
{
    const int digits = std::max<int>(2, QString::number(blockCount()).size());
    return 2 * LineNumberPadding + fontMetrics().horizontalAdvance('9') * digits;
}

void SqlEditor::update_line_number_geometry()
{
    setViewportMargins(line_number_width(), 0, 0, 0);
    const auto area = viewport()->geometry();
    line_numbers_->setGeometry(area.left() - line_number_width(), area.top(), line_number_width(), area.height());
}

void SqlEditor::paint_line_numbers(QPaintEvent* event)
{
    QPainter painter(line_numbers_);
    painter.setFont(font());
    auto block = firstVisibleBlock();
    qreal top = blockBoundingGeometry(block).translated(contentOffset()).top();
    while (block.isValid() && top <= event->rect().bottom()) {
        const qreal height = blockBoundingRect(block).height();
        if (block.isVisible() && top + height >= event->rect().top()) {
            const bool current = block.blockNumber() == textCursor().blockNumber();
            painter.setPen(palette().color(current ? QPalette::Text : QPalette::PlaceholderText));
            painter.drawText(
                QRectF(0, top, line_numbers_->width() - LineNumberPadding, fontMetrics().height()),
                Qt::AlignRight, QString::number(block.blockNumber() + 1));
        }
        top += height;
        block = block.next();
    }
}

void SqlEditor::highlight_current_line()
{
    QTextEdit::ExtraSelection line;
    line.format.setBackground(palette().color(QPalette::AlternateBase));
    line.format.setProperty(QTextFormat::FullWidthSelection, true);
    line.cursor = textCursor();
    line.cursor.clearSelection();
    setExtraSelections({line});
}

void SqlEditor::resizeEvent(QResizeEvent* event)
{
    QPlainTextEdit::resizeEvent(event);
    update_line_number_geometry();
}

void SqlEditor::changeEvent(QEvent* event)
{
    QPlainTextEdit::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        update_line_number_geometry();
    }
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
        highlight_current_line();
    }
}

bool SqlEditor::event(QEvent* event)
{
    // The window uses Ctrl+F for the sidebar filter; inside the editor it means find.
    if (event->type() == QEvent::ShortcutOverride && static_cast<QKeyEvent*>(event)->matches(QKeySequence::Find)) {
        event->accept();
        return true;
    }
    return QPlainTextEdit::event(event);
}

void SqlEditor::keyPressEvent(QKeyEvent* event)
{
    if (event->matches(QKeySequence::Find)) {
        emit findRequested();
        return;
    }
    if (event->key() == Qt::Key_Space && event->modifiers() == Qt::ControlModifier) {
        show_completions(true);
        return;
    }

    auto* popup = completer_->popup();
    const bool isReturn = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    if (popup->isVisible()) {
        if (isReturn && event->modifiers().testFlag(Qt::ControlModifier)) {
            popup->hide();
            event->accept();
            emit runRequested(event->modifiers().testFlag(Qt::ShiftModifier));
            return;
        }
        const bool accepts = isReturn || event->key() == Qt::Key_Tab;
        if ((accepts && event->modifiers() == Qt::NoModifier) || event->key() == Qt::Key_Escape) {
            event->ignore();
            return;
        }
    }
    if (isReturn && event->modifiers() == Qt::NoModifier) {
        const auto cursor = textCursor();
        const auto before = cursor.block().text().left(cursor.positionInBlock());
        const auto indent = QRegularExpression("^\\s*").match(before).captured();
        textCursor().insertText('\n' + indent);
        ensureCursorVisible();
        return;
    }

    const int revision = document()->revision();
    QPlainTextEdit::keyPressEvent(event);
    if (document()->revision() != revision) {
        const bool typed = !event->text().isEmpty() && event->text().at(0).isPrint();
        if (typed || popup->isVisible()) {
            show_completions(false);
        }
    } else if (event->key() != Qt::Key_Shift && event->key() != Qt::Key_Control && event->key() != Qt::Key_Alt) {
        popup->hide();
    }
}

void SqlEditor::inputMethodEvent(QInputMethodEvent* event)
{
    QPlainTextEdit::inputMethodEvent(event);
    if (!event->commitString().isEmpty()) {
        show_completions(false);
    }
}

QString SqlEditor::statement_around_cursor() const
{
    const auto text = toPlainText();
    const int position = textCursor().position();
    const int start = position > 0 ? static_cast<int>(text.lastIndexOf(';', position - 1)) + 1 : 0;
    const int end = static_cast<int>(text.indexOf(';', position));
    return text.mid(start, end < 0 ? -1 : end - start);
}

QHash<QString, const SqlTable*> SqlEditor::tables_in_statement() const
{
    QHash<QString, const SqlTable*> found;
    if (!schema_) {
        return found;
    }
    // The bridge lists tables that need no schema first, so those win for a bare name.
    QHash<QString, const SqlTable*> known;
    for (const auto& table : schema_->tables) {
        const auto name = table.name.toLower();
        known.insert(table.schema.toLower() + '\n' + name, &table);
        if (!known.contains(name)) {
            known.insert(name, &table);
        }
    }
    static const QRegularExpression reference(
        R"re((?:\b(?:from|join|update|into|table)\b|,)\s*(?:([\w$]+|"[^"]+"|`[^`]+`)\.)?([\w$]+|"[^"]+"|`[^`]+`)(?:\s+(?:as\s+)?([\w$]+))?)re",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const auto statement = statement_around_cursor();
    auto matches = reference.globalMatch(statement);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const auto schema = unquoted(match.captured(1)).toLower();
        const auto name = unquoted(match.captured(2)).toLower();
        const auto* table = known.value(schema + '\n' + name, known.value(name));
        if (!table) {
            continue;
        }
        found.insert(name, table);
        const auto alias = match.captured(3);
        if (!alias.isEmpty() && !sql_keywords().contains(alias.toUpper())) {
            found.insert(alias.toLower(), table);
        }
    }
    return found;
}

QString SqlEditor::quoted_if_needed(const QString& name) const
{
    const auto driver = schema_ ? schema_->driver : QString();
    const bool postgres = driver == "PostgreSQL";
    static const QRegularExpression lowerCase("^[a-z_][a-z0-9_]*$");
    static const QRegularExpression anyCase("^[A-Za-z_][A-Za-z0-9_]*$");
    const auto& plain = postgres ? lowerCase : anyCase;
    static const QSet<QString> reserved(sql_keywords().begin(), sql_keywords().end());
    if (plain.match(name).hasMatch() && !reserved.contains(name.toUpper())) {
        return name;
    }
    const QChar quote = driver == "MySQL" ? '`' : '"';
    auto escaped = name;
    escaped.replace(quote, QString(2, quote));
    return quote + escaped + quote;
}

void SqlEditor::show_completions(bool requested)
{
    auto* popup = completer_->popup();
    const auto cursor = textCursor();
    const auto before = cursor.block().text().left(cursor.positionInBlock());
    static const QRegularExpression context(
        R"re((?:([\w$]+|"[^"]+"|`[^`]+`)\.)?(["`]?)([\w$]*)$)re", QRegularExpression::UseUnicodePropertiesOption);
    const auto match = context.match(before);
    const auto qualifier = unquoted(match.captured(1)).toLower();
    const auto prefix = match.captured(3);
    const bool inText = before.count('\'') % 2 == 1 || before.contains("--");
    const bool enough = requested || !qualifier.isEmpty() || prefix.size() >= MinAutomaticPrefix;
    if (cursor.hasSelection() || inText || !enough || (!prefix.isEmpty() && prefix.at(0).isDigit())) {
        popup->hide();
        return;
    }
    prefix_length_ = static_cast<int>(prefix.size());
    prefix_is_quoted_ = !match.captured(2).isEmpty();

    qualified_names_.clear();
    QStringList completions;
    QSet<QString> seen;
    const auto add = [&](const QString& name) {
        if (completions.size() < MaxCompletions && name.startsWith(prefix, Qt::CaseInsensitive)
            && !seen.contains(name)) {
            seen.insert(name);
            completions.append(name);
        }
    };
    const auto tables = tables_in_statement();
    if (!qualifier.isEmpty()) {
        if (const auto* table = tables.value(qualifier)) {
            for (const auto& column : table->columns) {
                add(column);
            }
        }
        for (const auto& table : schema_ ? schema_->tables : QList<SqlTable>()) {
            if (!table.schema.isEmpty() && table.schema.toLower() == qualifier) {
                add(table.name);
            }
        }
    } else {
        for (const auto* table : tables) {
            for (const auto& column : table->columns) {
                add(column);
            }
        }
        if (schema_) {
            for (const auto& table : schema_->tables) {
                if (table.visible) {
                    add(table.name);
                }
            }
            for (const auto& table : schema_->tables) {
                const auto name = table.schema + '.' + table.name;
                const bool matches = name.startsWith(prefix, Qt::CaseInsensitive)
                    || table.name.startsWith(prefix, Qt::CaseInsensitive);
                if (!table.visible && !prefix_is_quoted_ && matches && completions.size() < MaxCompletions) {
                    completions.append(name);
                    qualified_names_.insert(name, quoted_if_needed(table.schema) + '.' + quoted_if_needed(table.name));
                }
            }
        }
        if (!prefix_is_quoted_) {
            const bool lowerCase = !prefix.isEmpty() && prefix == prefix.toLower();
            for (const auto& keyword : sql_keywords()) {
                add(lowerCase ? keyword.toLower() : keyword);
            }
        }
    }
    const bool alreadyTyped = !requested && completions.contains(prefix, Qt::CaseInsensitive);
    if (completions.isEmpty() || alreadyTyped) {
        popup->hide();
        return;
    }

    completion_model_->setStringList(completions);
    auto rect = cursorRect();
    rect.translate(viewport()->x(), 0);
    rect.setWidth(popup->sizeHintForColumn(0) + popup->verticalScrollBar()->sizeHint().width() + 24);
    completer_->complete(rect);
    popup->setCurrentIndex(completer_->completionModel()->index(0, 0));
}

void SqlEditor::insert_completion(const QString& completion)
{
    const bool keyword = sql_keywords().contains(completion) || sql_keywords().contains(completion.toUpper());
    bool isName = false;
    if (schema_ && keyword) {
        for (const auto& table : schema_->tables) {
            isName = isName || table.name == completion || table.columns.contains(completion);
        }
    }
    auto cursor = textCursor();
    cursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor, prefix_length_);
    if (const auto qualified = qualified_names_.constFind(completion); qualified != qualified_names_.constEnd()) {
        cursor.insertText(*qualified);
        setTextCursor(cursor);
        return;
    }
    cursor.insertText(prefix_is_quoted_ || (keyword && !isName) ? completion : quoted_if_needed(completion));
    setTextCursor(cursor);
}
