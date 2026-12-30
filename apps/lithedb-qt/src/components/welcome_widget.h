#pragma once

#include <QIcon>
#include <QList>
#include <QWidget>

class QLabel;
class QStackedWidget;
class QVBoxLayout;

/// What the window shows while no tab is open.
class WelcomeWidget : public QWidget
{
    Q_OBJECT

public:
    struct Connection {
        QString id;
        QString name;
        QString detail;
        QIcon icon;
        bool read_only = false;
    };

    explicit WelcomeWidget(QWidget* parent = nullptr);

    void set_connections(const QList<Connection>& connections);
    /// With an open connection the next step is a table or a query.
    void set_connected(bool connected);

signals:
    void newConnectionRequested(const QString& driver);
    void connectionRequested(const QString& connectionId);
    void newQueryRequested();

private:
    QStackedWidget* pages_ = nullptr;
    QLabel* list_title_ = nullptr;
    QWidget* list_ = nullptr;
    QVBoxLayout* list_layout_ = nullptr;
};
