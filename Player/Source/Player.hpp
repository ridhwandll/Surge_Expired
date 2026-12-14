// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Core/Client.hpp"

#define INITIAL_WIDTH 1280
#define INITIAL_HEIGHT 720

namespace Surge
{
    class SceneManager;
    class AssetManager;

    class Player : public Surge::Client
    {
    public:
        Player() = default;
        virtual ~Player() = default;

        virtual void OnInitialize() override;
        virtual void OnUpdate() override;
        virtual void OnEvent(Event& e) override;
    private:
        void Resize(Uint width, Uint height);
        void OpenProject();
    private:
        SceneManager* mScenes = nullptr; // The game session and its scenes (Scene.Load switches them at the frame end)
        AssetManager* mAssetManager = nullptr;
        Uint mFrameCount = 0; // Counts to 10 only: startup log milestones
    };
} // namespace Surge