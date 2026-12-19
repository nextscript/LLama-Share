#pragma once

#include <QProcess>

// Makes sure that no child processes are left behind, not even those of wrappers such as npx
// and not even if the app crashes (Windows).
class ProcessTree
{
public:
    explicit ProcessTree(QProcess *process); // before start()
    ~ProcessTree();
    ProcessTree(const ProcessTree &) = delete;
    ProcessTree &operator=(const ProcessTree &) = delete;

    void kill();

private:
    QProcess *m_process;
    void *m_job = nullptr;
    qint64 m_group = 0;
};
