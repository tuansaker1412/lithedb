#pragma once

#include <QHeaderView>

/// The column header of every grid. It shows the type of a column behind its name when the model knows it.
class TypedHeaderView : public QHeaderView
{
    Q_OBJECT

public:
    explicit TypedHeaderView(QWidget* parent = nullptr);

protected:
    void paintSection(QPainter* painter, const QRect& rect, int section) const override;
    QSize sectionSizeFromContents(int section) const override;
};
