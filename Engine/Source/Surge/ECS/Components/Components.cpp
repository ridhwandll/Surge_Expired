// Copyright (c) - SurgeTechnologies - All rights reserved
#include "Surge/ECS/Components/Components.hpp"
#include "Surge/ECS/Components/ScriptComponent.hpp"
#include "Surge/Graphics/RenderGraph/FrameBlackboard.hpp"

namespace Surge
{
    Environnment EnvironmentComponent::ToEnvironment() const
    {
        Environnment env = {};
        env.HasEnvironment = true;
        env.Elevation = Elevation;
        env.Azimuth = Azimuth;
        env.Haze = Haze;
        env.Exposure = Exposure;
        env.SunIntensity = SunIntensity;
        env.EnableSunDisk = EnableSunDisk;
        env.SunSize = SunSize;
        env.SunGlow = SunGlow;
        env.SunLightFromSky = SunLightFromSky;
        env.StarIntensity = StarIntensity;
        env.MoonIntensity = MoonIntensity;
        env.MoonSize = MoonSize;
        env.MoonOppositeSun = MoonOppositeSun;
        env.MoonElevation = MoonElevation;
        env.MoonAzimuth = MoonAzimuth;
        env.Clouds = Clouds;
        env.CloudCoverage = CloudCoverage;
        env.CloudDensity = CloudDensity;
        env.CloudSize = CloudSize;
        env.CloudSpeed = CloudSpeed;
        env.CloudDirection = CloudDirection;
        env.Time = Time;
        env.Fog = Fog;
        env.FogDensity = FogDensity;
        env.FogHeight = FogHeight;
        env.FogHeightFalloff = FogHeightFalloff;
        env.FogStart = FogStart;
        env.FogMaxOpacity = FogMaxOpacity;
        env.FogColorFromSky = FogColorFromSky;
        env.FogColor = FogColor;
        env.FogSunGlow = FogSunGlow;
        env.AmbientFromSky = AmbientFromSky;
        env.SkyLightIntensity = SkyLightIntensity;
        env.SkyAmbient = SkyAmbient;
        env.HorizonAmbient = HorizonAmbient;
        env.GroundAmbient = GroundAmbient;
        return env;
    }

} // namespace Surge

// SurgeReflect - Component Register

// Must be in Gobal Namespace
// clang-format off

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::IDComponent)
    .AddVariable<&Surge::IDComponent::ID>("ID")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::NameComponent)
    .AddVariable<&Surge::NameComponent::Name>("Name")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::RelationshipComponent)
// (Rid) We manually serialize/deserialize this component, members are not reflected, but we still need to register the class
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::TransformComponent)
    .AddVariable<&Surge::TransformComponent::Position>("Position")
    .AddVariable<&Surge::TransformComponent::Rotation>("Rotation")
    .AddVariable<&Surge::TransformComponent::Scale>("Scale")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::SpriteRendererComponent)
    .AddVariable<&Surge::SpriteRendererComponent::Active>("Active")
    .AddVariable<&Surge::SpriteRendererComponent::Color>("Color")
    .AddVariable<&Surge::SpriteRendererComponent::Billboard>("Billboard")
    .AddVariable<&Surge::SpriteRendererComponent::TextureAsset>("Texture")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::CameraComponent)
    .AddVariable<&Surge::CameraComponent::Active>("Active")
    .AddVariable<&Surge::CameraComponent::Camera>("Camera")
    .AddVariable<&Surge::CameraComponent::Primary>("Primary")
    .AddVariable<&Surge::CameraComponent::FixedAspectRatio>("FixedAspectRatio")
    .AddVariable<&Surge::CameraComponent::FirstPersonFOV>("FirstPersonFOV")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::MeshComponent)
    .AddVariable<&Surge::MeshComponent::Active>("Active")
    .AddVariable<&Surge::MeshComponent::MeshAsset>("MeshID")
    .AddVariable<&Surge::MeshComponent::DropShadow>("DropShadow")
    .AddVariable<&Surge::MeshComponent::FirstPerson>("FirstPerson")
    .AddVariable<&Surge::MeshComponent::AffectsGI>("AffectsGI")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::LightComponent)
    .AddVariable<&Surge::LightComponent::Active>("Active")
    .AddVariable<&Surge::LightComponent::Color>("Color")
    .AddVariable<&Surge::LightComponent::Intensity>("Intensity")
    .AddVariable<&Surge::LightComponent::Radius>("Radius")
    .AddVariable<&Surge::LightComponent::Falloff>("Falloff")
    .AddVariable<&Surge::LightComponent::Type>("Type")
    .AddVariable<&Surge::LightComponent::FollowSun>("FollowSun")
    .AddVariable<&Surge::LightComponent::InnerAngle>("InnerAngle")
    .AddVariable<&Surge::LightComponent::OuterAngle>("OuterAngle")
    .AddVariable<&Surge::LightComponent::CastShadows>("CastShadows")
    .AddVariable<&Surge::LightComponent::ShadowBias>("ShadowBias")
    .AddVariable<&Surge::LightComponent::AffectsGI>("AffectsGI")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::EnvironmentComponent)
    .AddVariable<&Surge::EnvironmentComponent::Active>("Active")
    .AddVariable<&Surge::EnvironmentComponent::Elevation>("Elevation")
    .AddVariable<&Surge::EnvironmentComponent::Azimuth>("Azimuth")
    .AddVariable<&Surge::EnvironmentComponent::Haze>("Haze")
    .AddVariable<&Surge::EnvironmentComponent::Exposure>("Exposure")
    .AddVariable<&Surge::EnvironmentComponent::SunIntensity>("SunIntensity")
    .AddVariable<&Surge::EnvironmentComponent::EnableSunDisk>("EnableSunDisk")
    .AddVariable<&Surge::EnvironmentComponent::SunSize>("SunSize")
    .AddVariable<&Surge::EnvironmentComponent::SunGlow>("SunGlow")
    .AddVariable<&Surge::EnvironmentComponent::SunLightFromSky>("SunLightFromSky")
    .AddVariable<&Surge::EnvironmentComponent::StarIntensity>("StarIntensity")
    .AddVariable<&Surge::EnvironmentComponent::MoonIntensity>("MoonIntensity")
    .AddVariable<&Surge::EnvironmentComponent::MoonSize>("MoonSize")
    .AddVariable<&Surge::EnvironmentComponent::MoonOppositeSun>("MoonOppositeSun")
    .AddVariable<&Surge::EnvironmentComponent::MoonElevation>("MoonElevation")
    .AddVariable<&Surge::EnvironmentComponent::MoonAzimuth>("MoonAzimuth")
    .AddVariable<&Surge::EnvironmentComponent::Clouds>("Clouds")
    .AddVariable<&Surge::EnvironmentComponent::CloudCoverage>("CloudCoverage")
    .AddVariable<&Surge::EnvironmentComponent::CloudDensity>("CloudDensity")
    .AddVariable<&Surge::EnvironmentComponent::CloudSize>("CloudSize")
    .AddVariable<&Surge::EnvironmentComponent::CloudSpeed>("CloudSpeed")
    .AddVariable<&Surge::EnvironmentComponent::CloudDirection>("CloudDirection")
    .AddVariable<&Surge::EnvironmentComponent::Fog>("Fog")
    .AddVariable<&Surge::EnvironmentComponent::FogDensity>("FogDensity")
    .AddVariable<&Surge::EnvironmentComponent::FogHeight>("FogHeight")
    .AddVariable<&Surge::EnvironmentComponent::FogHeightFalloff>("FogHeightFalloff")
    .AddVariable<&Surge::EnvironmentComponent::FogStart>("FogStart")
    .AddVariable<&Surge::EnvironmentComponent::FogMaxOpacity>("FogMaxOpacity")
    .AddVariable<&Surge::EnvironmentComponent::FogColorFromSky>("FogColorFromSky")
    .AddVariable<&Surge::EnvironmentComponent::FogColor>("FogColor")
    .AddVariable<&Surge::EnvironmentComponent::FogSunGlow>("FogSunGlow")
    .AddVariable<&Surge::EnvironmentComponent::AmbientFromSky>("AmbientFromSky")
    .AddVariable<&Surge::EnvironmentComponent::SkyLightIntensity>("SkyLightIntensity")
    .AddVariable<&Surge::EnvironmentComponent::SkyAmbient>("SkyAmbient")
    .AddVariable<&Surge::EnvironmentComponent::HorizonAmbient>("HorizonAmbient")
    .AddVariable<&Surge::EnvironmentComponent::GroundAmbient>("GroundAmbient")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::RendererSettingsComponent)
    .AddVariable<&Surge::RendererSettingsComponent::Active>("Active")
    .AddVariable<&Surge::RendererSettingsComponent::Desktop>("Desktop")
    .AddVariable<&Surge::RendererSettingsComponent::Mobile>("Mobile")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::RigidbodyComponent)
    .AddVariable<&Surge::RigidbodyComponent::Active>("Active")
    .AddVariable<&Surge::RigidbodyComponent::Type>("Type")
    .AddVariable<&Surge::RigidbodyComponent::Layer>("Layer")
    .AddVariable<&Surge::RigidbodyComponent::Mass>("Mass")
    .AddVariable<&Surge::RigidbodyComponent::Interpolate>("Interpolate")
    .AddVariable<&Surge::RigidbodyComponent::UseGravity>("UseGravity")
    .AddVariable<&Surge::RigidbodyComponent::IsSensor>("IsSensor")
    .AddVariable<&Surge::RigidbodyComponent::ContinuousCollision>("ContinuousCollision")
    .AddVariable<&Surge::RigidbodyComponent::FreezeRotationX>("FreezeRotationX")
    .AddVariable<&Surge::RigidbodyComponent::FreezeRotationY>("FreezeRotationY")
    .AddVariable<&Surge::RigidbodyComponent::FreezeRotationZ>("FreezeRotationZ")
    .AddVariable<&Surge::RigidbodyComponent::LinearDamping>("LinearDamping")
    .AddVariable<&Surge::RigidbodyComponent::AngularDamping>("AngularDamping")
    .AddVariable<&Surge::RigidbodyComponent::Friction>("Friction")
    .AddVariable<&Surge::RigidbodyComponent::Bounciness>("Bounciness")
    .AddVariable<&Surge::RigidbodyComponent::GravityScale>("GravityScale")
    .AddVariable<&Surge::RigidbodyComponent::FreezePositionX>("FreezePositionX")
    .AddVariable<&Surge::RigidbodyComponent::FreezePositionY>("FreezePositionY")
    .AddVariable<&Surge::RigidbodyComponent::FreezePositionZ>("FreezePositionZ")
    .AddVariable<&Surge::RigidbodyComponent::AllowSleeping>("AllowSleeping")
    .AddVariable<&Surge::RigidbodyComponent::MaxLinearVelocity>("MaxLinearVelocity")
    .AddVariable<&Surge::RigidbodyComponent::MaxAngularVelocity>("MaxAngularVelocity")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::BoxColliderComponent)
    .AddVariable<&Surge::BoxColliderComponent::Active>("Active")
    .AddVariable<&Surge::BoxColliderComponent::HalfExtents>("HalfExtents")
    .AddVariable<&Surge::BoxColliderComponent::Offset>("Offset")
    .AddVariable<&Surge::BoxColliderComponent::Rotation>("Rotation")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::SphereColliderComponent)
    .AddVariable<&Surge::SphereColliderComponent::Active>("Active")
    .AddVariable<&Surge::SphereColliderComponent::Radius>("Radius")
    .AddVariable<&Surge::SphereColliderComponent::Offset>("Offset")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::CapsuleColliderComponent)
    .AddVariable<&Surge::CapsuleColliderComponent::Active>("Active")
    .AddVariable<&Surge::CapsuleColliderComponent::Height>("Height")
    .AddVariable<&Surge::CapsuleColliderComponent::Radius>("Radius")
    .AddVariable<&Surge::CapsuleColliderComponent::Offset>("Offset")
    .AddVariable<&Surge::CapsuleColliderComponent::Rotation>("Rotation")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::CylinderColliderComponent)
    .AddVariable<&Surge::CylinderColliderComponent::Active>("Active")
    .AddVariable<&Surge::CylinderColliderComponent::Height>("Height")
    .AddVariable<&Surge::CylinderColliderComponent::Radius>("Radius")
    .AddVariable<&Surge::CylinderColliderComponent::Offset>("Offset")
    .AddVariable<&Surge::CylinderColliderComponent::Rotation>("Rotation")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::ConvexColliderComponent)
    .AddVariable<&Surge::ConvexColliderComponent::Active>("Active")
    .AddVariable<&Surge::ConvexColliderComponent::LocalOffset>("LocalOffset")
    .AddVariable<&Surge::ConvexColliderComponent::LocalRotation>("LocalRotation")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::MeshColliderComponent)
    .AddVariable<&Surge::MeshColliderComponent::Active>("Active")
    .AddVariable<&Surge::MeshColliderComponent::LocalOffset>("LocalOffset")
    .AddVariable<&Surge::MeshColliderComponent::LocalRotation>("LocalRotation")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::CharacterControllerComponent)
    .AddVariable<&Surge::CharacterControllerComponent::Active>("Active")
    .AddVariable<&Surge::CharacterControllerComponent::Radius>("Radius")
    .AddVariable<&Surge::CharacterControllerComponent::Height>("Height")
    .AddVariable<&Surge::CharacterControllerComponent::Center>("Center")
    .AddVariable<&Surge::CharacterControllerComponent::Layer>("Layer")
    .AddVariable<&Surge::CharacterControllerComponent::MaxSlopeAngle>("MaxSlopeAngle")
    .AddVariable<&Surge::CharacterControllerComponent::StepHeight>("StepHeight")
    .AddVariable<&Surge::CharacterControllerComponent::StickToGround>("StickToGround")
    .AddVariable<&Surge::CharacterControllerComponent::SkinWidth>("SkinWidth")
    .AddVariable<&Surge::CharacterControllerComponent::Mass>("Mass")
    .AddVariable<&Surge::CharacterControllerComponent::PushStrength>("PushStrength")
    .AddVariable<&Surge::CharacterControllerComponent::GravityScale>("GravityScale")
    .AddVariable<&Surge::CharacterControllerComponent::Interpolate>("Interpolate")
    .AddVariable<&Surge::CharacterControllerComponent::InnerBody>("InnerBody")
SURGE_REFLECT_CLASS_REGISTER_END()

// Joints: saved by hand (SceneSourceIO "Joints", SceneFormat), only Active is reflected
SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::JointComponent)
    .AddVariable<&Surge::JointComponent::Active>("Active")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::ClothComponent)
    .AddVariable<&Surge::ClothComponent::Active>("Active")
    .AddVariable<&Surge::ClothComponent::MaterialSlot>("MaterialSlot")
    .AddVariable<&Surge::ClothComponent::PinMode>("PinMode")
    .AddVariable<&Surge::ClothComponent::PinAmount>("PinAmount")
    .AddVariable<&Surge::ClothComponent::MaxDistance>("MaxDistance")
    .AddVariable<&Surge::ClothComponent::BackStop>("BackStop")
    .AddVariable<&Surge::ClothComponent::Stretch>("Stretch")
    .AddVariable<&Surge::ClothComponent::Shear>("Shear")
    .AddVariable<&Surge::ClothComponent::Bend>("Bend")
    .AddVariable<&Surge::ClothComponent::Mass>("Mass")
    .AddVariable<&Surge::ClothComponent::Damping>("Damping")
    .AddVariable<&Surge::ClothComponent::Friction>("Friction")
    .AddVariable<&Surge::ClothComponent::GravityScale>("GravityScale")
    .AddVariable<&Surge::ClothComponent::Wind>("Wind")
    .AddVariable<&Surge::ClothComponent::Turbulence>("Turbulence")
    .AddVariable<&Surge::ClothComponent::Iterations>("Iterations")
    .AddVariable<&Surge::ClothComponent::Thickness>("Thickness")
    .AddVariable<&Surge::ClothComponent::Layer>("Layer")
    .AddVariable<&Surge::ClothComponent::PushesBodies>("PushesBodies")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::ScriptComponent)
    .AddVariable<&Surge::ScriptComponent::Active>("Active") // The script list is serialized by hand (Serializer.cpp)
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::TextComponent)
    .AddVariable<&Surge::TextComponent::Active>("Active")
    .AddVariable<&Surge::TextComponent::Text>("Text")
    .AddVariable<&Surge::TextComponent::Color>("Color")
    .AddVariable<&Surge::TextComponent::MaxWidth>("MaxWidth")
    .AddVariable<&Surge::TextComponent::LetterSpacing>("LetterSpacing")
    .AddVariable<&Surge::TextComponent::LineSpacing>("LineSpacing")
    .AddVariable<&Surge::TextComponent::Alignment>("Alignment")
    .AddVariable<&Surge::TextComponent::VerticalAlignment>("VerticalAlignment")
    .AddVariable<&Surge::TextComponent::Italic>("Italic")
    .AddVariable<&Surge::TextComponent::Billboard>("Billboard")
    .AddVariable<&Surge::TextComponent::Underline>("Underline")
    .AddVariable<&Surge::TextComponent::FontAsset>("FontAssetID")
    .AddVariable<&Surge::TextComponent::ShadowEnabled>("ShadowEnabled")
    .AddVariable<&Surge::TextComponent::ShadowOffset>("ShadowOffset")
    .AddVariable<&Surge::TextComponent::ShadowColor>("ShadowColor")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::UICanvasComponent)
    .AddVariable<&Surge::UICanvasComponent::Active>("Active")
    .AddVariable<&Surge::UICanvasComponent::ShowCanvas>("ShowCanvas")
    .AddVariable<&Surge::UICanvasComponent::Layout>("Layout")
    .AddVariable<&Surge::UICanvasComponent::SortOrder>("SortOrder")
    .AddVariable<&Surge::UICanvasComponent::ScriptAsset>("ScriptAsset")
    .AddVariable<&Surge::UICanvasComponent::IsInstantiated>("IsInstantiated")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::AudioListenerComponent)
    .AddVariable<&Surge::AudioListenerComponent::Active>("Active")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::DontDestroyOnLoadComponent)
    .AddVariable<&Surge::DontDestroyOnLoadComponent::Active>("Active")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::AudioSourceComponent)
    .AddVariable<&Surge::AudioSourceComponent::Active>("Active")
    .AddVariable<&Surge::AudioSourceComponent::AudioClip>("AudioClipAsset")
    .AddVariable<&Surge::AudioSourceComponent::Volume>("Volume")
    .AddVariable<&Surge::AudioSourceComponent::Pitch>("Pitch")
    .AddVariable<&Surge::AudioSourceComponent::Loop>("Looping")
    .AddVariable<&Surge::AudioSourceComponent::PlayOnAwake>("PlayOnAwake")
    .AddVariable<&Surge::AudioSourceComponent::IsSpatialized>("IsSpatialized")
    .AddVariable<&Surge::AudioSourceComponent::IsStreaming>("IsStreaming")
    .AddVariable<&Surge::AudioSourceComponent::MinDistance>("MinDistance")
    .AddVariable<&Surge::AudioSourceComponent::MaxDistance>("MaxDistance")
    .AddVariable<&Surge::AudioSourceComponent::Attenuation>("Attenuation")
    .AddVariable<&Surge::AudioSourceComponent::Bus>("Bus")
    .AddVariable<&Surge::AudioSourceComponent::Priority>("Priority")
    .AddVariable<&Surge::AudioSourceComponent::FadeInSeconds>("FadeInSeconds")
    .AddVariable<&Surge::AudioSourceComponent::Pan>("Pan")
SURGE_REFLECT_CLASS_REGISTER_END()


SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::ParticleSystemComponent)
    .AddVariable<&Surge::ParticleSystemComponent::Active>("Active")
    .AddVariable<&Surge::ParticleSystemComponent::Effect>("EffectAsset")
    .AddVariable<&Surge::ParticleSystemComponent::AutoPlay>("AutoPlay")
    .AddVariable<&Surge::ParticleSystemComponent::AutoDestroy>("AutoDestroy")
    .AddVariable<&Surge::ParticleSystemComponent::SimulationSpeed>("SimulationSpeed")
    .AddVariable<&Surge::ParticleSystemComponent::EmissionMultiplier>("EmissionMultiplier")
    .AddVariable<&Surge::ParticleSystemComponent::Seed>("Seed")
    .AddVariable<&Surge::ParticleSystemComponent::Culling>("Culling")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::AnimatorComponent)
    .AddVariable<&Surge::AnimatorComponent::Active>("Active")
    .AddVariable<&Surge::AnimatorComponent::Clip>("Clip")
    .AddVariable<&Surge::AnimatorComponent::PlayOnAwake>("PlayOnAwake")
    .AddVariable<&Surge::AnimatorComponent::Loop>("Loop")
    .AddVariable<&Surge::AnimatorComponent::Speed>("Speed")
    .AddVariable<&Surge::AnimatorComponent::AnimateOffscreen>("AnimateOffscreen")
    .AddVariable<&Surge::AnimatorComponent::ClipSource1>("ClipSource1")
    .AddVariable<&Surge::AnimatorComponent::ClipSource2>("ClipSource2")
    .AddVariable<&Surge::AnimatorComponent::ClipSource3>("ClipSource3")
    .AddVariable<&Surge::AnimatorComponent::ClipSource4>("ClipSource4") // Events are serialized by hand (SceneFormat, SceneSourceIO)
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::BoneAttachmentComponent)
    .AddVariable<&Surge::BoneAttachmentComponent::Active>("Active")
    .AddVariable<&Surge::BoneAttachmentComponent::Bone>("Bone")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::PrefabInstanceComponent)
    .AddVariable<&Surge::PrefabInstanceComponent::Prefab>("Prefab") // ContentHash and Overrides are serialized by hand (SceneFormat, SceneSourceIO)
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::PrefabLinkComponent)
    .AddVariable<&Surge::PrefabLinkComponent::Instance>("Instance")
    .AddVariable<&Surge::PrefabLinkComponent::Source>("Source")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::CameraFollowComponent)
    .AddVariable<&Surge::CameraFollowComponent::Active>("Active")
    .AddVariable<&Surge::CameraFollowComponent::Target>("Target")
    .AddVariable<&Surge::CameraFollowComponent::Distance>("Distance")
    .AddVariable<&Surge::CameraFollowComponent::Yaw>("Yaw")
    .AddVariable<&Surge::CameraFollowComponent::Pitch>("Pitch")
    .AddVariable<&Surge::CameraFollowComponent::MinPitch>("MinPitch")
    .AddVariable<&Surge::CameraFollowComponent::MaxPitch>("MaxPitch")
    .AddVariable<&Surge::CameraFollowComponent::PivotOffset>("PivotOffset")
    .AddVariable<&Surge::CameraFollowComponent::FramingOffset>("FramingOffset")
    .AddVariable<&Surge::CameraFollowComponent::FollowTargetYaw>("FollowTargetYaw")
    .AddVariable<&Surge::CameraFollowComponent::PositionSmoothTime>("PositionSmoothTime")
    .AddVariable<&Surge::CameraFollowComponent::RotationSmoothTime>("RotationSmoothTime")
    .AddVariable<&Surge::CameraFollowComponent::AvoidObstacles>("AvoidObstacles")
    .AddVariable<&Surge::CameraFollowComponent::CollisionRadius>("CollisionRadius")
    .AddVariable<&Surge::CameraFollowComponent::CollisionLayers>("CollisionLayers")
    .AddVariable<&Surge::CameraFollowComponent::MinDistance>("MinDistance")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::CameraPathComponent)
    .AddVariable<&Surge::CameraPathComponent::Active>("Active")
    .AddVariable<&Surge::CameraPathComponent::Closed>("Closed")
    .AddVariable<&Surge::CameraPathComponent::ShowPath>("ShowPath")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::CameraDollyComponent)
    .AddVariable<&Surge::CameraDollyComponent::Active>("Active")
    .AddVariable<&Surge::CameraDollyComponent::Path>("Path")
    .AddVariable<&Surge::CameraDollyComponent::Duration>("Duration")
    .AddVariable<&Surge::CameraDollyComponent::Easing>("Easing")
    .AddVariable<&Surge::CameraDollyComponent::PlayOnStart>("PlayOnStart")
    .AddVariable<&Surge::CameraDollyComponent::Loop>("Loop")
    .AddVariable<&Surge::CameraDollyComponent::LookMode>("LookMode")
    .AddVariable<&Surge::CameraDollyComponent::LookAt>("LookAt")
    .AddVariable<&Surge::CameraDollyComponent::LookAtOffset>("LookAtOffset")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::CameraZoneComponent)
    .AddVariable<&Surge::CameraZoneComponent::Active>("Active")
    .AddVariable<&Surge::CameraZoneComponent::Camera>("Camera")
    .AddVariable<&Surge::CameraZoneComponent::Size>("Size")
    .AddVariable<&Surge::CameraZoneComponent::BlendTime>("BlendTime")
    .AddVariable<&Surge::CameraZoneComponent::Easing>("Easing")
    .AddVariable<&Surge::CameraZoneComponent::Priority>("Priority")
    .AddVariable<&Surge::CameraZoneComponent::Activator>("Activator")
SURGE_REFLECT_CLASS_REGISTER_END()

SURGE_REFLECT_CLASS_REGISTER_BEGIN(Surge::GIVolumeComponent)
    .AddVariable<&Surge::GIVolumeComponent::Active>("Active")
    .AddVariable<&Surge::GIVolumeComponent::Size>("Size")
    .AddVariable<&Surge::GIVolumeComponent::Intensity>("Intensity")
SURGE_REFLECT_CLASS_REGISTER_END()
