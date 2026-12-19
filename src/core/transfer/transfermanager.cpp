#include "transfermanager.h"

#include "peerlink.h"
#include "protocol.h"
#include "transferstore.h"

#include <QFileInfo>
#include <QJsonDocument>

#include <algorithm>

using namespace std::chrono_literals;
using namespace Qt::StringLiterals;

namespace {
constexpr int Prefetch = 32;            // chunks read ahead per transfer
constexpr int MaxHistory = 200;

QString controlChannel()
{
    return QLatin1String(protocol::FileControlChannel);
}

QString dataChannel()
{
    return QLatin1String(protocol::FileDataChannel);
}
} // namespace

struct TransferManager::Item : Transfer {
    QDateTime modified;                 // source
    QString target;                     // folder
    QString part;
    TransferReader *reader = nullptr;
    TransferWriter *writer = nullptr;
    QList<QByteArray> queue;            // read, not yet sent
    int reading = 0;                    // requested chunks
    qint64 moved = 0;                   // handed to the channel or received
    qint64 acked = 0;                   // last confirmation sent by the receiver
    QByteArray hash;                    // of the whole file
    qint64 rateBase = 0;
    QElapsedTimer progress;             // since the last confirmation
    QDateTime interrupted;
};

TransferManager::TransferManager(QObject *parent) : QObject(parent)
{
    m_worker.setObjectName(u"file-transfer"_s);
    m_tick.setInterval(500ms);
    connect(&m_tick, &QTimer::timeout, this, &TransferManager::tick);
    m_budgetTimer.setInterval(50ms);
    connect(&m_budgetTimer, &QTimer::timeout, this, &TransferManager::pump);
}

TransferManager::~TransferManager()
{
    blockSignals(true);
    // A part is only useful as long as this object knows about it.
    for (const ItemPtr &item : std::as_const(m_items)) {
        if (TransferWriter *writer = item->writer) {
            writer->disconnect(this);
            QMetaObject::invokeMethod(writer, &TransferWriter::discard, Qt::BlockingQueuedConnection);
            writer->deleteLater();
        } else if (!item->part.isEmpty()) {
            QFile::remove(item->part);
        }
        if (item->reader) {
            item->reader->disconnect(this);
            item->reader->deleteLater();
        }
    }
    m_worker.quit();
    m_worker.wait();
}

void TransferManager::setLimits(const TransferLimits &limits)
{
    m_limits = limits;
    m_limits.maxActive = qMax(1, limits.maxActive);
    m_budget = 0;
    m_budgetClock.start();
    if (limits.bytesPerSecond > 0)
        m_budgetTimer.start();
    else
        m_budgetTimer.stop();
    startWaiting();
    pump();
}

void TransferManager::setFolder(const QString &folder)
{
    m_folder = folder;
    TransferWriter::removeOrphans(folder, qMax(1, m_limits.partialHours));
}

QList<TransferManager::Peer> TransferManager::peers() const
{
    QList<Peer> out;
    for (auto it = m_connections.begin(); it != m_connections.end(); ++it) {
        if (!m_blocked.contains(it.key()))
            out.append({it.key(), it->name});
    }
    std::sort(out.begin(), out.end(),
              [](const Peer &a, const Peer &b) { return std::tie(a.name, a.id) < std::tie(b.name, b.id); });
    return out;
}

void TransferManager::attach(const QString &peerId, const QString &name, PeerLink *link)
{
    detach(peerId);
    m_connections.insert(peerId, {link, name});
    connect(link, &PeerLink::channelMessage, this, [this, peerId](const QString &label, const QByteArray &data) {
        if (label == controlChannel())
            receiveControl(peerId, data);
        else if (label == dataChannel())
            receiveChunk(peerId, data);
    });
    connect(link, &PeerLink::channelWritable, this, &TransferManager::pump);
    connect(link, &PeerLink::channelOpened, this, &TransferManager::pump);
    connect(link, &PeerLink::writable, this, &TransferManager::pump);
    const auto items = m_items;
    for (const ItemPtr &item : items) {
        if (item->peerId != peerId)
            continue;
        item->peerName = name;
        if (item->outgoing && (item->state == State::Interrupted || item->state == State::Offered))
            offer(item, item->state == State::Interrupted || item->continuation);
    }
    Q_EMIT peersChanged();
    Q_EMIT changed();
}

void TransferManager::detach(const QString &peerId)
{
    const auto connection = m_connections.constFind(peerId);
    if (connection == m_connections.cend())
        return;
    if (connection->link)
        connection->link->disconnect(this);
    m_connections.erase(connection);
    const auto items = m_items;
    for (const ItemPtr &item : items) {
        if (item->peerId != peerId || item->finished() || item->state == State::Interrupted)
            continue;
        if (item->state == State::Offered && item->outgoing)
            continue; // is offered again
        const bool keep = item->outgoing || (m_limits.keepPartial && (item->writer || !item->part.isEmpty()));
        stopWorkers(item, !keep);
        if (!keep) {
            finish(item, State::Failed, u"The connection was lost."_s);
            continue;
        }
        item->state = State::Interrupted;
        item->pausedHere = item->pausedThere = false;
        item->bytesPerSecond = 0;
        item->interrupted = QDateTime::currentDateTime();
        m_tick.start();
    }
    startWaiting();
    Q_EMIT peersChanged();
    Q_EMIT changed();
}

void TransferManager::setAllowed(const QString &peerId, bool allowed)
{
    if (m_blocked.contains(peerId) != allowed)
        return;
    if (allowed) {
        m_blocked.remove(peerId);
    } else {
        m_blocked.insert(peerId);
        const auto items = m_items;
        for (const ItemPtr &item : items) {
            if (item->peerId == peerId)
                cancel(item->key);
        }
    }
    Q_EMIT peersChanged();
}

void TransferManager::forget(const QString &peerId)
{
    detach(peerId);
    m_blocked.remove(peerId);
    const auto items = m_items;
    for (const ItemPtr &item : items) {
        if (item->peerId == peerId && !item->finished()) {
            stopWorkers(item, true);
            finish(item, State::Failed, u"The connection was ended."_s);
        }
    }
}

TransferManager::ItemPtr TransferManager::find(quint64 key) const
{
    const auto it = std::find_if(m_items.begin(), m_items.end(), [&](const ItemPtr &i) { return i->key == key; });
    return it == m_items.end() ? nullptr : *it;
}

TransferManager::ItemPtr TransferManager::find(const QString &peerId, const QUuid &id, bool outgoing) const
{
    const auto it = std::find_if(m_items.begin(), m_items.end(), [&](const ItemPtr &i) {
        return i->id == id && i->peerId == peerId && i->outgoing == outgoing;
    });
    return it == m_items.end() ? nullptr : *it;
}

QList<TransferManager::Transfer> TransferManager::transfers() const
{
    QList<Transfer> out;
    for (const ItemPtr &item : m_items)
        out.append(*item);
    return out;
}

TransferManager::Transfer TransferManager::transfer(quint64 key) const
{
    const ItemPtr item = find(key);
    return item ? Transfer(*item) : Transfer();
}

int TransferManager::activeCount(const QString &peerId) const
{
    return int(std::count_if(m_items.begin(), m_items.end(), [&](const ItemPtr &i) {
        return i->running() && (peerId.isEmpty() || i->peerId == peerId);
    }));
}

int TransferManager::openOffers() const
{
    return int(std::count_if(m_items.begin(), m_items.end(),
                             [](const ItemPtr &i) { return !i->outgoing && i->state == State::Offered; }));
}

void TransferManager::postTo(const QString &peerId, const QUuid &id, const char *type, QJsonObject fields)
{
    const QPointer<PeerLink> link = m_connections.value(peerId).link;
    if (!link)
        return;
    fields.insert(u"t"_s, QLatin1String(type));
    fields.insert(u"id"_s, id.toString(QUuid::WithoutBraces));
    link->sendOn(controlChannel(), QJsonDocument(fields).toJson(QJsonDocument::Compact));
}

void TransferManager::post(const ItemPtr &item, const char *type, const QJsonObject &fields)
{
    postTo(item->peerId, item->id, type, fields);
}

// ---------- Actions on this side

QString TransferManager::sendFiles(const QString &peerId, const QStringList &paths)
{
    if (!m_connections.contains(peerId) || m_blocked.contains(peerId))
        return u"The recipient is not connected."_s;
    QStringList problems;
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (!info.isFile() || !info.isReadable()) {
            problems.append(info.isDir() ? u"%1 is a folder. Only files can be sent."_s.arg(info.fileName())
                                         : u"%1 cannot be read."_s.arg(info.fileName()));
            continue;
        }
        auto item = std::make_shared<Item>();
        item->key = m_nextKey++;
        item->id = QUuid::createUuid();
        item->peerId = peerId;
        item->peerName = m_connections[peerId].name;
        item->outgoing = true;
        item->name = info.fileName();
        item->size = info.size();
        item->path = info.absoluteFilePath();
        item->modified = info.lastModified();
        m_items.append(item);
        offer(item, false);
    }
    Q_EMIT changed();
    return problems.join(u'\n');
}

QString TransferManager::retry(quint64 key, const QString &peerId)
{
    const ItemPtr item = find(key);
    if (!item || !item->outgoing || !(item->finished() || item->state == State::Interrupted))
        return {};
    const QString problem = sendFiles(peerId, {item->path});
    if (problem.isEmpty()) {
        m_items.removeOne(item);
        Q_EMIT changed();
    }
    return problem;
}

void TransferManager::offer(const ItemPtr &item, bool again)
{
    item->state = State::Offered;
    item->continuation = again;
    post(item, "offer", {{u"v"_s, transfer::Version},
                         {u"name"_s, item->name.left(255)},
                         {u"size"_s, QString::number(item->size)},
                         {u"again"_s, again}});
}

void TransferManager::accept(quint64 key, const QString &folder)
{
    const ItemPtr item = find(key);
    if (!item || item->outgoing || item->state != State::Offered)
        return;
    if (item->part.isEmpty()) // an existing part stays where it is
        item->target = folder.isEmpty() ? m_folder : folder;
    item->state = State::Waiting;
    startWaiting();
    Q_EMIT changed();
}

void TransferManager::reject(quint64 key)
{
    const ItemPtr item = find(key);
    if (!item || item->outgoing || item->state != State::Offered)
        return;
    post(item, "reject", {{u"code"_s, u"declined"_s}});
    stopWorkers(item, true);
    finish(item, State::Rejected);
}

void TransferManager::pause(quint64 key)
{
    const ItemPtr item = find(key);
    if (!item || item->pausedHere || item->state != State::Active)
        return;
    item->pausedHere = true;
    post(item, "pause");
    Q_EMIT changed();
}

void TransferManager::resume(quint64 key)
{
    const ItemPtr item = find(key);
    if (!item || !item->pausedHere)
        return;
    item->pausedHere = false;
    item->progress.start();
    post(item, "resume");
    pump();
    Q_EMIT changed();
}

void TransferManager::cancel(quint64 key)
{
    const ItemPtr item = find(key);
    if (!item || item->finished())
        return;
    post(item, "cancel");
    stopWorkers(item, true);
    finish(item, State::Cancelled);
}

void TransferManager::clearFinished()
{
    m_items.removeIf([](const ItemPtr &i) { return i->finished(); });
    Q_EMIT changed();
}

// ---------- Messages from the other side

void TransferManager::receiveControl(const QString &peerId, const QByteArray &data)
{
    if (data.size() > transfer::MaxControlSize)
        return;
    const QJsonObject message = QJsonDocument::fromJson(data).object();
    const QString type = message["t"_L1].toString();
    const QUuid id = QUuid::fromString(message["id"_L1].toString());
    if (id.isNull())
        return;
    if (type == "offer"_L1) {
        receiveOffer(peerId, id, message);
        return;
    }

    // Messages from the receiver concern what we send, "finish" what we receive. The rest goes both ways.
    const bool fromReceiver = type == "accept"_L1 || type == "reject"_L1 || type == "ack"_L1 || type == "complete"_L1;
    ItemPtr item = find(peerId, id, fromReceiver);
    if (!item && !fromReceiver && type != "finish"_L1)
        item = find(peerId, id, true);
    if (!item || item->finished() || item->state == State::Interrupted)
        return;

    if (type == "accept"_L1) {
        const auto offset = transfer::parseSize(message["offset"_L1]);
        if (item->state != State::Offered || !offset || *offset > item->size || (*offset > 0 && !item->continuation)) {
            fail(item, u"protocol"_s, true);
            return;
        }
        startReading(item, *offset, QByteArray::fromHex(message["sha256"_L1].toString().toLatin1()));
    } else if (type == "reject"_L1) {
        if (item->state == State::Offered)
            finish(item, State::Rejected, describe(message["code"_L1].toString()));
    } else if (type == "ack"_L1) {
        const auto offset = transfer::parseSize(message["offset"_L1]);
        if (!offset || *offset > item->moved) {
            fail(item, u"protocol"_s, true);
            return;
        }
        if (*offset > item->confirmed) {
            item->confirmed = *offset;
            item->progress.start();
        }
        pump();
    } else if (type == "complete"_L1) {
        if (item->state != State::Verifying) {
            fail(item, u"protocol"_s, true);
            return;
        }
        item->confirmed = item->size;
        stopWorkers(item, false);
        finish(item, State::Completed);
        Q_EMIT completed(item->key);
    } else if (type == "pause"_L1 || type == "resume"_L1) {
        item->pausedThere = type == "pause"_L1;
        item->progress.start();
        pump();
        Q_EMIT changed();
    } else if (type == "finish"_L1) {
        const auto size = transfer::parseSize(message["size"_L1]);
        const QByteArray hash = QByteArray::fromHex(message["sha256"_L1].toString().toLatin1());
        if (item->state != State::Active || !item->hash.isEmpty() || size != item->size || hash.size() != 32) {
            fail(item, u"protocol"_s, true);
            return;
        }
        item->hash = hash; // the data channel may still deliver chunks
        checkReceived(item);
    } else if (type == "cancel"_L1) {
        stopWorkers(item, true);
        finish(item, State::Cancelled, u"Cancelled by the other side."_s);
    } else if (type == "error"_L1) {
        fail(item, message["code"_L1].toString(), false);
    }
}

void TransferManager::receiveOffer(const QString &peerId, const QUuid &id, const QJsonObject &message)
{
    const auto refuse = [&](const QString &code) { postTo(peerId, id, "reject", {{u"code"_s, code}}); };
    const auto size = transfer::parseSize(message["size"_L1]);
    const QString name = transfer::safeFileName(message["name"_L1].toString().left(1024));
    if (message["v"_L1].toInt() != transfer::Version || !size) {
        refuse(u"protocol"_s);
        return;
    }
    if (m_blocked.contains(peerId)) {
        refuse(u"not_permitted"_s);
        return;
    }
    if (*size > m_limits.maxFileBytes) {
        refuse(u"too_large"_s);
        return;
    }
    ItemPtr item = find(peerId, id, false);
    if (item) {
        // Only the same file from the same peer continues a part. It still has to be accepted again.
        if (item->state != State::Interrupted || item->size != *size || item->name != name) {
            refuse(u"changed"_s);
            return;
        }
        item->state = State::Offered;
        item->continuation = !item->part.isEmpty();
    } else {
        const auto open = std::count_if(m_items.begin(), m_items.end(), [&](const ItemPtr &i) {
            return i->peerId == peerId && !i->outgoing && !i->finished();
        });
        if (open >= m_limits.maxOffers) {
            refuse(u"too_many"_s);
            return;
        }
        item = std::make_shared<Item>();
        item->key = m_nextKey++;
        item->id = id;
        item->peerId = peerId;
        item->peerName = m_connections[peerId].name;
        item->name = name;
        item->size = *size;
        m_items.append(item);
    }
    Q_EMIT changed();
    Q_EMIT offerReceived(item->key);
}

void TransferManager::receiveChunk(const QString &peerId, const QByteArray &frame)
{
    const auto chunk = transfer::decodeChunk(frame);
    const ItemPtr item = chunk ? find(peerId, chunk->id, false) : nullptr;
    if (!item || item->state != State::Active)
        return; // late chunks of a cancelled transfer are normal
    const qint64 end = chunk->offset + chunk->data.size();
    if (chunk->offset != item->moved || end > item->size || end - item->acked > transfer::Window + transfer::ChunkSize) {
        fail(item, u"protocol"_s, true);
        return;
    }
    item->moved = end;
    QMetaObject::invokeMethod(item->writer, [writer = item->writer, data = chunk->data] { writer->write(data); });
    checkReceived(item);
}

void TransferManager::checkReceived(const ItemPtr &item)
{
    if (item->hash.isEmpty() || item->moved != item->size)
        return;
    item->state = State::Verifying;
    QMetaObject::invokeMethod(item->writer, [writer = item->writer, hash = item->hash] { writer->finalize(hash); });
    Q_EMIT changed();
}

// ---------- Receiving

// Begins with accepted files as soon as there is room.
void TransferManager::startWaiting()
{
    auto busy = std::count_if(m_items.begin(), m_items.end(), [](const ItemPtr &i) { return i->writer != nullptr; });
    const auto items = m_items;
    for (const ItemPtr &item : items) {
        if (!item->outgoing && item->state == State::Waiting && busy < m_limits.maxActive) {
            ++busy;
            startWriting(item);
        }
    }
}

void TransferManager::startWriting(const ItemPtr &item)
{
    if (!m_worker.isRunning())
        m_worker.start();
    m_tick.start();
    TransferWriter::Target target{item->target, item->name, item->id.toString(QUuid::WithoutBraces), item->size,
                                  item->part, m_limits.reserveBytes, 0};
    for (const ItemPtr &other : std::as_const(m_items)) {
        if (other->writer)
            target.promisedBytes += other->size - other->confirmed;
    }
    auto *writer = new TransferWriter(target);
    writer->moveToThread(&m_worker);
    item->writer = writer;
    item->state = State::Preparing;
    item->hash.clear();
    // Queued signals still arrive after a disconnect, so results of a replaced writer have to be ignored.
    const auto current = [weak = std::weak_ptr<Item>(item), writer] {
        const ItemPtr item = weak.lock();
        return item && item->writer == writer ? item : nullptr;
    };
    connect(writer, &TransferWriter::ready, this,
            [this, current](const QString &part, qint64 offset, const QByteArray &hash) {
        const ItemPtr item = current();
        if (!item)
            return;
        item->part = part;
        item->moved = item->acked = item->confirmed = item->rateBase = offset;
        item->state = State::Active;
        QJsonObject fields{{u"offset"_s, QString::number(offset)}};
        if (offset > 0)
            fields.insert(u"sha256"_s, QString::fromLatin1(hash.toHex()));
        post(item, "accept", fields);
        Q_EMIT changed();
    });
    connect(writer, &TransferWriter::written, this, [this, current](qint64 offset) {
        const ItemPtr item = current();
        if (!item)
            return;
        item->confirmed = offset;
        if (offset - item->acked >= transfer::AckInterval || offset == item->size)
            sendAck(item);
    });
    connect(writer, &TransferWriter::done, this, [this, current](const QString &path) {
        const ItemPtr item = current();
        if (!item)
            return;
        item->path = path;
        item->part.clear();
        stopWorkers(item, false);
        post(item, "complete");
        finish(item, State::Completed);
        Q_EMIT completed(item->key);
    });
    connect(writer, &TransferWriter::failed, this, [this, current](const QString &code) {
        if (const ItemPtr item = current())
            fail(item, code, true);
    });
    QMetaObject::invokeMethod(writer, &TransferWriter::open);
}

void TransferManager::sendAck(const ItemPtr &item)
{
    if (item->confirmed == item->acked)
        return;
    item->acked = item->confirmed;
    post(item, "ack", {{u"offset"_s, QString::number(item->acked)}});
}

// ---------- Sending

void TransferManager::startReading(const ItemPtr &item, qint64 offset, const QByteArray &hash)
{
    if (!m_worker.isRunning())
        m_worker.start();
    m_tick.start();
    auto *reader = new TransferReader(item->path, item->size, item->modified);
    reader->moveToThread(&m_worker);
    item->reader = reader;
    item->state = State::Preparing;
    item->hash.clear();
    // Queued signals still arrive after a disconnect, so results of a replaced reader have to be ignored.
    const auto current = [weak = std::weak_ptr<Item>(item), reader] {
        const ItemPtr item = weak.lock();
        return item && item->reader == reader ? item : nullptr;
    };
    connect(reader, &TransferReader::ready, this, [this, current, offset, hash](const QByteArray &own) {
        const ItemPtr item = current();
        if (!item)
            return;
        if (offset > 0 && own != hash) {
            fail(item, u"changed"_s, true);
            return;
        }
        item->moved = item->confirmed = item->rateBase = offset;
        item->state = State::Active;
        item->progress.start();
        refill(item);
        Q_EMIT changed();
    });
    connect(reader, &TransferReader::chunk, this, [this, current](const QByteArray &data) {
        if (const ItemPtr item = current()) {
            item->queue.append(data);
            --item->reading;
            pump();
        }
    });
    connect(reader, &TransferReader::finished, this, [this, current](const QByteArray &full) {
        if (const ItemPtr item = current()) {
            item->hash = full;
            pump();
        }
    });
    connect(reader, &TransferReader::failed, this, [this, current](const QString &code) {
        if (const ItemPtr item = current())
            fail(item, code, true);
    });
    QMetaObject::invokeMethod(reader, [reader, offset] { reader->open(offset); });
}

void TransferManager::refill(const ItemPtr &item)
{
    if (!item->reader || !item->hash.isEmpty() || item->reading > 0 || item->queue.size() > Prefetch / 2)
        return;
    const int wanted = Prefetch - int(item->queue.size());
    const qint64 unread = (item->size - item->moved + transfer::ChunkSize - 1) / transfer::ChunkSize - item->queue.size();
    item->reading = int(qMin<qint64>(wanted, unread));
    QMetaObject::invokeMethod(item->reader, [reader = item->reader, wanted] { reader->read(wanted); });
}

void TransferManager::pump()
{
    if (std::exchange(m_pumping, true))
        return;
    const qint64 rate = m_limits.bytesPerSecond;
    if (rate > 0 && m_budgetClock.elapsed() >= 10) // saves up at most a quarter of a second
        m_budget = qMin(m_budget + m_budgetClock.restart() * rate / 1000, qMax<qint64>(rate / 4, transfer::ChunkSize));
    QList<ItemPtr> sending;
    for (const ItemPtr &item : std::as_const(m_items)) {
        if (item->outgoing && item->state == State::Active && !item->paused() && sending.size() < m_limits.maxActive)
            sending.append(item);
    }
    if (!sending.isEmpty()) // everyone gets to be first in turn
        std::rotate(sending.begin(), sending.begin() + qsizetype(m_turn++ % quint64(sending.size())), sending.end());
    for (bool moved = true; moved;) {
        moved = false;
        for (const ItemPtr &item : std::as_const(sending)) {
            const QPointer<PeerLink> link = m_connections.value(item->peerId).link;
            // canSend(): if the inference channel is backed up, files have to wait.
            if (item->queue.isEmpty() || !link || !link->canSend() || !link->canSendOn(dataChannel())
                || item->moved - item->confirmed >= transfer::Window || (rate > 0 && m_budget < item->queue.first().size())
                || !link->sendOn(dataChannel(), transfer::encodeChunk(item->id, item->moved, item->queue.first())))
                continue;
            const qint64 sent = item->queue.takeFirst().size();
            if (item->moved == item->confirmed)
                item->progress.start(); // nothing was outstanding until now
            item->moved += sent;
            m_budget -= sent;
            moved = true;
        }
    }
    for (const ItemPtr &item : std::as_const(sending)) {
        refill(item);
        if (item->queue.isEmpty() && !item->hash.isEmpty() && item->moved == item->size) {
            item->state = State::Verifying;
            item->progress.start();
            post(item, "finish", {{u"size"_s, QString::number(item->size)},
                                  {u"sha256"_s, QString::fromLatin1(item->hash.toHex())}});
        }
    }
    m_pumping = false;
}

// ---------- End of a transfer

void TransferManager::stopWorkers(const ItemPtr &item, bool discardPart)
{
    if (TransferReader *reader = std::exchange(item->reader, nullptr)) {
        reader->disconnect(this);
        reader->deleteLater();
    }
    if (TransferWriter *writer = std::exchange(item->writer, nullptr)) {
        writer->disconnect(this);
        if (discardPart)
            QMetaObject::invokeMethod(writer, &TransferWriter::discard);
        writer->deleteLater();
    } else if (discardPart && !item->part.isEmpty()) {
        QFile::remove(item->part);
    }
    if (discardPart)
        item->part.clear();
    item->queue.clear();
    item->reading = 0;
}

void TransferManager::fail(const ItemPtr &item, const QString &code, bool tellPeer)
{
    if (item->finished())
        return;
    if (tellPeer)
        post(item, "error", {{u"code"_s, code}});
    stopWorkers(item, true);
    finish(item, State::Failed, describe(code));
}

void TransferManager::finish(const ItemPtr &item, State state, const QString &error)
{
    item->state = state;
    item->error = error;
    item->pausedHere = item->pausedThere = false;
    item->bytesPerSecond = 0;
    for (qsizetype i = 0; i < m_items.size() && m_items.size() > MaxHistory;) {
        if (m_items[i]->finished() && m_items[i] != item)
            m_items.removeAt(i);
        else
            ++i;
    }
    startWaiting();
    pump();
    Q_EMIT changed();
}

void TransferManager::tick()
{
    bool busy = false;
    const QDateTime expired = QDateTime::currentDateTime().addSecs(-m_limits.partialHours * 3600LL);
    const auto items = m_items;
    for (const ItemPtr &item : items) {
        if (item->state == State::Interrupted) {
            busy = true;
            if (item->interrupted < expired) {
                stopWorkers(item, true);
                finish(item, State::Failed, u"The connection was lost."_s);
            }
            continue;
        }
        if (!item->running())
            continue;
        busy = true;
        if (item->writer)
            sendAck(item);
        const qint64 rate = (item->confirmed - item->rateBase) * 1000 / m_tick.interval();
        item->rateBase = item->confirmed;
        item->bytesPerSecond = item->bytesPerSecond > 0 ? (item->bytesPerSecond * 3 + rate) / 4 : rate;
        const bool outstanding = item->outgoing && !item->paused()
                                 && (item->state == State::Verifying
                                     || (item->state == State::Active && item->moved > item->confirmed));
        if (outstanding && item->progress.hasExpired(transfer::StallSeconds * 1000LL))
            fail(item, u"stalled"_s, true);
    }
    if (!busy)
        m_tick.stop();
    Q_EMIT changed();
}

QString TransferManager::describe(const QString &code)
{
    static const QHash<QString, QString> texts{
        {u"declined"_s, u"Declined."_s},
        {u"not_permitted"_s, u"The other side does not allow file transfers."_s},
        {u"too_large"_s, u"The file exceeds the recipient's size limit."_s},
        {u"too_many"_s, u"The recipient already has too many open offers."_s},
        {u"space"_s, u"Not enough free disk space at the recipient."_s},
        {u"folder"_s, u"The target folder cannot be created."_s},
        {u"unwritable"_s, u"The file cannot be written at the recipient."_s},
        {u"unreadable"_s, u"The file cannot be read."_s},
        {u"changed"_s, u"The file has changed. Please send it again."_s},
        {u"hash"_s, u"The received file is damaged and was discarded."_s},
        {u"stalled"_s, u"The other side no longer responds."_s},
    };
    return texts.value(code, u"The other side does not follow the protocol."_s);
}
