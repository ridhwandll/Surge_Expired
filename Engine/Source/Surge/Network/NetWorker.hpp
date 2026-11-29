// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Defines.hpp"
#include "Surge/Core/Vector.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace Surge
{
    // The network's one worker thread: blocking HTTP requests and DNS lookups. Started by the first job, asleep while the queue is empty.
    // A job runs on the worker and returns a completion (or nothing) that RunCompletions() calls on the main thread
    class NetWorker
    {
    public:
        using Completion = std::function<void()>;
        using Job = std::function<Completion()>;

        NetWorker() = default;
        ~NetWorker() { Shutdown(); }
        SURGE_DISABLE_COPY_AND_MOVE(NetWorker);

        void Submit(Job job);
        void RunCompletions(); // Main thread (Network::Poll), one atomic load when nothing finished
        void Shutdown();       // Drops queued jobs and completions, waits for the running job (bounded by its own timeout)

    private:
        void ThreadMain();

    private:
        std::thread mThread;
        std::mutex mMutex;
        std::condition_variable mWake;
        std::deque<Job> mJobs;
        Vector<Completion> mCompletions;
        Vector<Completion> mRunning; // Swapped with mCompletions, so completions run outside the lock
        std::atomic<bool> mHasCompletions = false;
        bool mStop = false;
    };

} // namespace Surge
