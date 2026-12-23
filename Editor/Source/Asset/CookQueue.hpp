// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Scope.hpp"
#include "Asset/Cookers/AssetCooker.hpp"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace Surge
{
    enum class CookPriority : uint8_t
    {
        HIGH, // Asked for: a reimport, an import setting, an export
        LOW   // Background: freshly imported files, the freshness check of a project that opens
    };

    // The AssetDatabase's queued cooks and the threads that run them. Jobs of cookers that RunsOnWorker() go to the workers (below normal
    // priority, the tools they start too), the others wait for the main thread (RunMainJobs). A worker reaches the main thread through
    // CallOnMainThread, served by RunMainThreadCalls and by every wait of the main thread, so a main thread waiting for a job never deadlocks
    // with it. One job per asset. Main thread only, except CallOnMainThread (workers)
    class CookQueue
    {
    public:
        enum class State : uint8_t
        {
            NONE,    // No job
            QUEUED,  // Waiting for a thread
            RUNNING,
            DONE     // Waiting to be taken out (TakeDone/TakeAllDone): its Result is final
        };

        struct Job
        {
            CookContext Context;
            const AssetCooker* Cooker = nullptr;
            uint16_t FormatVersion = 0; // The cooked format's, for the freshness check
            bool CheckFirst = false;    // Cooks only when the cooked file is stale (AssetDatabase::CheckNeedsCook)
            CookPriority Priority = CookPriority::HIGH;

            // Under the queue's lock
            State JobState = State::QUEUED;
            bool Again = false; // Asked for again once it had started: its inputs may have changed after it read them, queue it again when taken out
            bool AgainCheckFirst = true;
            CookPriority AgainPriority = CookPriority::LOW;

            std::atomic<bool> Cancel = false;
            std::atomic<bool> Cooking = false; // Past its check, writing a new cooked file (status bar)
            CookResult Result;                 // Written by the thread that runs it, read once DONE
        };

        CookQueue() = default;
        ~CookQueue() { Stop(); }
        SURGE_DISABLE_COPY_AND_MOVE(CookQueue);

        void Start(Uint workerCount);
        void Stop(); // Cancels every job, waits for the running ones and joins the workers. Safe to call twice

        // Queues job, keyed by its Context.ID (its Cancel and Queue are set here). An asset with a queued job keeps it, merged: a cook beats a check,
        // HIGH beats LOW. One that already started cooks again once taken out (Job::Again)
        // @return  true when a new job was queued
        bool Add(Scope<Job> job);

        State GetState(AssetID id) const;
        bool IsEmpty() const; // No job in any state
        Uint GetJobCount() const;

        // Removes the job of an asset no thread runs yet: the caller cooks it itself. false when there is none or it started
        bool TakeQueued(AssetID id);
        // Until the asset's job is no longer running, serving the main thread calls of every worker meanwhile
        void Wait(AssetID id);
        // Cancels the asset's job (its tools are killed) and waits for it: a queued one is dropped, a running one ends DONE
        void Cancel(AssetID id);
        void CancelAll();

        // A finished job leaves the queue only through these
        Scope<Job> TakeDone(AssetID id);               // Null unless DONE
        void TakeAllDone(Vector<Scope<Job>>& outJobs); // Appends

        // Main thread, every frame
        void RunMainThreadCalls();
        void RunMainJobs(float budgetMs); // Queued main thread jobs, run to DONE until budgetMs passed (at least one)

        // fn(const Job&) for every running job past its check, under the lock: keep it short
        template<typename F>
        void ForEachCooking(F&& fn) const
        {
            std::scoped_lock lock(mMutex);
            for(const auto& [id, job] : mJobs)
            {
                if(job->JobState == State::RUNNING && job->Cooking.load(std::memory_order_relaxed))
                    fn(*job);
            }
        }

        // Worker side: runs fn on the main thread and waits for it. false (fn not run) when *cancel was set before it could run
        bool CallOnMainThread(void (*fn)(void*), void* user, const std::atomic<bool>* cancel);

    private:
        struct MainCall
        {
            void (*Fn)(void*) = nullptr;
            void* User = nullptr;
            const std::atomic<bool>* Cancel = nullptr;
            bool Ran = false;
            bool Done = false;
        };

        void WorkerLoop();
        static void Execute(Job& job);
        void RunMainThreadCalls(std::unique_lock<std::mutex>& lock);
        void WaitWhileRunning(std::unique_lock<std::mutex>& lock, AssetID id);
        void RemoveQueued(Job* job);

    private:
        mutable std::mutex mMutex;
        std::condition_variable mWorkerWake;   // A worker job was queued, or Stop
        std::condition_variable mMainWake;     // A main thread call arrived or a job finished: a waiting main thread looks again
        std::condition_variable mMainCallDone; // Workers waiting in CallOnMainThread

        std::unordered_map<AssetID, Scope<Job>> mJobs; // Every job until it is taken out
        std::deque<Job*> mWorkerQueue[2];              // QUEUED worker jobs, indexed by CookPriority
        std::deque<Job*> mMainQueue[2];                // QUEUED main thread jobs
        std::deque<MainCall*> mMainCalls;
        Vector<std::thread> mWorkers;
        bool mStop = false;
    };
}
