#include "inferencescheduler.h"

using namespace std::chrono_literals;

InferenceScheduler::InferenceScheduler(QObject *parent) : QObject(parent)
{
    m_expiry.setInterval(1s);
    connect(&m_expiry, &QTimer::timeout, this, &InferenceScheduler::expire);
}

void InferenceScheduler::setLimits(const Limits &limits)
{
    m_limits = limits;
    m_limits.maxActive = qMax(1, limits.maxActive);
    schedule();
}

qsizetype InferenceScheduler::find(Owner owner, quint32 id) const
{
    for (qsizetype i = 0; i < m_jobs.size(); ++i) {
        if (m_jobs[i].owner == owner && m_jobs[i].id == id)
            return i;
    }
    return -1;
}

int InferenceScheduler::active() const
{
    int count = 0;
    for (const Job &job : m_jobs)
        count += job.state == State::Active;
    return count;
}

InferenceScheduler::Admission InferenceScheduler::admit(Owner owner, quint32 id)
{
    int own = 0;
    for (const Job &job : std::as_const(m_jobs))
        own += job.owner == owner;
    if (own >= m_limits.maxActive + m_limits.maxQueuedPerGuest)
        return Admission::GuestFull;
    if (m_jobs.size() >= m_limits.maxActive + m_limits.maxQueued)
        return Admission::Full;
    Job job;
    job.owner = owner;
    job.id = id;
    m_jobs.append(job);
    Q_EMIT changed();
    return Admission::Ok;
}

void InferenceScheduler::enqueue(Owner owner, quint32 id, std::function<void()> start, std::function<void()> expired)
{
    const qsizetype index = find(owner, id);
    if (index < 0 || m_jobs[index].state != State::Uploading)
        return;
    Job job = m_jobs.takeAt(index);
    job.state = State::Waiting;
    job.since.start();
    job.start = std::move(start);
    job.expired = std::move(expired);
    m_jobs.append(job); // the order in which the uploads were completed counts
    if (m_limits.queueTimeoutSeconds > 0)
        m_expiry.start();
    schedule();
}

void InferenceScheduler::release(Owner owner, quint32 id)
{
    const qsizetype index = find(owner, id);
    if (index < 0)
        return;
    m_jobs.removeAt(index);
    schedule();
}

void InferenceScheduler::releaseAll(Owner owner)
{
    m_lastTurn.remove(owner);
    if (m_jobs.removeIf([owner](const Job &job) { return job.owner == owner; }) > 0)
        schedule();
}

void InferenceScheduler::schedule()
{
    Q_EMIT changed();
    // Not directly: callers are in the middle of their own processing.
    if (!std::exchange(m_scheduled, true))
        QMetaObject::invokeMethod(this, &InferenceScheduler::pump, Qt::QueuedConnection);
}

void InferenceScheduler::pump()
{
    m_scheduled = false;
    const auto takeNext = [this]() -> std::function<void()> {
        Job *next = nullptr;
        for (Job &job : m_jobs) {
            if (job.state == State::Waiting && (!next || m_lastTurn.value(job.owner) < m_lastTurn.value(next->owner)))
                next = &job;
        }
        if (!next)
            return {};
        m_lastTurn.insert(next->owner, ++m_turn);
        next->state = State::Active;
        return std::exchange(next->start, nullptr);
    };
    while (active() < m_limits.maxActive) {
        const auto start = takeNext();
        if (!start)
            break;
        start();
    }
    Q_EMIT changed();
}

void InferenceScheduler::expire()
{
    const qint64 limit = m_limits.queueTimeoutSeconds * 1000LL;
    QList<std::function<void()>> expired;
    bool waiting = false;
    for (const Job &job : std::as_const(m_jobs)) {
        if (job.state != State::Waiting)
            continue;
        waiting = true;
        if (limit > 0 && job.since.elapsed() > limit)
            expired.append(job.expired);
    }
    if (!waiting)
        m_expiry.stop();
    for (const auto &notify : std::as_const(expired))
        notify();
}
