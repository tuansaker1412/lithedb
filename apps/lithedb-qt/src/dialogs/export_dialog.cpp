#include "export_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStandardPaths>

ExportDialog::ExportDialog(const lith_models::TableTarget& target, bool filtered, QWidget* parent)
    : TransferDialog(target, tr("Export Table"), tr("Export"), parent)
{
    format_combo_ = new QComboBox(this);
    format_combo_->addItem("CSV", "csv");
    format_combo_->addItem("JSON", "json");
    format_combo_->addItem("SQL INSERT", "sql");
    rows_combo_ = new QComboBox(this);
    rows_combo_->addItem(tr("All rows"));
    if (filtered) {
        rows_combo_->addItem(tr("Rows that match the current filters"));
        rows_combo_->setCurrentIndex(1);
    }
    delimiter_combo_ = make_delimiter_combo();
    header_check_ = new QCheckBox(tr("Column names in the first line"), this);
    header_check_->setChecked(true);
    mark_check_ = new QCheckBox(tr("Mark the file as UTF-8 for Excel"), this);
    form_->insertRow(0, tr("Format"), format_combo_);
    form_->insertRow(1, tr("Rows"), rows_combo_);
    form_->addRow(tr("Delimiter"), delimiter_combo_);
    form_->addRow(QString(), header_check_);
    form_->addRow(QString(), mark_check_);
    connect(format_combo_, &QComboBox::currentIndexChanged, this, [this]() { use_suffix(); });

    auto name = target.display_name();
    name.replace(QRegularExpression(R"([\\/:*?"<>|\x00-\x1f])"), "_");
    const auto folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    set_path(QDir::toNativeSeparators(QDir(folder).filePath(name + ".csv")));
}

QString ExportDialog::suffix() const
{
    return format_combo_->currentData().toString();
}

void ExportDialog::use_suffix()
{
    const bool csv = suffix() == "csv";
    for (QWidget* option : QList<QWidget*>{delimiter_combo_, header_check_, mark_check_}) {
        option->setEnabled(csv);
    }
    const QFileInfo file(path());
    if (QStringList{"csv", "json", "sql"}.contains(file.suffix().toLower())) {
        set_path(path().chopped(file.suffix().size()) + suffix());
    }
}

QString ExportDialog::choose_file()
{
    confirmed_path_ = QFileDialog::getSaveFileName(
        this, tr("Export Table"), path(), tr("%1 Files (*.%2);;All Files (*)").arg(suffix().toUpper(), suffix()));
    return confirmed_path_;
}

bool ExportDialog::confirm_start()
{
    if (!QFileInfo(path()).isAbsolute()) {
        show_error(tr("Enter the full path of the file"));
        return false;
    }
    if (path() == confirmed_path_ || !QFileInfo::exists(path())) {
        return true;
    }
    return QMessageBox::question(this, tr("Replace File"), tr("\"%1\" already exists. Replace it?").arg(path()))
        == QMessageBox::Yes;
}

bool ExportDialog::only_filtered() const
{
    return rows_combo_->currentIndex() == 1;
}

QJsonObject ExportDialog::options() const
{
    return {
        {"path", path()},
        {"format", suffix()},
        {"delimiter", delimiter_combo_->currentData().toString()},
        {"header", header_check_->isChecked()},
        {"byte_order_mark", mark_check_->isChecked()},
    };
}
