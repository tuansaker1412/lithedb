#pragma once

#include "../../models/table_target.h"

#include <QWidget>

class QLabel;
class QTabWidget;
class TableDataWidget;
class TableStructureWidget;

class TablePageWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TablePageWidget(const lith_models::TableTarget& target, QWidget* parent = nullptr);

    const lith_models::TableTarget& target() const;
    QString connection_id() const;
    QString driver() const;
    QString database() const;
    QString table() const;
    quint64 current_page() const;
    void set_current_page(quint64 page);
    /// Starts a load. Answers that belong to an earlier one are out of date.
    int begin_load();
    int current_load() const;

    QLabel* detail_label() const;
    TableDataWidget* data_widget() const;
    TableStructureWidget* structure_widget() const;

private:
    lith_models::TableTarget target_;
    quint64 current_page_ = 0;
    int load_ = 0;
    QLabel* detail_label_ = nullptr;
    TableDataWidget* data_widget_ = nullptr;
    TableStructureWidget* structure_widget_ = nullptr;
};
