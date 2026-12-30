#include "import_dialog.h"

#include "../components/table/typed_header_view.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

namespace {

enum Column { Name, Type, Source, Sample, ColumnCount };

} // namespace

ImportDialog::ImportDialog(const lith_models::TableTarget& target, const QJsonArray& columns, QWidget* parent)
    : TransferDialog(target, tr("Import CSV"), tr("Import"), parent)
{
    resize(760, 620);
    for (const auto& column : columns) {
        if (!column.toObject().value("generated").toBool()) {
            columns_.append(column);
        }
    }
    delimiter_combo_ = make_delimiter_combo();
    header_check_ = new QCheckBox(tr("The first line has column names"), this);
    header_check_->setChecked(true);
    null_check_ = new QCheckBox(tr("Import empty values as NULL"), this);
    null_check_->setChecked(true);
    null_check_->setToolTip(tr("Values written as \"\" stay empty text"));
    form_->addRow(tr("Delimiter"), delimiter_combo_);
    form_->addRow(QString(), header_check_);
    form_->addRow(QString(), null_check_);

    mapping_ = new QTableWidget(columns_.size(), ColumnCount, this);
    mapping_->setHorizontalHeader(new TypedHeaderView(mapping_));
    mapping_->setHorizontalHeaderLabels({tr("Table column"), tr("Type"), tr("From file"), tr("First value")});
    mapping_->setAccessibleName(tr("Column mapping"));
    mapping_->verticalHeader()->hide();
    mapping_->verticalHeader()->setDefaultSectionSize(52);
    mapping_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mapping_->setSelectionMode(QAbstractItemView::NoSelection);
    mapping_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    mapping_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    for (int row = 0; row < columns_.size(); ++row) {
        const auto column = columns_.at(row).toObject();
        mapping_->setItem(row, Name, new QTableWidgetItem(column.value("name").toString()));
        mapping_->setItem(row, Type, new QTableWidgetItem(column.value("data_type").toString()));
        mapping_->setItem(row, Sample, new QTableWidgetItem);
        auto* source = new QComboBox(mapping_);
        source->setAccessibleName(tr("Source of %1").arg(column.value("name").toString()));
        mapping_->setCellWidget(row, Source, source);
        connect(source, &QComboBox::currentIndexChanged, this, &ImportDialog::show_samples);
    }
    content_->addWidget(mapping_, 1);

    connect(delimiter_combo_, &QComboBox::activated, this, [this]() {
        if (!path().isEmpty()) {
            emit previewRequested(path(), delimiter_combo_->currentData().toString());
        }
    });
    connect(header_check_, &QCheckBox::toggled, this, &ImportDialog::fill_mapping);
    set_ready(false);
}

QComboBox* ImportDialog::source_combo(int row) const
{
    return qobject_cast<QComboBox*>(mapping_->cellWidget(row, Source));
}

QString ImportDialog::choose_file()
{
    return QFileDialog::getOpenFileName(
        this, tr("Import CSV"), path(), tr("CSV Files (*.csv *.tsv *.txt);;All Files (*)"));
}

void ImportDialog::file_changed()
{
    if (!path().isEmpty() && path() != previewed_path_) {
        previewed_path_ = path();
        set_ready(false);
        emit previewRequested(path(), QString());
    }
}

void ImportDialog::set_preview(const QString& path, const QJsonObject& preview)
{
    if (path != this->path()) {
        return;
    }
    delimiter_combo_->setCurrentIndex(delimiter_combo_->findData(preview.value("delimiter").toString()));
    rows_ = preview.value("rows").toArray();
    fill_mapping();
}

void ImportDialog::fill_mapping()
{
    const auto first = rows_.at(0).toArray();
    const bool header = header_check_->isChecked();
    QStringList names;
    for (int field = 0; field < first.size(); ++field) {
        const auto name = first.at(field).toString().trimmed();
        names.append(header && !name.isEmpty() ? name : tr("Column %1").arg(field + 1));
    }
    for (int row = 0; row < columns_.size(); ++row) {
        auto* source = source_combo(row);
        const QSignalBlocker blocker(source);
        source->clear();
        source->addItem(tr("(not imported)"));
        source->addItems(names);
        int field = -1;
        if (header) {
            field = static_cast<int>(names.indexOf(
                QRegularExpression(
                    QRegularExpression::anchoredPattern(QRegularExpression::escape(mapping_->item(row, Name)->text())),
                    QRegularExpression::CaseInsensitiveOption)));
        } else if (row < names.size()) {
            field = row;
        }
        source->setCurrentIndex(field + 1);
    }
    show_samples();
}

void ImportDialog::show_samples()
{
    const auto sample = rows_.at(header_check_->isChecked() ? 1 : 0).toArray();
    bool mapped = false;
    for (int row = 0; row < columns_.size(); ++row) {
        const int field = source_combo(row)->currentIndex() - 1;
        mapping_->item(row, Sample)->setText(field < 0 ? QString() : sample.at(field).toString().simplified().left(80));
        mapped = mapped || field >= 0;
    }
    set_ready(mapped);
}

QJsonObject ImportDialog::options() const
{
    QJsonArray mapping;
    for (int row = 0; row < columns_.size(); ++row) {
        const int field = source_combo(row)->currentIndex() - 1;
        if (field >= 0) {
            const auto column = columns_.at(row).toObject();
            mapping.append(QJsonObject{
                {"field", field}, {"column", column.value("name")}, {"data_type", column.value("data_type")}});
        }
    }
    return {
        {"path", path()},
        {"delimiter", delimiter_combo_->currentData().toString()},
        {"header", header_check_->isChecked()},
        {"empty_is_null", null_check_->isChecked()},
        {"mapping", mapping},
    };
}
