#pragma once

#include "appcontext.h"
#include "transfermanager.h"

#include <QHash>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QVBoxLayout;
class TransferRow;
namespace theme { class ElideLabel; }

// Sending files to a connected device and deciding about incoming ones.
class FilesPage : public QWidget
{
    Q_OBJECT
public:
    FilesPage(AppContext *context, TransferManager *transfers, QWidget *parent = nullptr);

    void selectPeer(const QString &peerId);
    void setRelay(bool relay);          // at least one connection runs via TURN

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void send(const QStringList &paths);
    void refresh();
    void refreshPeers();
    void chooseFolder();
    QString targetPeer() const;

    AppContext *m_context;
    TransferManager *m_transfers;
    QComboBox *m_peer;
    QPushButton *m_send;
    QLabel *m_hint;
    QLabel *m_notice;
    theme::ElideLabel *m_folder;
    QPushButton *m_clear;
    QLabel *m_empty;
    QVBoxLayout *m_list;
    QHash<quint64, TransferRow *> m_rows;
    QString m_chosen;                   // recipient picked by the user, survives a reconnect
    bool m_relay = false;
};
