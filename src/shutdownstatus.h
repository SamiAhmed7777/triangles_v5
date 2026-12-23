// Distributed under the MIT/X11 software license; see COPYING.
#ifndef TRIANGLES_SHUTDOWNSTATUS_H
#define TRIANGLES_SHUTDOWNSTATUS_H

#include <atomic>
#include <cstdlib>

// Process-lifetime shutdown outcome. A later successful cleanup must never
// overwrite evidence that an earlier shutdown step failed.
class ShutdownStatus
{
public:
    void MarkFailure() { m_exitCode.store(EXIT_FAILURE, std::memory_order_relaxed); }
    int ExitCode() const { return m_exitCode.load(std::memory_order_relaxed); }
private:
    std::atomic<int> m_exitCode{EXIT_SUCCESS};
};

#endif // TRIANGLES_SHUTDOWNSTATUS_H
