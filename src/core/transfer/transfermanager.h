#pragma once

#include "transferprotocol.h"

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QThread>
#include <QTimer>

#include <memory>

class PeerLink;

struct TransferLimits {
    qint64 maxFileBytes = 256LL * 1024 * 1024 * 1024;
    int maxActive = 4;                  // per direction, others wait
    int maxOffers = 64;                 // unfinished incoming files per peer
    qint64 bytesPerSecond = 0;          // all sending transfers together, 0 = unlimited
    qint64 reserveBytes = 256LL * 1024 * 1024; // stays free on the disk
    bool keepPartial = true;            // after a lost connection
    int partialHours = 24;
};

// Sends and receives files to and from the connected peers. Nothing is received without accept().
// Transfers belong to a peer ID. After a reconnect the same peer can continue them, after accepting again.
class TransferManager : public QObject
{
    Q_OBJECT
public:
    enum class State { Offered, Waiting, Preparing, Active, Verifying, Completed, Rejected, Cancelled, Interrupted, Failed };
    Q_ENUM(State)

    struct Transfer {
        quint64 key = 0;                // local, unique across all peers
        QUuid id;
        QString peerId;
        QString peerName;
        bool outgoing = false;
        QString name;
        qint64 size = 0;
        qint64 confirmed = 0;           // written by the receiver
        State state = State::Offered;
        bool pausedHere = false;
        bool pausedThere = false;
        bool continuation = false;      // offer for an interrupted transfer
        qint64 bytesPerSecond = 0;
        QString path;                   // source, or the final file once completed
        QString error;

        bool paused() const { return pausedHere || pausedThere; }
        bool running() const { return state == State::Waiting || state == State::Preparing || state == State::Active || state == State::Verifying; }
        bool finished() const { return state == State::Completed || state == State::Rejected || state == State::Cancelled || state == State::Failed; }
    };
    struct Peer {
        QString id;
        QString name;
    };

    explicit TransferManager(QObject *parent = nullptr);
    ~TransferManager() override;

    void setLimits(const TransferLimits &limits);
    const TransferLimits &limits() const { return m_limits; }
    void setFolder(const QString &folder);      // default target, also removes orphaned parts there
    QString folder() const { return m_folder; }

    // As soon as the control channel is open, so that no offer is missed. Data may follow later.
    void attach(const QString &peerId, const QString &name, PeerLink *link);
    void detach(const QString &peerId);
    void setAllowed(const QString &peerId, bool allowed);
    void forget(const QString &peerId);         // will not return
    QList<Peer> peers() const;                  // connected and allowed

    // Returns a message if a file cannot be offered.
    QString sendFiles(const QString &peerId, const QStringList &paths);
    void accept(quint64 key, const QString &folder = {});
    void reject(quint64 key);
    void pause(quint64 key);
    void resume(quint64 key);
    void cancel(quint64 key);
    QString retry(quint64 key, const QString &peerId); // outgoing only, as a new offer
    void clearFinished();

    QList<Transfer> transfers() const;
    Transfer transfer(quint64 key) const;
    int activeCount(const QString &peerId = {}) const;
    int openOffers() const;                     // waiting for an answer from this side

Q_SIGNALS:
    void changed();
    void peersChanged();
    void offerReceived(quint64 key);
    void completed(quint64 key);

private:
    struct Item;
    struct Connection {
        QPointer<PeerLink> link;
        QString name;
    };
    using ItemPtr = std::shared_ptr<Item>;

    ItemPtr find(quint64 key) const;
    ItemPtr find(const QString &peerId, const QUuid &id, bool outgoing) const;
    void post(const ItemPtr &item, const char *type, const QJsonObject &fields = {});
    void postTo(const QString &peerId, const QUuid &id, const char *type, QJsonObject fields);
    void offer(const ItemPtr &item, bool again);
    void receiveControl(const QString &peerId, const QByteArray &data);
    void receiveOffer(const QString &peerId, const QUuid &id, const QJsonObject &message);
    void receiveChunk(const QString &peerId, const QByteArray &frame);
    void startReading(const ItemPtr &item, qint64 offset, const QByteArray &hash);
    void startWriting(const ItemPtr &item);
    void startWaiting();
    void checkReceived(const ItemPtr &item);
    void pump();
    void refill(const ItemPtr &item);
    void sendAck(const ItemPtr &item);
    void fail(const ItemPtr &item, const QString &code, bool tellPeer);
    void finish(const ItemPtr &item, State state, const QString &error = {});
    void stopWorkers(const ItemPtr &item, bool discardPart);
    void tick();
    static QString describe(const QString &code);

    TransferLimits m_limits;
    QString m_folder;
    QThread m_worker;
    QHash<QString, Connection> m_connections;
    QSet<QString> m_blocked;
    QList<ItemPtr> m_items;
    quint64 m_nextKey = 1;
    quint64 m_turn = 0;
    bool m_pumping = false;
    qint64 m_budget = 0;
    QElapsedTimer m_budgetClock;
    QTimer m_budgetTimer;
    QTimer m_tick;
};
