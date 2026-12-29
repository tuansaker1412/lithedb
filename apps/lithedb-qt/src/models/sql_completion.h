#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <memory>

namespace lith_models {

struct SqlTable {
    QString name;
    QStringList columns;
};

/// Names offered by SQL completion for one connection and database.
struct SqlCompletionSchema {
    QString driver;
    QList<SqlTable> tables;
};

using SqlCompletionSchemaPtr = std::shared_ptr<const SqlCompletionSchema>;

} // namespace lith_models
