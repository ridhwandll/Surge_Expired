// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Player.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Core/SceneManager.hpp"
#include "Surge/Core/Input/Input.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Physics/Physics.hpp"
#include "Surge/Audio/AudioEngine.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Graphics/UISystem/UIManager.hpp"

///////////////////////////////////////////////////////////////////////////////////////////////////

/// NOTE THIS VS Project is only for builidng and copying via Editor, it will not run from the VS ///

///////////////////////////////////////////////////////////////////////////////////////////////////

namespace Surge
{
    void Player::OpenProject()
    {
        // Written by the Editor's export next to the cooked assets
        const Path projectPath = Path(mAssetManager->GetAssetsDirectory()) / Project::COOKED_FILE_NAME;

        Project openedProject;
        if(!openedProject.LoadCooked(projectPath))
            Log<Severity::Fatal>("[Player] No project at {}, export the game again", projectPath.string());
        mCurrentProject = std::move(openedProject);
        Core::GetPhysics()->ApplySettings(mCurrentProject.Physics);
        Core::GetAudioEngine()->ApplySettings(mCurrentProject.Audio);
    }

    void Player::OnInitialize()
    {
        // Android Release: Warn and up only (logcat). Windows keeps Info: its only output is the log file (no console), a few lines per scene load
#if defined(SURGE_RELEASE) && defined(SURGE_PLATFORM_ANDROID)
        SetMinLogSeverity(Severity::Warn);
#endif

        mScenes = Core::GetSceneManager();
        mAssetManager = Core::GetAssetManager();

        OpenProject();

        // One session for the app's whole life: Scene.Load switches scenes inside it, Lua modules and Storage carry on
        const glm::vec2 size = Core::GetWindow()->GetSize();
        Resize(static_cast<Uint>(size.x), static_cast<Uint>(size.y));
        mScenes->StartSession();
        mScenes->LoadScene(mCurrentProject.StartScene);
        mScenes->ApplyPendingChanges(); // The start scene now, not at the end of the first frame
        if(!mScenes->GetRuntimeScene())
            Log<Severity::Error>("[Player] Start scene {} could not be loaded, running without a scene", mCurrentProject.StartScene.Get());
        Log<Severity::Info>("[Player] Initialized, starting the frame loop");
    }

    void Player::OnUpdate()
    {
        // Alt+Enter: the PC convention for fullscreen <-> window (no-op on Android)
        if(Input::WasKeyPressed(Key::Enter) && (Input::IsKeyPressed(Key::LeftAlt) || Input::IsKeyPressed(Key::RightAlt)))
        {
            Window* window = Core::GetWindow();
            window->SetFullscreen(!window->IsFullscreen());
        }

        mScenes->Update();

        // Startup milestones for the log: frame 1 was recorded and submitted, by frame 10 the CPU has waited on the GPU's earlier frames
        if(mFrameCount < 10)
        {
            mFrameCount++;
            if(mFrameCount == 1 || mFrameCount == 10)
                Log<Severity::Info>("[Player] Frame {} done", mFrameCount);
        }
    }

    void Player::OnEvent(Event& e)
    {
        EventDispatcher dispatcher(e);
        dispatcher.Dispatch<WindowResizeEvent>([&](WindowResizeEvent& resizeEvent)
                                               {
                                                   Resize(resizeEvent.GetWidth(), resizeEvent.GetHeight());
                                               });
    }

    void Player::Resize(Uint width, Uint height)
    {
        if(width == 0 || height == 0)
            return;

        mScenes->SetViewportSize(static_cast<float>(width), static_cast<float>(height));
        const glm::vec2 windowSize = Core::GetWindow()->GetSize();
        Core::GetRenderer()->GetUIManager().SetViewportBounds(0.0f, 0.0f, windowSize.x, windowSize.y);
    }

} // namespace Surge
