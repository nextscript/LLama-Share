#pragma once

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QObject>
#include <QString>

// Disk access and hashing. The objects live in the transfer manager's worker thread and are only
// addressed through queued calls.

class TransferReader : public QObject
{
    Q_OBJECT
public:
    TransferReader(const QString &path, qint64 size, const QDateTime &modified);

    void open(qint64 prefix);   // → ready() with the hash of the first prefix bytes
    void read(int chunks);      // → chunk() for each, at the end finished()

Q_SIGNALS:
    void ready(const QByteArray &prefixHash);
    void chunk(const QByteArray &data);
    void finished(const QByteArray &hash);
    void failed(const QString &code);

private:
    bool sourceUnchanged() const;
    void hashPrefix();
    void fail(const QString &code);

    QFile m_file;
    qint64 m_size;
    QDateTime m_modified;
    qint64 m_position = 0;
    qint64 m_prefix = 0;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    bool m_done = false;
};

class TransferWriter : public QObject
{
    Q_OBJECT
public:
    struct Target {
        QString folder;
        QString name;
        QString id;
        qint64 size = 0;
        QString partPath;       // existing part of an interrupted transfer, otherwise empty
        qint64 reserveBytes = 0;  // has to stay free on the disk
        qint64 promisedBytes = 0; // still needed by transfers that are already running
    };
    explicit TransferWriter(const Target &target);

    void open();                // → ready()
    void write(const QByteArray &data);
    void finalize(const QByteArray &hash); // → done()
    void discard();

    static QString partSuffix() { return QStringLiteral(".llamashare-part"); }
    static void removeOrphans(const QString &folder, int olderThanHours);

Q_SIGNALS:
    void ready(const QString &partPath, qint64 offset, const QByteArray &prefixHash);
    void written(qint64 offset);
    void done(const QString &path);
    void failed(const QString &code);

private:
    void hashExisting();
    bool spaceLeft(qint64 needed) const;
    void fail(const QString &code);

    Target m_target;
    QFile m_file;
    qint64 m_position = 0;
    qint64 m_lastSpaceCheck = 0;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    bool m_failed = false;
};
