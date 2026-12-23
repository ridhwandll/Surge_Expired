// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Asset/CookQueue.hpp"
#include "Asset/AssetDatabase.hpp"
#include "Surge/Utility/Platform.hpp"
#include <algorithm>
#include <chrono>

namespace Surge
{
    void CookQueue::Start(Uint workerCount)
    {
        SG_ASSERT(mWorkers.empty(), "[CookQueue] Start: the workers are running already");
        SG_ASSERT(workerCount > 0, "[CookQueue] Start: needs at least one worker");
        mStop = false;
        mWorkers.reserve(workerCount);
        for(Uint i = 0; i < workerCount; i++)
            mWorkers.emplace_back([this]() { WorkerLoop(); });
    }

    void CookQueue::Stop()
    {
        CancelAll();
        {
            std::scoped_lock lock(mMutex);
            mStop = true;
        }
        mWorkerWake.notify_all();
        for(std::thread& worker : mWorkers)
            worker.join();
        mWorkers.clear();

        std::scoped_lock lock(mMutex);
        mJobs.clear(); // DONE jobs nobody took out
    }

    bool CookQueue::Add(Scope<Job> job)
    {
        SG_ASSERT(job && job->Cooker, "[CookQueue] Add: a job needs its cooker");
        SG_ASSERT(job->Context.ID.IsValid(), "[CookQueue] Add: a job needs its asset");
        const bool onWorker = job->Cooker->RunsOnWorker();
        Job* raw = job.get();
        raw->Context.Cancel = &raw->Cancel;
        raw->Context.Queue = onWorker ? this : nullptr; // A main thread job runs its main thread calls inline

        std::unique_lock lock(mMutex);
        SG_ASSERT(!mStop, "[CookQueue] Add: the queue is stopped");
        auto it = mJobs.find(raw->Context.ID);
        if(it != mJobs.end())
        {
            Job& existing = *it->second;
            if(existing.JobState == State::QUEUED)
            {
                existing.CheckFirst = existing.CheckFirst && raw->CheckFirst;
                if(raw->Priority == CookPriority::HIGH && existing.Priority == CookPriority::LOW)
                {
                    RemoveQueued(&existing);
                    existing.Priority = CookPriority::HIGH;
                    (onWorker ? mWorkerQueue : mMainQueue)[static_cast<size_t>(CookPriority::HIGH)].push_back(&existing);
                }
            }
            else if(!existing.Again)
            {
                existing.Again = true;
                existing.AgainCheckFirst = raw->CheckFirst;
                existing.AgainPriority = raw->Priority;
            }
            else
            {
                existing.AgainCheckFirst = existing.AgainCheckFirst && raw->CheckFirst;
                if(raw->Priority == CookPriority::HIGH)
                    existing.AgainPriority = CookPriority::HIGH;
            }
            return false;
        }

        (onWorker ? mWorkerQueue : mMainQueue)[static_cast<size_t>(raw->Priority)].push_back(raw);
        mJobs.emplace(raw->Context.ID, std::move(job));
        lock.unlock();
        if(onWorker)
            mWorkerWake.notify_one();
        return true;
    }

    CookQueue::State CookQueue::GetState(AssetID id) const
    {
        std::scoped_lock lock(mMutex);
        auto it = mJobs.find(id);
        return it != mJobs.end() ? it->second->JobState : State::NONE;
    }

    bool CookQueue::IsEmpty() const
    {
        std::scoped_lock lock(mMutex);
        return mJobs.empty();
    }

    Uint CookQueue::GetJobCount() const
    {
        std::scoped_lock lock(mMutex);
        return static_cast<Uint>(mJobs.size());
    }

    bool CookQueue::TakeQueued(AssetID id)
    {
        std::scoped_lock lock(mMutex);
        auto it = mJobs.find(id);
        if(it == mJobs.end() || it->second->JobState != State::QUEUED)
            return false;

        RemoveQueued(it->second.get());
        mJobs.erase(it);
        return true;
    }

    void CookQueue::Wait(AssetID id)
    {
        std::unique_lock lock(mMutex);
        WaitWhileRunning(lock, id);
    }

    void CookQueue::Cancel(AssetID id)
    {
        std::unique_lock lock(mMutex);
        auto it = mJobs.find(id);
        if(it == mJobs.end())
            return;

        Job* job = it->second.get();
        job->Cancel.store(true);
        if(job->JobState == State::QUEUED)
        {
            RemoveQueued(job);
            mJobs.erase(it);
            return;
        }
        WaitWhileRunning(lock, id);
    }

    void CookQueue::CancelAll()
    {
        std::unique_lock lock(mMutex);
        for(auto it = mJobs.begin(); it != mJobs.end();)
        {
            it->second->Cancel.store(true);
            it = it->second->JobState == State::QUEUED ? mJobs.erase(it) : std::next(it);
        }
        for(std::deque<Job*>& queue : mWorkerQueue)
            queue.clear();
        for(std::deque<Job*>& queue : mMainQueue)
            queue.clear();

        // The running ones stop at their next check (their main thread calls are skipped, their tools killed)
        for EVER
        {
            RunMainThreadCalls(lock);
            const bool running = std::any_of(mJobs.begin(), mJobs.end(), [](const auto& entry) { return entry.second->JobState == State::RUNNING && entry.second->Cooker->RunsOnWorker(); });
            if(!running)
                return;
            mMainWake.wait(lock);
        }
    }

    Scope<CookQueue::Job> CookQueue::TakeDone(AssetID id)
    {
        std::scoped_lock lock(mMutex);
        auto it = mJobs.find(id);
        if(it == mJobs.end() || it->second->JobState != State::DONE)
            return nullptr;

        Scope<Job> job = std::move(it->second);
        mJobs.erase(it);
        return job;
    }

    void CookQueue::TakeAllDone(Vector<Scope<Job>>& outJobs)
    {
        std::scoped_lock lock(mMutex);
        for(auto it = mJobs.begin(); it != mJobs.end();)
        {
            if(it->second->JobState != State::DONE)
            {
                ++it;
                continue;
            }
            outJobs.emplace_back(std::move(it->second));
            it = mJobs.erase(it);
        }
    }

    void CookQueue::RunMainThreadCalls()
    {
        std::unique_lock lock(mMutex);
        RunMainThreadCalls(lock);
    }

    void CookQueue::RunMainThreadCalls(std::unique_lock<std::mutex>& lock)
    {
        SG_ASSERT(lock.owns_lock(), "[CookQueue] RunMainThreadCalls needs the lock");
        while(!mMainCalls.empty())
        {
            MainCall* call = mMainCalls.front();
            mMainCalls.pop_front();

            const bool cancelled = call->Cancel && call->Cancel->load();
            if(!cancelled)
            {
                // Without the lock: the call may queue cooks or wait for one (a model's textures, an override material)
                lock.unlock();
                call->Fn(call->User);
                lock.lock();
            }
            call->Ran = !cancelled;
            call->Done = true;
            mMainCallDone.notify_all();
        }
    }

    void CookQueue::RunMainJobs(float budgetMs)
    {
        const auto start = std::chrono::steady_clock::now();
        for(;;)
        {
            Job* job = nullptr;
            {
                std::scoped_lock lock(mMutex);
                std::deque<Job*>& queue = !mMainQueue[0].empty() ? mMainQueue[0] : mMainQueue[1];
                if(queue.empty())
                    return;
                job = queue.front();
                queue.pop_front();
                job->JobState = State::RUNNING;
            }

            // Only this thread takes jobs out, so job stays valid while it runs (and may load assets, which settles their own cooks)
            Execute(*job);
            {
                std::scoped_lock lock(mMutex);
                job->JobState = State::DONE;
            }

            const float elapsedMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
            if(elapsedMs >= budgetMs)
                return;
        }
    }

    bool CookQueue::CallOnMainThread(void (*fn)(void*), void* user, const std::atomic<bool>* cancel)
    {
        SG_ASSERT(fn, "[CookQueue] CallOnMainThread: no function");
        MainCall call;
        call.Fn = fn;
        call.User = user;
        call.Cancel = cancel;

        std::unique_lock lock(mMutex);
        if(cancel && cancel->load())
            return false;
        mMainCalls.push_back(&call);
        mMainWake.notify_all();
        mMainCallDone.wait(lock, [&call]() { return call.Done; });
        return call.Ran;
    }

    void CookQueue::WorkerLoop()
    {
        Platform::SetCurrentThreadBackground("Surge Cook Worker");

        std::unique_lock lock(mMutex);
        for EVER
        {
            mWorkerWake.wait(lock, [this]() { return mStop || !mWorkerQueue[0].empty() || !mWorkerQueue[1].empty(); });
            if(mStop)
                return;

            std::deque<Job*>& queue = !mWorkerQueue[0].empty() ? mWorkerQueue[0] : mWorkerQueue[1];
            Job* job = queue.front();
            queue.pop_front();
            job->JobState = State::RUNNING;

            lock.unlock();
            Execute(*job);
            lock.lock();

            job->JobState = State::DONE;
            mMainWake.notify_all();
        }
    }

    void CookQueue::Execute(Job& job)
    {
        if(job.Cancel.load())
        {
            job.Result.Cancelled = true;
            return;
        }

        if(job.CheckFirst)
        {
            uint64_t inputModTime = 0;
            if(!AssetDatabase::CheckNeedsCook(job.Context, *job.Cooker, job.FormatVersion, inputModTime))
            {
                job.Result.Success = true;
                job.Result.UpToDate = true;
                job.Result.InputModTime = inputModTime;
                return;
            }
        }

        job.Cooking.store(true, std::memory_order_relaxed);
        job.Result = AssetDatabase::RunCook(job.Context, *job.Cooker);
    }

    void CookQueue::WaitWhileRunning(std::unique_lock<std::mutex>& lock, AssetID id)
    {
        SG_ASSERT(lock.owns_lock(), "[CookQueue] WaitWhileRunning needs the lock");
        for(;;)
        {
            RunMainThreadCalls(lock);
            auto it = mJobs.find(id);
            if(it == mJobs.end() || it->second->JobState != State::RUNNING)
                return;
            // A running main thread job is further up this thread's stack: waiting for it would never end
            if(!it->second->Cooker->RunsOnWorker())
                return;
            mMainWake.wait(lock);
        }
    }

    void CookQueue::RemoveQueued(Job* job)
    {
        SG_ASSERT(job->JobState == State::QUEUED, "[CookQueue] RemoveQueued: the job is not queued");
        std::deque<Job*>& queue = (job->Cooker->RunsOnWorker() ? mWorkerQueue : mMainQueue)[static_cast<size_t>(job->Priority)];
        auto it = std::find(queue.begin(), queue.end(), job);
        SG_ASSERT(it != queue.end(), "[CookQueue] RemoveQueued: a queued job is missing from its queue");
        if(it != queue.end())
            queue.erase(it);
    }
}
