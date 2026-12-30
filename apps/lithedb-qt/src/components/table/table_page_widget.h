#pragma once

#include "../../models/table_target.h"

#include <QWidget>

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
    /// The number of rows per page of the last load.
    quint64 page_size() const;
    void set_page_size(quint64 size);
    /// Starts a load. Answers that belong to an earlier one are out of date.
    int begin_load();
    int current_load() const;

    TableDataWidget* data_widget() const;
    TableStructureWidget* structure_widget() const;

private:
    lith_models::TableTarget target_;
    quint64 current_page_ = 0;
    quint64 page_size_ = 0;
    int load_ = 0;
    TableDataWidget* data_widget_ = nullptr;
    TableStructureWidget* structure_widget_ = nullptr;
};
