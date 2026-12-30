#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace lith_models {

/// The table or view that a tab, dialog or schema change works on.
struct TableTarget {
    QString connection_id;
    QString driver;
    QString database;
    /// PostgreSQL only; empty for the other engines.
    QString schema;
    QString table;
    bool is_view = false;
    /// The connection refuses changes.
    bool read_only = false;

    /// The schema and name stay separate, because the bridge quotes each one.
    QJsonObject reference() const { return {{"schema", schema}, {"name", table}}; }

    QString key() const { return QStringList{"table", connection_id, database, schema, table}.join('\n'); }

    QString display_name() const
    {
        return schema.isEmpty() || schema == "public" ? table : schema + '.' + table;
    }
};

} // namespace lith_models
