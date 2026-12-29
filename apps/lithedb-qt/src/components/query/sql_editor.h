#pragma once

#include "../../models/sql_completion.h"

#include <QHash>
#include <QPlainTextEdit>

class QCompleter;
class QStringListModel;

/// SQL text editor with line numbers and completion.
class SqlEditor : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit SqlEditor(QWidget* parent = nullptr);

    void set_completion_schema(lith_models::SqlCompletionSchemaPtr schema);
    /// Replaces a range as one undo step.
    void replace_range(int start, int end, const QString& text);
    void show_completions(bool requested);
    QCompleter* completer() const;

    int line_number_width() const;
    void paint_line_numbers(QPaintEvent* event);

signals:
    void findRequested();
    /// The completion popup hides window shortcuts, so the editor reports Ctrl+Enter itself.
    void runRequested(bool script);

protected:
    bool event(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void inputMethodEvent(QInputMethodEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void insert_completion(const QString& completion);
    void update_line_number_geometry();
    void highlight_current_line();
    QString statement_around_cursor() const;
    QHash<QString, const lith_models::SqlTable*> tables_in_statement() const;
    QString quoted_if_needed(const QString& name) const;

    QWidget* line_numbers_ = nullptr;
    QCompleter* completer_ = nullptr;
    QStringListModel* completion_model_ = nullptr;
    lith_models::SqlCompletionSchemaPtr schema_;
    /// SQL for the offered tables that must be written with their schema.
    QHash<QString, QString> qualified_names_;
    int prefix_length_ = 0;
    bool prefix_is_quoted_ = false;
};
