// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/Core/Diagnostics/Diagnostics.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/SceneManager.hpp"
#include "Surge/Core/Profiler.hpp"
#include "Surge/Core/Time/Clock.hpp"
#include "Surge/ECS/Scene.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Network/Network.hpp"
#include "Surge/Physics/Physics.hpp"
#include "Surge/ScriptEngine/ScriptEngine.hpp"
#include "Surge/Utility/Platform.hpp"

#include <algorithm>
#include <iterator>
#include <thread>

namespace Surge
{
    static_assert(sAssetTypeArray.size() < FrameCounters::MAX_ASSET_TYPES, "FrameCounters::LoadedAssets is indexed by the AssetType value");
    static constexpr float REQUEST_KEEPALIVE = 1.0f;
    static constexpr float STATUS_INTERVAL = 1.0f; // Thermal state (a binder call on Android) and CPU usage

    // "Intel(R) Core(TM) i7-10750H CPU @ 2.60GHz" -> "Intel Core i7-10750H", "AMD Ryzen 7 5800H with Radeon Graphics" -> "AMD Ryzen 7 5800H",
    // "AMD Ryzen 5 3600XT 6-Core Processor" -> "AMD Ryzen 5 3600XT"
    static String TidyCPUName(String name)
    {
        for(const char* mark : { "(R)", "(r)", "(TM)", "(tm)" })
        {
            for(size_t at = name.find(mark); at != String::npos; at = name.find(mark))
                name.erase(at, std::char_traits<char>::length(mark));
        }
        for(const char* tail : { " CPU @", " @", " with " })
        {
            if(const size_t at = name.find(tail); at != String::npos)
                name.erase(at);
        }

        // Core count words ("6-Core", "Eight-Core") and "Processor"
        for(size_t at = name.find("-Core"); at != String::npos; at = name.find("-Core"))
        {
            const size_t wordStart = name.rfind(' ', at);
            const size_t from = wordStart == String::npos ? 0 : wordStart;
            name.erase(from, at + std::char_traits<char>::length("-Core") - from);
        }
        for(size_t at = name.find(" Processor"); at != String::npos; at = name.find(" Processor"))
            name.erase(at, std::char_traits<char>::length(" Processor"));

        String result;
        result.reserve(name.size());
        for(const char c : name)
        {
            if(c != ' ' || (!result.empty() && result.back() != ' '))
                result.push_back(c);
        }
        while(!result.empty() && result.back() == ' ')
            result.pop_back();
        return result;
    }

    void Diagnostics::Initialize()
    {
        mTimings.Scopes.reserve(64);
        mTimings.Groups.reserve(16);
        mScopeSums.reserve(64);
        mCounters.GPUName = Core::GetRenderer()->GetRHI()->GetStats().GPUName;
        mCounters.CPUName = TidyCPUName(Platform::GetCPUName());
        mCounters.CPUThreads = std::max(std::thread::hardware_concurrency(), 1u);
    }

    String Diagnostics::GetInitSummary() const
    {
        return std::format("{}, {} thread(s)", mCounters.CPUName.empty() ? "unknown CPU" : mCounters.CPUName, mCounters.CPUThreads);
    }

    void Diagnostics::Shutdown()
    {
        if(mOwnsGPUTiming)
            Core::GetRenderer()->GetRHI()->SetGPUTimingEnabled(false);
        mOwnsGPUTiming = false;
        mActive = false;
    }

    void Diagnostics::Request()
    {
        mRequestTime = REQUEST_KEEPALIVE;
        if(!mActive)
            Activate();
    }

    const FrameTimings& Diagnostics::GetTimings()
    {
        Request();
        return mTimings;
    }

    void Diagnostics::Activate()
    {
        mActive = true;

        // Nothing from an earlier session: its scopes may not match the graphs anymore
        mTimings = {};
        mScopeSums.clear();
        mHistory.Offset = mHistory.Count = 0;
        ResetWindow();
        mWindowTime = WINDOW * 0.6f; // First numbers after ~0.2 s instead of a full window
        mStatusTimer = 0.0f;
        mCPUSampleTime = 0.0f;
        mLastProcessCPUSeconds = -1.0; // The first sample is only the baseline: the time while idle isn't in the window

        SetSubsystemTiming(true);

        Scope<GraphicsRHI>& rhi = Core::GetRenderer()->GetRHI();
        mLastResolvedFrame = rhi->GetGPUTimings().ResolvedFrames;
        if(mGPUTimingAllowed && SupportsGPUTiming() && !rhi->IsGPUTimingEnabled())
        {
            rhi->SetGPUTimingEnabled(true);
            mOwnsGPUTiming = true;
        }
    }

    void Diagnostics::EndFrame(float frameMilliseconds)
    {
        if(!mActive)
            return;

        SURGE_PROFILE_FUNC("Diagnostics::EndFrame");
        const float deltaTime = Core::GetClock().GetSeconds();
        mRequestTime -= deltaTime;
        if(mRequestTime <= 0.0f)
        {
            // Nobody read for a while: idle until the next Request()
            mActive = false;
            SetSubsystemTiming(false);
            if(mOwnsGPUTiming)
                Core::GetRenderer()->GetRHI()->SetGPUTimingEnabled(false);
            mOwnsGPUTiming = false;
            return;
        }

        // Frame time includes every wait, CPU work is what the CPU itself spent: GPU bound, the frame is mostly these waits
        const float frameTime = Core::GetClock().GetMilliseconds();
        const float cpuWork = std::max(frameMilliseconds - Core::GetRenderer()->GetRHI()->GetStats().CPUWaitMilliseconds, 0.0f);
        mFrameSum += frameTime;
        mFramePeak = std::max(mFramePeak, frameTime);
        mCPUWorkSum += cpuWork;
        mCPUWorkPeak = std::max(mCPUWorkPeak, cpuWork);
        mFrameSamples++;
        mTimings.LastFrameMs = frameTime;

        AccumulateGPU();
        AccumulateSubsystems();
        CaptureCounters();

        mHistory.FrameMs[mHistory.Offset] = frameTime;
        mHistory.CPUWorkMs[mHistory.Offset] = cpuWork;
        mHistory.GPUWorkMs[mHistory.Offset] = mTimings.LastGPUWorkMs;
        mHistory.ScriptMs[mHistory.Offset] = mFrameScriptMs;
        mHistory.PhysicsMs[mHistory.Offset] = mFramePhysicsMs;
        mHistory.LuaAllocKB[mHistory.Offset] = mFrameLuaAllocKB;
        mHistory.Offset = (mHistory.Offset + 1) % FrameHistory::SIZE;
        mHistory.Count = std::min(mHistory.Count + 1, FrameHistory::SIZE);

        mCPUSampleTime += deltaTime;
        mStatusTimer -= deltaTime;
        if(mStatusTimer <= 0.0f)
        {
            mStatusTimer = STATUS_INTERVAL;
            mTimings.ThermalStatus = Platform::GetThermalStatus();
            SampleCPUUsage();
            SampleStatus();
        }

        mWindowTime += deltaTime;
        if(mWindowTime >= WINDOW)
            Publish();
    }

    void Diagnostics::SampleCPUUsage()
    {
        const double cpuSeconds = Platform::GetProcessCPUSeconds();
        if(cpuSeconds >= 0.0 && mLastProcessCPUSeconds >= 0.0 && mCPUSampleTime > 0.0f)
        {
            const double usage = (cpuSeconds - mLastProcessCPUSeconds) / (static_cast<double>(mCPUSampleTime) * mCounters.CPUThreads) * 100.0;
            mTimings.CPUUsage = static_cast<float>(std::clamp(usage, 0.0, 100.0));
        }
        mLastProcessCPUSeconds = cpuSeconds;
        mCPUSampleTime = 0.0f;
    }

    void Diagnostics::AccumulateGPU()
    {
        // Results land FRAMES_IN_FLIGHT frames late and not every frame: only new ones count
        const GPUTimings& gpu = Core::GetRenderer()->GetRHI()->GetGPUTimings();
        if(!gpu.Valid || gpu.ResolvedFrames == mLastResolvedFrame)
            return;

        mLastResolvedFrame = gpu.ResolvedFrames;

        // A view opened/closed or a pass toggled: the scopes no longer line up, restart them
        Vector<DiagnosticsScope>& scopes = mTimings.Scopes;
        bool sameLayout = scopes.size() == gpu.Scopes.size();
        for(size_t i = 0; sameLayout && i < scopes.size(); i++)
            sameLayout = scopes[i].Depth == gpu.Scopes[i].Depth && scopes[i].Name == gpu.Scopes[i].Name;

        if(!sameLayout)
        {
            scopes.resize(gpu.Scopes.size());
            for(size_t i = 0; i < scopes.size(); i++)
            {
                scopes[i].Name = gpu.Scopes[i].Name;
                scopes[i].Depth = gpu.Scopes[i].Depth;
                scopes[i].AverageMs = scopes[i].MaxMs = gpu.Scopes[i].Milliseconds;
            }
            mScopeSums.assign(scopes.size(), {});
            ResetGPUWindow();
        }

        float work = 0.0f;
        for(size_t i = 0; i < scopes.size(); i++)
        {
            const float milliseconds = gpu.Scopes[i].Milliseconds;
            mScopeSums[i].Sum += milliseconds;
            mScopeSums[i].Peak = std::max(mScopeSums[i].Peak, milliseconds);
            if(gpu.Scopes[i].Depth == 0)
                work += milliseconds;
        }

        mTimings.LastGPUWorkMs = work;
        mTimings.GPUOverflowed = gpu.Overflowed;
        mGPUWorkSum += work;
        mGPUWorkPeak = std::max(mGPUWorkPeak, work);
        mGPUCommandBufferSum += gpu.FrameMilliseconds;
        mGPUDisplayWaitSum += gpu.DisplayWaitMilliseconds;
        mGPUSamples++;
    }

    void Diagnostics::SetSubsystemTiming(bool enabled)
    {
        // Totals from here on: the time and allocations while idle are not this window's
        if(ScriptEngine* scriptEngine = Core::GetScriptEngine())
        {
            scriptEngine->SetCallTiming(enabled);
            const ScriptStats stats = scriptEngine->GetStats();
            mLastScriptSeconds = stats.CallSeconds;
            mLastLuaBytes = stats.AllocatedBytes;
            mLastLuaAllocations = stats.Allocations;
        }
        if(Physics* physics = Core::GetPhysics())
        {
            physics->SetStepTiming(enabled);
            mLastPhysicsSeconds = physics->GetStats().StepSeconds;
            mLastPhysicsSteps = physics->GetStats().Steps;
            mLastPhysicsQueries = physics->GetStats().Queries;
        }
        if(Renderer* renderer = Core::GetRenderer())
        {
            renderer->SetCPUTiming(enabled);
            mLastRenderSeconds = renderer->GetEndFrameCPUSeconds();
        }
        mNetworkFrameMs = 0.0f;
    }

    void Diagnostics::AccumulateSubsystems()
    {
        mFrameScriptMs = mFramePhysicsMs = mFrameLuaAllocKB = 0.0f;
        if(ScriptEngine* scriptEngine = Core::GetScriptEngine())
        {
            const ScriptStats stats = scriptEngine->GetStats();
            mFrameScriptMs = static_cast<float>((stats.CallSeconds - mLastScriptSeconds) * 1000.0);
            mFrameLuaAllocKB = static_cast<float>(static_cast<double>(stats.AllocatedBytes - mLastLuaBytes) / 1024.0);
            mScriptSum += mFrameScriptMs;
            mScriptPeak = std::max(mScriptPeak, mFrameScriptMs);
            mLuaAllocKBSum += mFrameLuaAllocKB;
            mLuaAllocsSum += static_cast<double>(stats.Allocations - mLastLuaAllocations);
            mLastScriptSeconds = stats.CallSeconds;
            mLastLuaBytes = stats.AllocatedBytes;
            mLastLuaAllocations = stats.Allocations;

            mCounters.LuaMemoryMB = static_cast<float>(static_cast<double>(scriptEngine->GetMemoryBytes()) / (1024.0 * 1024.0));
        }

        if(Physics* physics = Core::GetPhysics())
        {
            const PhysicsStats& stats = physics->GetStats();
            mFramePhysicsMs = static_cast<float>((stats.StepSeconds - mLastPhysicsSeconds) * 1000.0);
            mPhysicsSum += mFramePhysicsMs;
            mPhysicsPeak = std::max(mPhysicsPeak, mFramePhysicsMs);
            mPhysicsStepsSum += static_cast<double>(stats.Steps - mLastPhysicsSteps);
            mPhysicsQueriesSum += static_cast<double>(stats.Queries - mLastPhysicsQueries);
            mLastPhysicsQueries = stats.Queries;
            mLastPhysicsSeconds = stats.StepSeconds;
            mLastPhysicsSteps = stats.Steps;
        }

        const double renderSeconds = Core::GetRenderer()->GetEndFrameCPUSeconds();
        const float renderMs = static_cast<float>((renderSeconds - mLastRenderSeconds) * 1000.0);
        mRenderSum += renderMs;
        mRenderPeak = std::max(mRenderPeak, renderMs);
        mLastRenderSeconds = renderSeconds;

        mNetworkSum += mNetworkFrameMs;
        mNetworkFrameMs = 0.0f;
    }

    void Diagnostics::SampleStatus()
    {
        mCounters.ProcessMemoryMB = static_cast<float>(static_cast<double>(Platform::GetProcessMemoryBytes()) / (1024.0 * 1024.0));

        if(AssetManager* assetManager = Core::GetAssetManager())
            mCounters.LoadedAssetCount = assetManager->CountLoaded(mCounters.LoadedAssets);

        if(ScriptEngine* scriptEngine = Core::GetScriptEngine())
            mCounters.ScriptModules = scriptEngine->GetLoadedModuleCount();

        Uint instances = 0;
        if(Scene* scene = Core::GetSceneManager()->GetActiveScene())
        {
            for(const auto& [entity, scripts] : scene->GetRegistry().view<ScriptComponent>().each())
            {
                for(const ScriptEntry& entry : scripts.Scripts)
                    instances += entry.IsInstantiated && entry.Instance.Env.valid() ? 1 : 0;
            }
        }
        mCounters.ScriptInstances = instances;
    }

    void Diagnostics::CaptureCounters()
    {
        Renderer* renderer = Core::GetRenderer();
        const RHIStats& rhiStats = renderer->GetRHI()->GetStats();
        const FrameBlackboard& blackBoard = renderer->GetRenderGraphBlackBoard();
        const RendererFrameCounts& counts = renderer->GetLastFrameCounts();

        mCounters.DrawCalls = rhiStats.DrawCalls;
        mCounters.Triangles = rhiStats.Triangles;
        mCounters.GPUMemoryMB = rhiStats.UsedGPUMemory;
        mCounters.GPUMemoryBudgetMB = rhiStats.TotalAllowedGPUMemory;
        mCounters.Meshes = counts.Meshes;
        mCounters.Lights = counts.Lights;
        mCounters.Sprites = counts.Sprites;
        mCounters.Texts = counts.Texts;
        mCounters.UIItems = counts.UIItems;
        mCounters.MaxLights = blackBoard.Settings.Lighting.MaxLights;
        mCounters.Particles = blackBoard.Stats.Particles.AliveParticles;
        mCounters.MaxParticles = blackBoard.Settings.Particles.MaxParticles;
        mCounters.Animators = blackBoard.Stats.Animation.Animators;

        mCounters.ScreenWidth = static_cast<Uint>(blackBoard.Camera.ScreenWidth);
        mCounters.ScreenHeight = static_cast<Uint>(blackBoard.Camera.ScreenHeight);
        const glm::uvec2 renderSize = blackBoard.GetSceneSize(mCounters.ScreenWidth, mCounters.ScreenHeight);
        mCounters.RenderWidth = renderSize.x;
        mCounters.RenderHeight = renderSize.y;
        mCounters.RenderScale = blackBoard.Settings.RenderScale;

        Scene* scene = Core::GetSceneManager()->GetActiveScene();
        mCounters.Entities = scene ? static_cast<Uint>(scene->GetRegistry().alive()) : 0;

        Network* network = Core::GetNetwork();
        const NetStats& net = network->GetStats();
        mCounters.NetRole = net.Role == NetRole::SERVER ? "server" : net.Role == NetRole::CLIENT ? "client" : "none";
        mCounters.NetPeers = net.Peers;
        mCounters.NetPingMs = net.PingMs;
        mCounters.NetKBInPerSec = net.KBInPerSec;
        mCounters.NetKBOutPerSec = net.KBOutPerSec;
        mCounters.NetHttpPending = network->GetHttp().GetPendingCount();

        Physics* physics = Core::GetPhysics();
        int activeBodies = 0;
        int totalBodies = 0;
        physics->GetDebugStats(activeBodies, totalBodies);
        mCounters.PhysicsBodies = static_cast<Uint>(totalBodies);
        mCounters.PhysicsActiveBodies = static_cast<Uint>(activeBodies);
        mCounters.PhysicsShapeCache = physics->GetShapeCacheSize();
        mCounters.PhysicsCharacters = physics->GetCharacterCount();
        mCounters.PhysicsJoints = physics->GetJointCount();
        const ClothStats cloth = physics->GetClothStats();
        mCounters.PhysicsCloths = cloth.Count;
        mCounters.PhysicsClothVertices = cloth.Vertices;
        mCounters.PhysicsClothsActive = cloth.Active;
        mCounters.PhysicsClothsFrozen = cloth.Frozen;
        mCounters.PhysicsMaxBodies = physics->GetMaxBodies();

        const AudioStats audio = Core::GetAudioEngine()->GetStats();
        mCounters.AudioSounds = audio.Sounds;
        mCounters.AudioStreamingSounds = audio.StreamingSounds;
        mCounters.AudioDecodedClips = audio.DecodedClips;
        mCounters.AudioDecodedMB = static_cast<float>(static_cast<double>(audio.DecodedBytes) / (1024.0 * 1024.0));
        mCounters.AudioBackend = audio.Backend;
        mCounters.AudioSampleRate = audio.SampleRate;
        mCounters.AudioChannels = audio.Channels;
        mCounters.AudioRunning = audio.Running;
        mCounters.AudioVoices = audio.Voices;
        mCounters.AudioMaxVoices = audio.MaxVoices;
        mCounters.AudioVirtualVoices = audio.VirtualVoices;
        mCounters.AudioOneShots = audio.OneShots;
        mCounters.AudioCachedOneShots = audio.CachedOneShots;
        mCounters.AudioStolenPerSecond = audio.StolenPerSecond;
        mCounters.AudioDroppedPerSecond = audio.DroppedPerSecond;
        mCounters.AudioMusicPlaying = audio.MusicPlaying;
    }

    void Diagnostics::Publish()
    {
        const float frameSamples = static_cast<float>(std::max(mFrameSamples, 1u));
        mTimings.FrameMs = mFrameSum / frameSamples;
        mTimings.FrameMaxMs = mFramePeak;
        mTimings.CPUWorkMs = mCPUWorkSum / frameSamples;
        mTimings.CPUWorkMaxMs = mCPUWorkPeak;
        mTimings.FPS = mTimings.FrameMs > 0.0f ? 1000.0f / mTimings.FrameMs : 0.0f;
        mTimings.ScriptMs = mScriptSum / frameSamples;
        mTimings.ScriptMaxMs = mScriptPeak;
        mTimings.LuaAllocKBPerFrame = static_cast<float>(mLuaAllocKBSum / frameSamples);
        mTimings.LuaAllocsPerFrame = static_cast<float>(mLuaAllocsSum / frameSamples);
        mTimings.PhysicsMs = mPhysicsSum / frameSamples;
        mTimings.PhysicsMaxMs = mPhysicsPeak;
        mTimings.PhysicsStepsPerFrame = static_cast<float>(mPhysicsStepsSum / frameSamples);
        mTimings.PhysicsQueriesPerFrame = static_cast<float>(mPhysicsQueriesSum / frameSamples);
        mTimings.RenderMs = mRenderSum / frameSamples;
        mTimings.RenderMaxMs = mRenderPeak;
        mTimings.NetworkMs = mNetworkSum / frameSamples;

        mTimings.GPUTiming = mGPUSamples > 0;
        const float gpuSamples = static_cast<float>(std::max(mGPUSamples, 1u));
        mTimings.GPUWorkMs = mGPUWorkSum / gpuSamples;
        mTimings.GPUWorkMaxMs = mGPUWorkPeak;
        mTimings.GPUCommandBufferMs = mGPUCommandBufferSum / gpuSamples;
        mTimings.GPUDisplayWaitMs = mGPUDisplayWaitSum / gpuSamples;
        if(!mTimings.GPUTiming)
            mTimings.LastGPUWorkMs = 0.0f;

        Vector<DiagnosticsScope>& scopes = mTimings.Scopes;
        for(size_t i = 0; mTimings.GPUTiming && i < scopes.size(); i++)
        {
            scopes[i].AverageMs = mScopeSums[i].Sum / gpuSamples;
            scopes[i].MaxMs = mScopeSums[i].Peak;
        }

        // Groups summed by name over the graphs, names assigned into the existing strings
        Vector<DiagnosticsGroup>& groups = mTimings.Groups;
        size_t groupCount = 0;
        for(const DiagnosticsScope& scope : scopes)
        {
            if(!mTimings.GPUTiming || scope.Depth != 1)
                continue;

            size_t index = 0;
            while(index < groupCount && groups[index].Name != scope.Name)
                index++;
            if(index == groupCount)
            {
                if(groupCount == groups.size())
                    groups.emplace_back();
                groups[index].Name = scope.Name;
                groups[index].AverageMs = 0.0f;
                groupCount++;
            }
            groups[index].AverageMs += scope.AverageMs;
        }
        groups.resize(groupCount);
        std::erase_if(groups, [](const DiagnosticsGroup& group) { return group.AverageMs <= 0.0f; });
        std::sort(groups.begin(), groups.end(), [](const DiagnosticsGroup& a, const DiagnosticsGroup& b) { return a.AverageMs > b.AverageMs; });

        ResetWindow();
    }

    void Diagnostics::ResetWindow()
    {
        mFrameSum = mFramePeak = 0.0f;
        mCPUWorkSum = mCPUWorkPeak = 0.0f;
        mScriptSum = mScriptPeak = 0.0f;
        mPhysicsSum = mPhysicsPeak = 0.0f;
        mRenderSum = mRenderPeak = 0.0f;
        mNetworkSum = 0.0f;
        mPhysicsStepsSum = 0.0;
        mPhysicsQueriesSum = 0.0;
        mLuaAllocKBSum = mLuaAllocsSum = 0.0;
        mFrameSamples = 0;
        mWindowTime = 0.0f;
        ResetGPUWindow();
    }

    void Diagnostics::ResetGPUWindow()
    {
        for(ScopeSum& sum : mScopeSums)
            sum = {};
        mGPUWorkSum = mGPUWorkPeak = mGPUCommandBufferSum = mGPUDisplayWaitSum = 0.0f;
        mGPUSamples = 0;
    }

    void Diagnostics::SetGPUTimingEnabled(bool enabled)
    {
        if(!SupportsGPUTiming())
            return;

        mGPUTimingAllowed = enabled;
        mOwnsGPUTiming = false; // Explicit: stays as set when measuring goes idle
        Core::GetRenderer()->GetRHI()->SetGPUTimingEnabled(enabled);

        mTimings.Scopes.clear();
        mTimings.Groups.clear();
        mTimings.GPUTiming = false;
        mScopeSums.clear();
        ResetGPUWindow();
    }

    bool Diagnostics::IsGPUTimingEnabled() const
    {
        return Core::GetRenderer()->GetRHI()->IsGPUTimingEnabled();
    }

    bool Diagnostics::SupportsGPUTiming() const
    {
        return RHISettings::GPU_TIMING && Core::GetRenderer()->GetRHI()->SupportsGPUTiming();
    }

    const char* Diagnostics::ThermalStatusToString(int status)
    {
        static constexpr const char* NAMES[] = { "None", "Light", "Moderate", "Severe", "Critical", "Emergency", "Shutdown" };
        return status >= 0 && status < static_cast<int>(std::size(NAMES)) ? NAMES[status] : "";
    }

} // namespace Surge
