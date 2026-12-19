#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QTimer>

#include <functional>

// Distributes the model's capacity among all guests: first in, first out within a guest,
// in turn between the guests. Without it, every guest's own limit would multiply the load.
class InferenceScheduler : public QObject
{
    Q_OBJECT
public:
    struct Limits {
        int maxActive = 1;                  // matches --parallel 1
        int maxQueuedPerGuest = 4;
        int maxQueued = 16;
        int queueTimeoutSeconds = 600;      // 0 = wait indefinitely
    };
    enum class Admission { Ok, GuestFull, Full };
    using Owner = const void *;

    explicit InferenceScheduler(QObject *parent = nullptr);

    void setLimits(const Limits &limits);
    const Limits &limits() const { return m_limits; }

    // Takes a place as soon as the upload begins, so that memory use stays bounded.
    Admission admit(Owner owner, quint32 id);
    // start is called at most once, always from the event loop. expired means: waited too long.
    void enqueue(Owner owner, quint32 id, std::function<void()> start, std::function<void()> expired);
    // Returns the place. Repeated calls have no effect.
    void release(Owner owner, quint32 id);
    void releaseAll(Owner owner);

    int active() const;
    int waiting() const { return int(m_jobs.size()) - active(); }

Q_SIGNALS:
    void changed();

private:
    enum class State { Uploading, Waiting, Active };
    struct Job {
        Owner owner = nullptr;
        quint32 id = 0;
        State state = State::Uploading;
        QElapsedTimer since;
        std::function<void()> start;
        std::function<void()> expired;
    };

    qsizetype find(Owner owner, quint32 id) const;
    void schedule();
    void pump();
    void expire();

    Limits m_limits;
    QList<Job> m_jobs;
    QHash<Owner, quint64> m_lastTurn;       // when an owner was last served, new ones first
    quint64 m_turn = 0;
    bool m_scheduled = false;
    QTimer m_expiry;
};
