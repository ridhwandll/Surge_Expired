// Copyright (c) - SurgeTechnologies - All rights reserved
#pragma once
#include "Surge/Asset/Asset.hpp"
#include "Surge/Audio/AudioTypes.hpp"
#include "Surge/Core/String.hpp"
#include "Surge/Core/Vector.hpp"

namespace Surge
{
    // An audio clip: the source file (wav/mp3/ogg/flac) exactly as cooked, played from memory by the AudioEngine.
    // Streaming sounds decode these bytes as they play; the other sounds share PCM the AudioEngine decodes once, on first use
    class Audio : public Asset
    {
    public:
        explicit Audio(Vector<Byte>&& encodedData)
            : mEncodedData(std::move(encodedData)) {}
        ~Audio() override;

        SURGE_ASSET_TYPE(AssetType::AUDIO);

        const Vector<Byte>& GetEncodedData() const { return mEncodedData; }
        bool IsDecoded() const { return !mRegisteredName.empty(); }

    private:
        Vector<Byte> mEncodedData;

        // The AudioEngine's playback cache, not the clip's data (mutable: the engine plays const clips): decoded once for the
        // non-streaming sounds, registered with miniaudio under mRegisteredName
        mutable Vector<int16_t> mDecodedFrames;
        mutable String mRegisteredName;
        mutable float mDecodedSeconds = 0.0f;

        // One-shot spam guard (AudioSettings::MaxInstancesPerClip / RepeatGuardMs): counted here, no per clip map in the engine
        mutable uint16_t mOneShotInstances = 0;
        mutable double mLastOneShotTime = -1.0e9;
        // Head of the engine's list of finished one-shot sounds of this clip (their slots hold a Ref, so it never dangles): the next shot reuses one in O(1)
        mutable uint32_t mIdleSlot = AudioHandle::INVALID_INDEX;

        friend class AudioEngine;
        friend struct AudioEngineState;
    };
}
