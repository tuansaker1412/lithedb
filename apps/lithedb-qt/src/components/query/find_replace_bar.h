#pragma once

#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;

/// Find and replace inside one text editor.
class FindReplaceBar : public QWidget
{
    Q_OBJECT

public:
    explicit FindReplaceBar(QPlainTextEdit* editor, QWidget* parent = nullptr);

    void open(bool withReplace);
    void find_next();
    void find_previous();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    bool find(bool backward, bool fromSelectionStart = false);
    void replace_current();
    void replace_all();
    bool selection_matches() const;

    QPlainTextEdit* editor_ = nullptr;
    QLineEdit* find_edit_ = nullptr;
    QLineEdit* replace_edit_ = nullptr;
    QCheckBox* match_case_ = nullptr;
    QLabel* message_ = nullptr;
    QWidget* replace_row_ = nullptr;
};
