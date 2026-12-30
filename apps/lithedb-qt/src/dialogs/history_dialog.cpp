#include "history_dialog.h"

#include "../ui_helpers.h"
#include "../components/table/typed_header_view.h"

#include <QDateTime>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

HistoryDialog::HistoryDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Query History"));
    setModal(true);
    resize(860, 520);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);

    auto* titleLabel = new QLabel(tr("Query History"), this);
    titleLabel->setObjectName("windowTitle");
    layout->addWidget(titleLabel);
    search_edit_ = new QLineEdit(this);
    search_edit_->setPlaceholderText(tr("Search SQL..."));
    search_edit_->setAccessibleName(tr("Search query history"));
    search_edit_->setClearButtonEnabled(true);
    layout->addWidget(search_edit_);

    table_ = new QTableWidget(0, 4, this);
    table_->setHorizontalHeader(new TypedHeaderView(table_));
    table_->setHorizontalHeaderLabels({tr("Time"), tr("Connection"), tr("SQL"), tr("Result")});
    table_->setAccessibleName(tr("Query history"));
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setDefaultSectionSize(29);
    table_->setWordWrap(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    layout->addWidget(table_, 1);

    empty_label_ = new QLabel(tr("No queries found"), this);
    empty_label_->setObjectName("dimCaption");
    layout->addWidget(empty_label_);
    auto* note = new QLabel(tr("Queries that mention a password are not saved."), this);
    note->setObjectName("dimCaption");
    layout->addWidget(note);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    open_button_ = buttons->addButton(tr("Open in New Tab"), QDialogButtonBox::AcceptRole);
    auto* clear = buttons->addButton(tr("Clear History"), QDialogButtonBox::ResetRole);
    clear->setAutoDefault(false);
    lith_ui::set_role(open_button_, "primaryButton");
    open_button_->setDefault(true);
    open_button_->setEnabled(false);
    layout->addWidget(buttons);

    search_timer_ = new QTimer(this);
    search_timer_->setSingleShot(true);
    search_timer_->setInterval(200);
    connect(search_timer_, &QTimer::timeout, this, [this]() { emit searchRequested(search_edit_->text()); });
    connect(search_edit_, &QLineEdit::textChanged, search_timer_, qOverload<>(&QTimer::start));
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this]() {
        open_button_->setEnabled(table_->currentRow() >= 0);
    });
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this]() { open_current(); });
    connect(buttons, &QDialogButtonBox::accepted, this, &HistoryDialog::open_current);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(clear, &QPushButton::clicked, this, &HistoryDialog::clearRequested);
}

void HistoryDialog::set_entries(
    const QJsonArray& entries, const std::function<QString(const QString&)>& connection_name)
{
    table_->setRowCount(0);
    table_->setRowCount(static_cast<int>(entries.size()));
    for (int row = 0; row < entries.size(); ++row) {
        const auto entry = entries.at(row).toObject();
        const auto sql = entry.value("sql").toString();
        const auto status = entry.value("status").toString();
        const auto time = QDateTime::fromMSecsSinceEpoch(entry.value("time").toInteger());
        auto* timeItem = new QTableWidgetItem(QLocale().toString(time, QLocale::ShortFormat));
        timeItem->setData(Qt::UserRole, entry);
        auto* sqlItem = new QTableWidgetItem(sql.simplified().left(300));
        sqlItem->setToolTip(sql.left(2000));
        const auto rows = entry.value("rows").toInteger();
        const auto outcome = status == "ok"
            ? tr("%1, %2 ms").arg(rows == 1 ? tr("1 row") : tr("%1 rows").arg(rows)).arg(entry.value("duration_ms").toInteger())
            : (status == "stopped" ? tr("Stopped") : tr("Failed"));
        table_->setItem(row, 0, timeItem);
        table_->setItem(row, 1, new QTableWidgetItem(
            connection_name(entry.value("connection_id").toString()) + " / " + entry.value("database").toString()));
        table_->setItem(row, 2, sqlItem);
        table_->setItem(row, 3, new QTableWidgetItem(outcome));
    }
    empty_label_->setVisible(entries.isEmpty());
    if (!entries.isEmpty()) {
        table_->selectRow(0);
    }
    open_button_->setEnabled(!entries.isEmpty());
}

void HistoryDialog::open_current()
{
    const auto* item = table_->currentRow() >= 0 ? table_->item(table_->currentRow(), 0) : nullptr;
    if (item) {
        emit openRequested(item->data(Qt::UserRole).toJsonObject());
        accept();
    }
}
