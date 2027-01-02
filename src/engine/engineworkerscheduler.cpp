#include "engine/engineworkerscheduler.h"

#include <QMutexLocker>

#include "engine/engineworker.h"
#include "moc_engineworkerscheduler.cpp"
#include "util/assert.h"
#include "util/event.h"

EngineWorkerScheduler::EngineWorkerScheduler(QObject* pParent)
        : QThread(pParent),
          m_bWakeScheduler(false),
          m_scanPending(true),
          m_scanSemaphore(1),
          m_bQuit(false) {
}

EngineWorkerScheduler::~EngineWorkerScheduler() {
    stopAndWait();
}

void EngineWorkerScheduler::stopAndWait() {
    // A shutdown request must also survive the transition into acquire().
    m_bQuit.store(true);
    requestScan();
    wait();
}

void EngineWorkerScheduler::workerReady() {
    m_bWakeScheduler.store(true);
}

void EngineWorkerScheduler::addWorker(EngineWorker* pWorker) {
    DEBUG_ASSERT(pWorker);
    const auto lock = QMutexLocker(&m_mutex);
    m_workers.push_back(pWorker);
}

void EngineWorkerScheduler::runWorkers() {
    // Wake the scheduler if we have written a worker-ready message to the
    // scheduler. This is called from the callback thread, so we use an
    // atomic and not a mutex.
    if (m_bWakeScheduler.exchange(false)) {
        requestScan();
    }
}

void EngineWorkerScheduler::requestScan() {
    if (!m_scanPending.exchange(true)) {
        m_scanSemaphore.release();
    }
}

void EngineWorkerScheduler::run() {
    static const QString tag("EngineWorkerScheduler");
    while (true) {
        m_scanSemaphore.acquire();
        // Clear before scanning so requests during a scan schedule another
        // pass. Requests coalesced before this point are covered by this pass.
        m_scanPending.store(false);
        if (m_bQuit.load()) {
            break;
        }
        Event::start(tag);
        {
            const auto lock = QMutexLocker(&m_mutex);
            for(const auto& pWorker: m_workers) {
                pWorker->wakeIfReady();
            }
        }
        Event::end(tag);
    }
}
