#pragma once

#include <QWidget>

class QLabel;

/// Reports a problem above the tabs without interrupting the user. It stays until it is closed
/// or another message replaces it.
class NoticeBar : public QWidget
{
    Q_OBJECT

public:
    explicit NoticeBar(QWidget* parent = nullptr);

    void show_message(const QString& title, const QString& text);

private:
    QLabel* title_label_ = nullptr;
    QLabel* text_label_ = nullptr;
};
