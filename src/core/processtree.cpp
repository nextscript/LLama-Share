#include "processtree.h"

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <signal.h>
#include <unistd.h>
#endif

ProcessTree::ProcessTree(QProcess *process) : m_process(process)
{
#ifdef Q_OS_WIN
    m_job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    void *job = m_job;
    QObject::connect(process, &QProcess::started, process, [process, job] {
        const DWORD access = PROCESS_SET_QUOTA | PROCESS_TERMINATE;
        if (HANDLE handle = OpenProcess(access, FALSE, DWORD(process->processId()))) {
            AssignProcessToJobObject(job, handle);
            CloseHandle(handle);
        }
    }, Qt::DirectConnection);
#else
    process->setChildProcessModifier([] { ::setpgid(0, 0); });
    QObject::connect(process, &QProcess::started, process, [this, process] { m_group = process->processId(); });
#endif
}

ProcessTree::~ProcessTree()
{
    kill();
#ifdef Q_OS_WIN
    CloseHandle(m_job);
#endif
}

void ProcessTree::kill()
{
#ifdef Q_OS_WIN
    TerminateJobObject(m_job, 1);
#else
    if (m_group > 0)
        ::kill(pid_t(-m_group), SIGKILL);
    m_group = 0;
#endif
}
