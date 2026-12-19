#include "transferstore.h"

#include "transferprotocol.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStorageInfo>

using namespace Qt::StringLiterals;

namespace {
constexpr qint64 HashStep = 8 * 1024 * 1024;        // the worker thread also serves other transfers
constexpr qint64 SpaceCheckInterval = 64 * 1024 * 1024;
}

TransferReader::TransferReader(const QString &path, qint64 size, const QDateTime &modified)
    : m_file(path), m_size(size), m_modified(modified)
{
}

bool TransferReader::sourceUnchanged() const
{
    const QFileInfo info(m_file.fileName());
    return info.isFile() && info.size() == m_size && info.lastModified() == m_modified;
}

void TransferReader::open(qint64 prefix)
{
    if (!sourceUnchanged()) {
        fail(u"changed"_s);
        return;
    }
    if (!m_file.open(QIODevice::ReadOnly)) {
        fail(u"unreadable"_s);
        return;
    }
    m_prefix = prefix;
    hashPrefix();
}

void TransferReader::hashPrefix()
{
    if (m_position == m_prefix) {
        Q_EMIT ready(m_prefix > 0 ? m_hash.result() : QByteArray());
        return;
    }
    const QByteArray data = m_file.read(qMin(HashStep, m_prefix - m_position));
    if (data.isEmpty()) {
        fail(u"unreadable"_s);
        return;
    }
    m_hash.addData(data);
    m_position += data.size();
    QMetaObject::invokeMethod(this, &TransferReader::hashPrefix, Qt::QueuedConnection);
}

void TransferReader::read(int chunks)
{
    for (; chunks > 0 && !m_done && m_position < m_size; --chunks) {
        const QByteArray data = m_file.read(qMin<qint64>(transfer::ChunkSize, m_size - m_position));
        if (data.isEmpty()) {
            fail(m_file.error() == QFileDevice::NoError ? u"changed"_s : u"unreadable"_s);
            return;
        }
        m_hash.addData(data);
        m_position += data.size();
        Q_EMIT chunk(data);
    }
    if (m_done || m_position < m_size)
        return;
    if (!sourceUnchanged()) {
        fail(u"changed"_s);
        return;
    }
    m_done = true;
    m_file.close();
    Q_EMIT finished(m_hash.result());
}

void TransferReader::fail(const QString &code)
{
    m_done = true;
    m_file.close();
    Q_EMIT failed(code);
}

TransferWriter::TransferWriter(const Target &target) : m_target(target), m_file(target.partPath) {}

bool TransferWriter::spaceLeft(qint64 needed) const
{
    const QStorageInfo storage(m_target.folder);
    return !storage.isValid() || storage.bytesAvailable() - m_target.reserveBytes >= needed;
}

void TransferWriter::open()
{
    if (!QDir().mkpath(m_target.folder)) {
        fail(u"folder"_s);
        return;
    }
    const QFileInfo existing(m_target.partPath);
    if (!m_target.partPath.isEmpty() && existing.isFile() && !existing.isSymLink() && existing.size() <= m_target.size) {
        if (!spaceLeft(m_target.promisedBytes + m_target.size - existing.size()))
            fail(u"space"_s);
        else if (!m_file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
            fail(u"unwritable"_s);
        else
            hashExisting();
        return;
    }
    if (!spaceLeft(m_target.promisedBytes + m_target.size)) {
        fail(u"space"_s);
        return;
    }
    // NewOnly: never follow a link or touch a file that is already there.
    m_file.setFileName(QDir(m_target.folder).filePath(m_target.name.left(100) + u'.' + m_target.id + partSuffix()));
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        fail(u"unwritable"_s);
        return;
    }
    Q_EMIT ready(m_file.fileName(), 0, {});
}

void TransferWriter::hashExisting()
{
    const QByteArray data = m_file.read(HashStep);
    if (!data.isEmpty()) {
        m_hash.addData(data);
        m_position += data.size();
        QMetaObject::invokeMethod(this, &TransferWriter::hashExisting, Qt::QueuedConnection);
        return;
    }
    if (m_file.error() != QFileDevice::NoError) {
        fail(u"unreadable"_s);
        return;
    }
    m_lastSpaceCheck = m_position;
    Q_EMIT ready(m_file.fileName(), m_position, m_position > 0 ? m_hash.result() : QByteArray());
}

void TransferWriter::write(const QByteArray &data)
{
    if (m_failed)
        return;
    if (m_position - m_lastSpaceCheck >= SpaceCheckInterval) {
        m_lastSpaceCheck = m_position;
        if (!spaceLeft(m_target.size - m_position)) {
            fail(u"space"_s);
            return;
        }
    }
    // Handed over to the operating system before it is confirmed.
    if (m_file.write(data) != data.size() || !m_file.flush()) {
        fail(m_file.error() == QFileDevice::ResourceError || !spaceLeft(data.size()) ? u"space"_s : u"unwritable"_s);
        return;
    }
    m_hash.addData(data);
    m_position += data.size();
    Q_EMIT written(m_position);
}

void TransferWriter::finalize(const QByteArray &hash)
{
    if (m_failed)
        return;
    m_file.close();
    if (m_position != m_target.size || m_hash.result() != hash) {
        m_file.remove();
        fail(u"hash"_s);
        return;
    }
    const QString &name = m_target.name;
    const qsizetype dot = name.lastIndexOf(u'.');
    const QString base = dot > 0 ? name.left(dot) : name;
    const QString suffix = dot > 0 ? name.sliced(dot) : QString();
    for (int i = 0; i < 1000; ++i) {
        const QString path = QDir(m_target.folder).filePath(i == 0 ? name : base + u" (%1)"_s.arg(i) + suffix);
        if (QFileInfo::exists(path) || QFileInfo(path).isSymLink())
            continue;
        if (m_file.rename(path)) { // never replaces an existing file
            Q_EMIT done(path);
            return;
        }
        if (!QFileInfo::exists(path))
            break; // not a collision
    }
    fail(u"unwritable"_s);
}

void TransferWriter::discard()
{
    m_failed = true;
    m_file.close();
    if (m_file.fileName().endsWith(partSuffix()))
        m_file.remove();
}

void TransferWriter::fail(const QString &code)
{
    m_failed = true;
    m_file.close();
    Q_EMIT failed(code);
}

void TransferWriter::removeOrphans(const QString &folder, int olderThanHours)
{
    static const QRegularExpression ours(u"\\.[0-9a-f-]{36}\\.llamashare-part$"_s);
    const QDateTime limit = QDateTime::currentDateTime().addSecs(-olderThanHours * 3600LL);
    QDirIterator it(folder, {u'*' + partSuffix()}, QDir::Files | QDir::Hidden | QDir::NoSymLinks);
    while (it.hasNext()) {
        const QFileInfo info = it.nextFileInfo();
        if (ours.match(info.fileName()).hasMatch() && info.lastModified() < limit)
            QFile::remove(info.filePath());
    }
}
