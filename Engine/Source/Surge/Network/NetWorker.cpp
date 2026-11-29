// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Network/NetWorker.hpp"
#include "Surge/Network/HttpBackend.hpp"

namespace Surge
{
    void NetWorker::Submit(Job job)
    {
        {
            std::lock_guard lock(mMutex);
            mJobs.push_back(std::move(job));
            if(!mThread.joinable())
            {
                mStop = false;
                mThread = std::thread([this]() { ThreadMain(); });
            }
        }
        mWake.notify_one();
    }

    void NetWorker::RunCompletions()
    {
        if(!mHasCompletions.load(std::memory_order_acquire))
            return;

        {
            std::lock_guard lock(mMutex);
            mRunning.swap(mCompletions);
            mHasCompletions.store(false, std::memory_order_relaxed);
        }

        // By index: a completion may submit another job (which only touches mJobs) but never runs completions itself
        for(size_t i = 0; i < mRunning.size(); i++)
            mRunning[i]();
        mRunning.clear();
    }

    void NetWorker::Shutdown()
    {
        {
            std::lock_guard lock(mMutex);
            if(!mThread.joinable())
                return;
            mStop = true;
            mJobs.clear();
        }
        mWake.notify_one();
        mThread.join();

        std::lock_guard lock(mMutex);
        mCompletions.clear();
        mHasCompletions.store(false, std::memory_order_relaxed);
    }

    void NetWorker::ThreadMain()
    {
        while(true)
        {
            Job job;
            {
                std::unique_lock lock(mMutex);
                mWake.wait(lock, [this]() { return mStop || !mJobs.empty(); });
                if(mStop)
                    break;
                job = std::move(mJobs.front());
                mJobs.pop_front();
            }

            Completion completion = job();
            if(completion)
            {
                std::lock_guard lock(mMutex);
                if(!mStop)
                {
                    mCompletions.push_back(std::move(completion));
                    mHasCompletions.store(true, std::memory_order_release);
                }
            }
        }

        HttpBackend::OnWorkerThreadExit(); // Android: detaches the thread from the JVM
    }

} // namespace Surge
