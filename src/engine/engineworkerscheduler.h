#pragma once

#include <QMutex>
#include <QSemaphore>
#include <QThread>
#include <atomic>
#include <vector>

class EngineWorker;

class EngineWorkerScheduler : public QThread {
    Q_OBJECT
  public:
    EngineWorkerScheduler(QObject* pParent = nullptr);
    ~EngineWorkerScheduler() override;

    void stopAndWait();

    void addWorker(EngineWorker* pWorker);
    void runWorkers();
    void workerReady();

  protected:
    void run() override;

  private:
    // Indicates whether workerReady has been called since the last time
    // the audio callback called runWorkers.
    std::atomic<bool> m_bWakeScheduler;

    // Keep at most one outstanding scan request. Unlike a condition
    // notification, the semaphore retains a wake sent before the scheduler
    // begins waiting.
    void requestScan();
    std::atomic<bool> m_scanPending;
    QSemaphore m_scanSemaphore;

    // mutex protects m_workers
    QMutex m_mutex;
    // containing pointers are non-owning
    std::vector<EngineWorker*> m_workers;
    std::atomic<bool> m_bQuit;
};
