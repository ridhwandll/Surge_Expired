// Copyright (c) - SurgeTechnologies - All rights reserved
#include "MeshCooker.hpp"
#include "Surge/Core/Core.hpp"
#include "Surge/Utility/Filesystem.hpp"
#include "Surge/Graphics/Renderer/Renderer.hpp"
#include "Surge/Asset/AssetManager.hpp"
#include "Surge/Asset/Format/BinarySerialization.hpp"
#include "Surge/Asset/Format/Mesh/MeshFormat.hpp"
#include "Asset/AssetDatabase.hpp"
#include "Asset/ImportSettings.hpp"
#include "Asset/Cookers/Texture2DCooker.hpp"

#include <cgltf.h>
#include <meshoptimizer.h>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <array>
#include <cfloat>
#include <cstring>
#include <map>
#include <utility>

namespace Surge
{
    static cgltf_data* ParseGLTF(const String& filepath)
    {
        cgltf_options options = {};

        options.file.read = [](const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size, void** data) -> cgltf_result {
            Vector<Byte> buffer;
            if(!Filesystem::ReadBinaryFile(path, buffer))
                return cgltf_result_file_not_found;

            *size = buffer.size();
            *data = malloc(*size);
            if(!*data)
                return cgltf_result_out_of_memory;

            memcpy(*data, buffer.data(), *size);
            return cgltf_result_success;
            };

        options.file.release = [](const cgltf_memory_options*, const cgltf_file_options*, void* data, cgltf_size) { free(data); };

        cgltf_data* data = nullptr;
        if(cgltf_parse_file(&options, filepath.c_str(), &data) != cgltf_result_success)
        {
            Log<Severity::Error>("[MeshSerializer] Failed to parse glTF: {}", filepath);
            return nullptr;
        }
        if(cgltf_load_buffers(&options, data, filepath.c_str()) != cgltf_result_success)
        {
            Log<Severity::Error>("[MeshSerializer] Failed to load buffers: {}", filepath);
            cgltf_free(data);
            return nullptr;
        }
        return data;
    }

    // (Rid) glTF files may leave the tangents out (Khronos' DamagedHelmet does), the spec then asks the importer for them. Without this
    // the normal map multiplied a zero tangent frame: a NaN shading normal, black under Full PBR (no light, probes read as 0).
    // Per triangle UV derivatives (Lengyel) summed per vertex, Gram-Schmidt against the normal, handedness from the UV winding.
    // glTF's bitangent (cross(N, T) * w) points toward decreasing v (its UV origin is top left, the normal map's green is up): checked
    // against Sponza's authored tangents, 160102 of 160167 triangles agree. Degenerate UVs (or none) get any frame perpendicular to the
    // normal, so the shading normal is always a valid unit vector
    static void GenerateTangents(MeshSpecification& spec, const Submesh& submesh, size_t firstTriangle)
    {
        Vertex* vertices = spec.Vertices.data() + submesh.BaseVertex;
        Vector<glm::vec3> bitangents(submesh.VertexCount, glm::vec3(0.0f)); // dPosition / dv summed, only its side of the normal is used
        for(Uint i = 0; i < submesh.VertexCount; i++)
            vertices[i].Tangent = glm::vec3(0.0f);

        for(size_t t = firstTriangle; t < spec.Indices.size(); t++)
        {
            const Index& tri = spec.Indices[t];
            if(tri.V1 >= submesh.VertexCount || tri.V2 >= submesh.VertexCount || tri.V3 >= submesh.VertexCount)
                continue;

            const Vertex& a = vertices[tri.V1];
            const glm::vec3 e1 = vertices[tri.V2].Position - a.Position;
            const glm::vec3 e2 = vertices[tri.V3].Position - a.Position;
            const glm::vec2 d1 = vertices[tri.V2].TexCoord - a.TexCoord;
            const glm::vec2 d2 = vertices[tri.V3].TexCoord - a.TexCoord;
            const float determinant = d1.x * d2.y - d2.x * d1.y;
            if(std::abs(determinant) < 1e-12f)
                continue;

            // Weighted by the triangle's UV area like its normal is by its area: the sums need no per triangle normalize
            const float sign = determinant > 0.0f ? 1.0f : -1.0f;
            const glm::vec3 tangent = (e1 * d2.y - e2 * d1.y) * sign;
            const glm::vec3 bitangent = (e2 * d1.x - e1 * d2.x) * sign;
            for(const Uint v : { tri.V1, tri.V2, tri.V3 })
            {
                vertices[v].Tangent += tangent;
                bitangents[v] += bitangent;
            }
        }

        for(Uint i = 0; i < submesh.VertexCount; i++)
        {
            Vertex& v = vertices[i];
            glm::vec3 tangent = v.Tangent - v.Normal * glm::dot(v.Normal, v.Tangent);
            float length = glm::length(tangent);
            if(length < 1e-8f)
            {
                // Any axis not parallel to the normal
                tangent = glm::cross(std::abs(v.Normal.y) < 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f), v.Normal);
                length = glm::length(tangent);
            }
            v.Tangent = tangent / length;
            const float handedness = glm::dot(glm::cross(v.Normal, v.Tangent), bitangents[i]) > 0.0f ? -1.0f : 1.0f; // Toward -v
            v.Bitangent = glm::cross(v.Normal, v.Tangent) * handedness;
        }
    }

    // Reads one triangle primitive (vertices in its own space) at the end of outSpec and returns its submesh
    static Submesh& AppendPrimitive(cgltf_data* data, const cgltf_mesh& mesh, const cgltf_primitive& prim, MeshSpecification& outSpec, Uint& vertexCount, Uint& indexCount)
    {
        SG_ASSERT(prim.type == cgltf_primitive_type_triangles, "Only triangle primitives supported");

        cgltf_accessor* posAccessor = nullptr;
        cgltf_accessor* normalAccessor = nullptr;
        cgltf_accessor* tangentAccessor = nullptr;
        cgltf_accessor* texcoordAccessor = nullptr;
        cgltf_accessor* colorAccessor = nullptr;

        for(size_t a = 0; a < prim.attributes_count; a++)
        {
            cgltf_attribute& attr = prim.attributes[a];
            switch(attr.type)
            {
                case cgltf_attribute_type_position: posAccessor = attr.data; break;
                case cgltf_attribute_type_normal: normalAccessor = attr.data; break;
                case cgltf_attribute_type_tangent: tangentAccessor = attr.data; break;
                case cgltf_attribute_type_color:
                    if(attr.index == 0) colorAccessor = attr.data;
                    break;
                case cgltf_attribute_type_texcoord:
                    if(attr.index == 0) texcoordAccessor = attr.data;
                    break;
                default:
                    break;
            }
        }

        SG_ASSERT(posAccessor, "Mesh primitive requires positions");

        // (Rid) glTF allows both of these to be missing (Khronos' Fox has neither): no indices = a plain triangle list (vertex i is index i),
        // no normals = the spec asks for flat normals, computed below from the triangles once the indices are known
        if(!normalAccessor)
            tangentAccessor = nullptr; // The spec: tangents must be ignored when the normals are generated
        const auto ReadIndex = [&prim](size_t i) { return prim.indices ? static_cast<Uint>(cgltf_accessor_read_index(prim.indices, i)) : static_cast<Uint>(i); };

        Submesh& submesh = outSpec.Submeshes.emplace_back();
        submesh.BaseVertex = vertexCount;
        submesh.BaseIndex = indexCount;
        submesh.VertexCount = (Uint)posAccessor->count;
        submesh.IndexCount = (Uint)(prim.indices ? prim.indices->count : posAccessor->count);
        submesh.MaterialIndex = prim.material ? (Uint)(prim.material - data->materials) : 0;
        submesh.MeshName = mesh.name ? mesh.name : "Unnamed";
        submesh.BoundingBox.Reset();

        SG_ASSERT(submesh.IndexCount % 3 == 0, "Index count must be a multiple of 3");

        for(size_t i = 0; i < posAccessor->count; i++)
        {
            outSpec.Vertices.emplace_back();
            Vertex& v = outSpec.Vertices.back();

            cgltf_accessor_read_float(posAccessor, i, &v.Position.x, 3);
            if(normalAccessor)
                cgltf_accessor_read_float(normalAccessor, i, &v.Normal.x, 3);
            else
                v.Normal = glm::vec3(0.0f); // Accumulated from the faces below

            if(tangentAccessor)
            {
                float t[4];
                cgltf_accessor_read_float(tangentAccessor, i, t, 4);
                v.Tangent = { t[0], t[1], t[2] };
                v.Bitangent = glm::cross(v.Normal, v.Tangent) * t[3];
            }

            if(texcoordAccessor)
                cgltf_accessor_read_float(texcoordAccessor, i, &v.TexCoord.x, 2);

            submesh.BoundingBox.Min = glm::min(v.Position, submesh.BoundingBox.Min);
            submesh.BoundingBox.Max = glm::max(v.Position, submesh.BoundingBox.Max);
        }

        // Primitives without colors read as white next to ones with them
        if(colorAccessor || !outSpec.VertexColors.empty())
        {
            outSpec.VertexColors.resize(outSpec.Vertices.size(), 255);
            for(size_t i = 0; colorAccessor && i < std::min(posAccessor->count, colorAccessor->count); i++)
            {
                float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
                cgltf_accessor_read_float(colorAccessor, i, color, 4);
                outSpec.VertexColors[submesh.BaseVertex + i] = static_cast<uint8_t>(glm::clamp(color[0], 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        }

        const size_t firstTriangle = outSpec.Indices.size();
        for(size_t i = 0; i + 2 < submesh.IndexCount; i += 3)
            outSpec.Indices.push_back({ ReadIndex(i), ReadIndex(i + 1), ReadIndex(i + 2) });

        if(!normalAccessor)
        {
            // Area weighted face normals summed per vertex: flat on a triangle list (no vertex is shared), smooth where indices share one
            Vertex* vertices = outSpec.Vertices.data() + submesh.BaseVertex;
            for(size_t t = firstTriangle; t < outSpec.Indices.size(); t++)
            {
                const Index& tri = outSpec.Indices[t];
                if(tri.V1 >= submesh.VertexCount || tri.V2 >= submesh.VertexCount || tri.V3 >= submesh.VertexCount)
                    continue; // Out of range indices are the file's problem, OptimizeMesh/validation deal with them; never write past the submesh
                const glm::vec3 faceNormal = glm::cross(vertices[tri.V2].Position - vertices[tri.V1].Position, vertices[tri.V3].Position - vertices[tri.V1].Position);
                vertices[tri.V1].Normal += faceNormal;
                vertices[tri.V2].Normal += faceNormal;
                vertices[tri.V3].Normal += faceNormal;
            }
            for(Uint i = 0; i < submesh.VertexCount; i++)
            {
                const float length = glm::length(vertices[i].Normal);
                vertices[i].Normal = length > 1e-12f ? vertices[i].Normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
            }
        }

        if(!tangentAccessor)
            GenerateTangents(outSpec, submesh, firstTriangle);

        vertexCount += submesh.VertexCount;
        indexCount += submesh.IndexCount;
        return submesh;
    }

    static MeshSpecification ExtractGeometry(cgltf_data* data, MeshSpecification& outSpec)
    {
        Vector<Uint> meshSubmeshStart(data->meshes_count);
        Uint totalSubmeshes = 0;
        for(size_t i = 0; i < data->meshes_count; i++)
        {
            meshSubmeshStart[i] = totalSubmeshes;
            totalSubmeshes += (Uint)data->meshes[i].primitives_count;
        }
        outSpec.Submeshes.reserve(totalSubmeshes);

        Uint vertexCount = 0;
        Uint indexCount = 0;

        for(size_t m = 0; m < data->meshes_count; m++)
        {
            cgltf_mesh& mesh = data->meshes[m];
            for(size_t p = 0; p < mesh.primitives_count; p++)
                AppendPrimitive(data, mesh, mesh.primitives[p], outSpec, vertexCount, indexCount);
        }

        for(size_t n = 0; n < data->nodes_count; n++)
        {
            cgltf_node& node = data->nodes[n];
            if(!node.mesh)
                continue;

            float worldMat[16];
            cgltf_node_transform_world(&node, worldMat);
            glm::mat4 worldTransform = glm::make_mat4(worldMat);

            float localMat[16];
            cgltf_node_transform_local(&node, localMat);
            glm::mat4 localTransform = glm::make_mat4(localMat);

            size_t meshIdx = node.mesh - data->meshes;
            Uint startSubmesh = meshSubmeshStart[meshIdx];

            for(size_t p = 0; p < node.mesh->primitives_count; p++)
            {
                Submesh& submesh = outSpec.Submeshes[startSubmesh + p];
                submesh.NodeName = node.name ? node.name : "Unnamed";
                submesh.Transform = worldTransform;
                submesh.LocalTransform = localTransform;
            }
        }

        return outSpec;
    }

    //////////////////////////////////////////////////////////////////////////
    // Animation: skeleton, skin weights and clips
    //////////////////////////////////////////////////////////////////////////

    struct SkeletonBuild
    {
        Vector<int> NodeToJoint;          // glTF node -> skeleton node, -1 = not part of it
        Vector<Vector<Uint>> SkinPalette; // glTF skin -> palette entry of each of its joints
        Vector<int> RigidPalette;         // glTF node -> palette entry its unskinned geometry hangs from, -1 = none
    };

    static JointPose ReadRestPose(const cgltf_node& node)
    {
        JointPose pose;
        if(node.has_matrix)
        {
            // TRS out of the matrix by hand: column lengths are the scale, a mirrored basis flips one axis
            const glm::mat4 m = glm::make_mat4(node.matrix);
            glm::vec3 scale(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
            if(glm::determinant(glm::mat3(m)) < 0.0f)
                scale.x = -scale.x;
            const glm::vec3 divisor = glm::mix(scale, glm::vec3(1.0f), glm::lessThan(glm::abs(scale), glm::vec3(1e-8f))); // Degenerate axes
            const glm::quat rotation = glm::normalize(glm::quat_cast(glm::mat3(glm::vec3(m[0]) / divisor.x, glm::vec3(m[1]) / divisor.y, glm::vec3(m[2]) / divisor.z)));
            pose.Translation = glm::vec3(m[3]);
            pose.Rotation = glm::vec4(rotation.x, rotation.y, rotation.z, rotation.w);
            pose.Scale = scale;
            return pose;
        }

        if(node.has_translation)
            pose.Translation = glm::vec3(node.translation[0], node.translation[1], node.translation[2]);
        if(node.has_rotation)
            pose.Rotation = glm::vec4(node.rotation[0], node.rotation[1], node.rotation[2], node.rotation[3]);
        if(node.has_scale)
            pose.Scale = glm::vec3(node.scale[0], node.scale[1], node.scale[2]);
        return pose;
    }

    static bool IsAnimatedPath(cgltf_animation_path_type path)
    {
        return path == cgltf_animation_path_type_translation || path == cgltf_animation_path_type_rotation || path == cgltf_animation_path_type_scale;
    }

    // Nodes that matter (skin joints, nodes with geometry, animated nodes and all their ancestors) in parents first order, plus the palette.
    // False when the file has nothing animated: the mesh is cooked static as before
    static bool BuildSkeleton(cgltf_data* data, MeshSpecification& spec, SkeletonBuild& build, const String& sourcePath)
    {
        bool hasAnimatedNode = false;
        for(size_t a = 0; a < data->animations_count && !hasAnimatedNode; a++)
        {
            for(size_t c = 0; c < data->animations[a].channels_count; c++)
            {
                const cgltf_animation_channel& channel = data->animations[a].channels[c];
                if(channel.target_node && IsAnimatedPath(channel.target_path))
                {
                    hasAnimatedNode = true;
                    break;
                }
            }
        }

        if(data->skins_count == 0 && !hasAnimatedNode)
            return false;

        const size_t nodeCount = data->nodes_count;
        const auto indexOf = [data](const cgltf_node* node) -> size_t { return static_cast<size_t>(node - data->nodes); };

        Vector<bool> needed(nodeCount, false);
        for(size_t s = 0; s < data->skins_count; s++)
        {
            for(size_t j = 0; j < data->skins[s].joints_count; j++)
                needed[indexOf(data->skins[s].joints[j])] = true;
        }
        for(size_t n = 0; n < nodeCount; n++)
        {
            if(data->nodes[n].mesh)
                needed[n] = true;
        }
        for(size_t a = 0; a < data->animations_count; a++)
        {
            for(size_t c = 0; c < data->animations[a].channels_count; c++)
            {
                if(const cgltf_animation_channel& channel = data->animations[a].channels[c]; channel.target_node && IsAnimatedPath(channel.target_path))
                    needed[indexOf(channel.target_node)] = true;
            }
        }
        for(size_t n = 0; n < nodeCount; n++)
        {
            if(!needed[n])
                continue;
            for(const cgltf_node* parent = data->nodes[n].parent; parent; parent = parent->parent)
                needed[indexOf(parent)] = true;
        }

        // Depth first from the roots: a parent always gets its index before its children
        Skeleton& outSkeleton = spec.Skeleton_;
        build.NodeToJoint.assign(nodeCount, -1);
        Vector<const cgltf_node*> stack;
        for(size_t n = nodeCount; n-- > 0;)
        {
            if(!data->nodes[n].parent)
                stack.push_back(&data->nodes[n]);
        }

        while(!stack.empty())
        {
            const cgltf_node* node = stack.back();
            stack.pop_back();

            const size_t index = indexOf(node);
            if(!needed[index])
                continue;

            build.NodeToJoint[index] = static_cast<int>(outSkeleton.Parents.size());
            outSkeleton.NodeNames.push_back(node->name ? node->name : std::format("Node{}", index));
            outSkeleton.Parents.push_back(node->parent ? build.NodeToJoint[indexOf(node->parent)] : -1);
            outSkeleton.RestPose.push_back(ReadRestPose(*node));

            for(size_t c = node->children_count; c-- > 0;)
                stack.push_back(node->children[c]);
        }

        if(outSkeleton.Parents.size() > UINT16_MAX)
        {
            Log<Severity::Warn>("[MeshCooker] '{}' has too many nodes to animate ({}), cooked static", sourcePath, outSkeleton.Parents.size());
            spec.Skeleton_ = {};
            return false;
        }

        const auto addEntry = [&outSkeleton](Uint joint, const glm::mat4& inverseBind) -> int {
            for(Uint e = 0; e < outSkeleton.GetPaletteSize(); e++)
            {
                if(outSkeleton.PaletteNodes[e] == joint && outSkeleton.InverseBind[e] == inverseBind)
                    return static_cast<int>(e);
            }
            if(outSkeleton.GetPaletteSize() >= Skeleton::MAX_PALETTE_SIZE)
                return -1;

            AABB bounds;
            bounds.Reset();
            outSkeleton.PaletteNodes.push_back(joint);
            outSkeleton.InverseBind.push_back(inverseBind);
            outSkeleton.PaletteBounds.push_back(bounds);
            return static_cast<int>(outSkeleton.GetPaletteSize() - 1);
        };

        bool paletteFull = false;
        build.SkinPalette.resize(data->skins_count);
        for(size_t s = 0; s < data->skins_count; s++)
        {
            const cgltf_skin& skin = data->skins[s];
            for(size_t j = 0; j < skin.joints_count; j++)
            {
                glm::mat4 inverseBind(1.0f);
                if(skin.inverse_bind_matrices)
                    cgltf_accessor_read_float(skin.inverse_bind_matrices, j, glm::value_ptr(inverseBind), 16);

                const int entry = addEntry(static_cast<Uint>(build.NodeToJoint[indexOf(skin.joints[j])]), inverseBind);
                if(entry < 0)
                    paletteFull = true;
                build.SkinPalette[s].push_back(entry < 0 ? 0u : static_cast<Uint>(entry));
            }
        }

        build.RigidPalette.assign(nodeCount, -1);
        for(size_t n = 0; n < nodeCount; n++)
        {
            if(!data->nodes[n].mesh || data->nodes[n].skin)
                continue;
            build.RigidPalette[n] = addEntry(static_cast<Uint>(build.NodeToJoint[n]), glm::mat4(1.0f));
            if(build.RigidPalette[n] < 0)
                paletteFull = true;
        }

        if(paletteFull)
        {
            Log<Severity::Warn>("[MeshCooker] '{}' needs more than {} joints, cooked static", sourcePath, Skeleton::MAX_PALETTE_SIZE);
            spec.Skeleton_ = {};
            return false;
        }
        return true;
    }

    // 4 weights -> unorm8 that add up to exactly 255 (the largest takes the rounding error)
    static VertexSkin PackSkin(const Uint entries[4], const float weights[4])
    {
        float sum = 0.0f;
        for(int i = 0; i < 4; i++)
            sum += glm::max(weights[i], 0.0f);

        int quantized[4] = { 255, 0, 0, 0 };
        if(sum > 1e-6f)
        {
            int total = 0;
            int largest = 0;
            for(int i = 0; i < 4; i++)
            {
                quantized[i] = static_cast<int>(glm::round(glm::max(weights[i], 0.0f) / sum * 255.0f));
                total += quantized[i];
                if(quantized[i] > quantized[largest])
                    largest = i;
            }
            quantized[largest] += 255 - total;
        }

        VertexSkin skin = { 0, 0 };
        for(int i = 0; i < 4; i++)
        {
            const Uint entry = quantized[i] > 0 ? entries[i] : 0u;
            skin.Joints |= (entry & 0xFFu) << (i * 8);
            skin.Weights |= static_cast<Uint>(glm::clamp(quantized[i], 0, 255)) << (i * 8);
        }
        return skin;
    }

    // Every vertex is skinned: JOINTS_0/WEIGHTS_0 for skinned nodes, one palette entry with full weight for rigid ones.
    // Skinned geometry is in model space already (Transform = identity), rigid geometry keeps its node transform for the static users
    // (picking, colliders: both see the rest pose)
    static void ExtractSkinnedGeometry(cgltf_data* data, MeshSpecification& outSpec, const SkeletonBuild& build)
    {
        Skeleton& skeleton = outSpec.Skeleton_;
        Uint vertexCount = 0;
        Uint indexCount = 0;
        for(size_t n = 0; n < data->nodes_count; n++)
        {
            const cgltf_node& node = data->nodes[n];
            if(!node.mesh)
                continue;

            float worldMat[16];
            cgltf_node_transform_world(&node, worldMat);
            float localMat[16];
            cgltf_node_transform_local(&node, localMat);

            const size_t skinIndex = node.skin ? static_cast<size_t>(node.skin - data->skins) : 0;
            for(size_t p = 0; p < node.mesh->primitives_count; p++)
            {
                const cgltf_primitive& prim = node.mesh->primitives[p];
                Submesh& submesh = AppendPrimitive(data, *node.mesh, prim, outSpec, vertexCount, indexCount);
                submesh.NodeName = node.name ? node.name : "Unnamed";
                submesh.Transform = node.skin ? glm::mat4(1.0f) : glm::make_mat4(worldMat);
                submesh.LocalTransform = node.skin ? glm::mat4(1.0f) : glm::make_mat4(localMat);

                cgltf_accessor* jointsAccessor = nullptr;
                cgltf_accessor* weightsAccessor = nullptr;
                for(size_t a = 0; a < prim.attributes_count; a++)
                {
                    if(prim.attributes[a].index != 0)
                        continue; // JOINTS_1/WEIGHTS_1 (more than 4 influences) are dropped
                    if(prim.attributes[a].type == cgltf_attribute_type_joints)
                        jointsAccessor = prim.attributes[a].data;
                    if(prim.attributes[a].type == cgltf_attribute_type_weights)
                        weightsAccessor = prim.attributes[a].data;
                }

                const bool skinned = node.skin && jointsAccessor && weightsAccessor;
                const Vector<Uint>* skinPalette = skinned ? &build.SkinPalette[skinIndex] : nullptr;
                const Uint rigidEntry = build.RigidPalette[n] >= 0 ? static_cast<Uint>(build.RigidPalette[n]) : 0u;

                for(Uint v = 0; v < submesh.VertexCount; v++)
                {
                    Uint entries[4] = { rigidEntry, 0, 0, 0 };
                    float weights[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
                    if(skinned)
                    {
                        cgltf_uint joints[4] = { 0, 0, 0, 0 };
                        cgltf_accessor_read_uint(jointsAccessor, v, joints, 4);
                        cgltf_accessor_read_float(weightsAccessor, v, weights, 4);
                        for(int i = 0; i < 4; i++)
                        {
                            const bool valid = joints[i] < skinPalette->size();
                            entries[i] = valid ? (*skinPalette)[joints[i]] : 0u;
                            if(!valid)
                                weights[i] = 0.0f;
                        }
                    }

                    const VertexSkin skin = PackSkin(entries, weights);
                    outSpec.Skin.push_back(skin);

                    // Bounds of what every palette entry moves, the runtime turns them into the skinned bounds
                    const glm::vec3& position = outSpec.Vertices[submesh.BaseVertex + v].Position;
                    for(Uint i = 0; i < 4; i++)
                    {
                        if(((skin.Weights >> (i * 8)) & 0xFFu) == 0)
                            continue;
                        AABB& bounds = skeleton.PaletteBounds[(skin.Joints >> (i * 8)) & 0xFFu];
                        bounds.Min = glm::min(bounds.Min, position);
                        bounds.Max = glm::max(bounds.Max, position);
                    }
                }
            }
        }
    }

    // One glTF sampler evaluated at t (STEP, LINEAR, CUBICSPLINE), rotations as (x, y, z, w) quaternions
    static glm::vec4 EvaluateSampler(const Vector<float>& times, const Vector<glm::vec4>& values, cgltf_interpolation_type interpolation, bool rotation, float t)
    {
        const bool cubic = interpolation == cgltf_interpolation_type_cubic_spline;
        const size_t keyCount = times.size();
        const auto value = [&](size_t key) { return values[cubic ? key * 3 + 1 : key]; };
        if(keyCount == 1 || t <= times.front())
            return value(0);
        if(t >= times.back())
            return value(keyCount - 1);

        const size_t i = static_cast<size_t>(std::upper_bound(times.begin(), times.end(), t) - times.begin()) - 1;
        const float dt = times[i + 1] - times[i];
        const float u = dt > 0.0f ? (t - times[i]) / dt : 0.0f;

        if(interpolation == cgltf_interpolation_type_step)
            return value(i);

        if(cubic)
        {
            const float u2 = u * u, u3 = u2 * u;
            const glm::vec4 result = (2.0f * u3 - 3.0f * u2 + 1.0f) * value(i) + (u3 - 2.0f * u2 + u) * dt * values[i * 3 + 2] +
                                     (-2.0f * u3 + 3.0f * u2) * value(i + 1) + (u3 - u2) * dt * values[(i + 1) * 3];
            return rotation ? glm::normalize(result) : result;
        }

        if(rotation)
        {
            const glm::vec4 a = value(i), b = value(i + 1);
            const glm::quat q = glm::slerp(glm::quat(a.w, a.x, a.y, a.z), glm::quat(b.w, b.x, b.y, b.z), u);
            return glm::vec4(q.x, q.y, q.z, q.w);
        }
        return glm::mix(value(i), value(i + 1), u);
    }

    // Resampled at AnimationClip::DEFAULT_SAMPLE_RATE, a track that never changes keeps one key
    static void ExtractClips(cgltf_data* data, MeshSpecification& spec, const SkeletonBuild& build)
    {
        const float rate = AnimationClip::DEFAULT_SAMPLE_RATE;
        for(size_t a = 0; a < data->animations_count; a++)
        {
            const cgltf_animation& animation = data->animations[a];

            float start = FLT_MAX, end = -FLT_MAX;
            for(size_t c = 0; c < animation.channels_count; c++)
            {
                const cgltf_animation_channel& channel = animation.channels[c];
                if(!channel.target_node || !IsAnimatedPath(channel.target_path) || !channel.sampler || channel.sampler->input->count == 0)
                    continue;

                float first = 0.0f, last = 0.0f;
                cgltf_accessor_read_float(channel.sampler->input, 0, &first, 1);
                cgltf_accessor_read_float(channel.sampler->input, channel.sampler->input->count - 1, &last, 1);
                start = std::min(start, first);
                end = std::max(end, last);
            }
            if(start > end)
                continue; // Nothing this engine animates (morph target weights only)

            AnimationClip clip;
            clip.Name = animation.name ? animation.name : std::format("Clip{}", a);
            clip.SampleRate = rate;
            clip.Duration = end - start;
            clip.FrameCount = static_cast<Uint>(std::ceil(clip.Duration * rate - 1e-3f)) + 1;

            Vector<float> times;
            Vector<glm::vec4> values;
            Vector<glm::vec4> samples(clip.FrameCount);
            for(size_t c = 0; c < animation.channels_count; c++)
            {
                const cgltf_animation_channel& channel = animation.channels[c];
                if(!channel.target_node || !IsAnimatedPath(channel.target_path) || !channel.sampler || channel.sampler->input->count == 0)
                    continue;

                const cgltf_animation_sampler& sampler = *channel.sampler;
                const bool rotation = channel.target_path == cgltf_animation_path_type_rotation;
                const int components = rotation ? 4 : 3;
                const bool cubic = sampler.interpolation == cgltf_interpolation_type_cubic_spline;

                times.resize(sampler.input->count);
                for(size_t k = 0; k < times.size(); k++)
                    cgltf_accessor_read_float(sampler.input, k, &times[k], 1);

                values.assign(sampler.output->count, glm::vec4(0.0f));
                for(size_t k = 0; k < values.size(); k++)
                    cgltf_accessor_read_float(sampler.output, k, glm::value_ptr(values[k]), components);
                if(values.size() < times.size() * (cubic ? 3 : 1))
                    continue; // Malformed sampler

                bool constant = true;
                for(Uint k = 0; k < clip.FrameCount; k++)
                {
                    const float t = start + std::min(static_cast<float>(k) / rate, clip.Duration);
                    samples[k] = EvaluateSampler(times, values, sampler.interpolation, rotation, t);
                    const float difference = rotation ? glm::min(glm::length(samples[k] - samples[0]), glm::length(samples[k] + samples[0]))
                                                      : glm::length(samples[k] - samples[0]);
                    if(difference >= 1e-5f)
                        constant = false;
                }

                AnimationTrack track = {};
                track.Node = static_cast<uint16_t>(build.NodeToJoint[static_cast<size_t>(channel.target_node - data->nodes)]);
                track.KeyCount = constant ? 1 : clip.FrameCount;
                switch(channel.target_path)
                {
                    case cgltf_animation_path_type_translation:
                        track.Path = AnimationPath::TRANSLATION;
                        track.FirstKey = static_cast<Uint>(clip.Translations.size());
                        for(Uint k = 0; k < track.KeyCount; k++) clip.Translations.push_back(glm::vec3(samples[k]));
                        break;
                    case cgltf_animation_path_type_rotation:
                        track.Path = AnimationPath::ROTATION;
                        track.FirstKey = static_cast<Uint>(clip.Rotations.size());
                        for(Uint k = 0; k < track.KeyCount; k++) clip.Rotations.push_back(samples[k]);
                        break;
                    default:
                        track.Path = AnimationPath::SCALE;
                        track.FirstKey = static_cast<Uint>(clip.Scales.size());
                        for(Uint k = 0; k < track.KeyCount; k++) clip.Scales.push_back(glm::vec3(samples[k]));
                        break;
                }
                clip.Tracks.push_back(track);
            }

            if(!clip.Tracks.empty())
                spec.Clips.push_back(std::move(clip));
        }
    }

    static const char* GetImageExtension(const Byte* bytes, size_t size)
    {
        if(size >= 8 && memcmp(bytes, "\x89PNG", 4) == 0)
            return ".png";
        if(size >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF)
            return ".jpg";
        return nullptr;
    }

    // Leaves an identical file untouched: its write time is an input of the texture's cooked file, rewriting it would re-cook the texture
    static bool WriteFileIfChanged(const Path& path, const Byte* bytes, size_t size)
    {
        Vector<Byte> existing;
        if(Filesystem::Exists(path) && Filesystem::ReadBinaryFile(path, existing) && existing.size() == size && memcmp(existing.data(), bytes, size) == 0)
            return true;

        return Filesystem::WriteBinaryFile(path, bytes, size);
    }

    // Embedded images (.glb buffer views, base64 data URIs) have no source file the texture pipeline could cook, so they are written next to
    // the mesh as "<Mesh>_Textures/Image<N>_<Usage>.png|jpg" and imported like any other texture. The usage suffix picks the color space
    // (Texture2DCooker::IsLinearColorSpace reads the file name). Returns the absolute path, empty on failure
    static Path ExtractEmbeddedImage(const Path& meshPath, cgltf_data* data, cgltf_image* image, const char* usage)
    {
        const Uint imageIndex = static_cast<Uint>(cgltf_image_index(data, image));
        const Byte* bytes = nullptr;
        size_t size = 0;
        void* decoded = nullptr;

        if(image->buffer_view)
        {
            bytes = cgltf_buffer_view_data(image->buffer_view);
            size = image->buffer_view->size;
        }
        else // data:image/png;base64,...
        {
            const char* comma = strchr(image->uri, ',');
            if(!comma || !strstr(image->uri, ";base64"))
            {
                Log<Severity::Warn>("[MeshCooker] Image {} of '{}' has an unsupported data URI, skipped", imageIndex, meshPath.string());
                return {};
            }

            const char* base64 = comma + 1;
            const size_t length = strlen(base64);
            size_t padding = 0;
            while(padding < 2 && padding < length && base64[length - 1 - padding] == '=')
                padding++;

            size = length / 4 * 3;
            size = size > padding ? size - padding : 0;
            cgltf_options options = {};
            if(size == 0 || cgltf_load_buffer_base64(&options, size, base64, &decoded) != cgltf_result_success)
            {
                Log<Severity::Warn>("[MeshCooker] Image {} of '{}' has a malformed data URI, skipped", imageIndex, meshPath.string());
                return {};
            }
            bytes = static_cast<const Byte*>(decoded);
        }

        Path imagePath;
        const char* extension = bytes ? GetImageExtension(bytes, size) : nullptr;
        if(extension)
        {
            const Path directory = Filesystem::GetParentPath(meshPath) / (Filesystem::GetFilenameWithoutExt(meshPath) + "_Textures");
            imagePath = directory / std::format("Image{}_{}{}", imageIndex, usage, extension);

            Filesystem::CreateOrEnsureDirectories(directory);
            if(!Filesystem::Exists(directory) || !WriteFileIfChanged(imagePath, bytes, size))
            {
                Log<Severity::Error>("[MeshCooker] Failed to write the embedded image '{}'", imagePath.string());
                imagePath.clear();
            }
        }
        else
            Log<Severity::Warn>("[MeshCooker] Image {} of '{}' is not a PNG or JPEG ({}), skipped", imageIndex, meshPath.string(), image->mime_type ? image->mime_type : "unknown type");

        free(decoded); // (Rid IMPORTANT) cgltf's default allocator is malloc Look here if someone ever implements a custom allocator that doesn't use malloc/free
        return imagePath;
    }

    // (Rid) glTF says what an image is for, its file name may not (Sponza's are numbers): a data map (normal, metallic-roughness) whose name
    // reads as a color texture to Texture2DCooker::IsLinearColorSpace gets LINEAR in its .import before it is cooked. Read as sRGB, a flat
    // normal (0.5) decodes to 0.21: every normal tilts ~40 degrees the same way. The user's own choice (SRGB/LINEAR) is kept, and so is an image
    // the file also uses as a color (base color, emission). The .import is an input of the texture's freshness: a cooked one re-cooks on load
    static void MarkLinearDataImage(const Path& absTexturePath)
    {
        if(Texture2DCooker::IsLinearColorSpace(absTexturePath.string()))
            return;
        ImportSettings settings = ImportSettings::Load(absTexturePath);
        if(settings.TextureColorSpace != ImportSettings::ColorSpace::AUTO)
            return;
        settings.TextureColorSpace = ImportSettings::ColorSpace::LINEAR;
        if(ImportSettings::Save(absTexturePath, settings))
            Log<Severity::Info>("[MeshCooker] '{}' is a data map (normal or metallic-roughness): imported as linear", absTexturePath.filename().string());
    }

    // The material block of the shader as a new Material has it: what the worker builds the glTF materials' properties from. Snapshot on the
    // main thread (Material::Create makes GPU resources, the Editor may recompile the shader)
    struct MaterialLayout
    {
        ShaderBuffer Block;
        Vector<Byte> Defaults;
    };

    // A texture slot waiting for its texture's AssetID: registering it is main thread work (ImportTextures)
    struct PendingTexture
    {
        Uint Material = 0;
        const char* Slot = nullptr; // In the shader: AlbedoMap, RoughnessMetallicMap, NormalMap, EmissionMap
        String RelativePath;        // To the Assets folder
        Path AbsolutePath;
        bool MarkLinear = false;    // A data map whose file name reads as color (MarkLinearDataImage)
        AssetID Texture = AssetID(AssetID::INVALID);
    };

    template<typename T>
    static void SetProperty(MaterialBinary::Data& material, const ShaderBuffer& block, const char* name, const T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>, "[MeshCooker] SetProperty: only trivially copyable values");
        const ShaderBufferMember* member = block.GetMember(name);
        SG_ASSERT(member, "[MeshCooker] '{}' is not a member of the material block", name);
        if(!member || sizeof(T) > member->Size || member->MemoryOffset + sizeof(T) > material.Properties.size())
            return;
        std::memcpy(material.Properties.data() + member->MemoryOffset, &value, sizeof(T));
    }

    // (Rid) What a BLEND material is really drawn with. Blender exports BLEND for every material whose Alpha socket is wired to a texture, brick
    // walls included, and an FBX import wires all of them (Bistro: 205 of 206 materials). Translucent surfaces write no depth and cast no shadow,
    // so the texture's alpha decides instead of the file's word: all opaque = SOLID (looks the same as blended), holes with thin soft edges
    // = CUTOUT, anything else is meant to be see-through. Expects a base color factor without transparency
    static SurfaceType ClassifyBlendTexture(const Path& absTexturePath)
    {
        constexpr Byte HOLE_ALPHA = 26;   // Below 10%
        constexpr Byte SOLID_ALPHA = 250; // Above 98%: not visibly blended
        constexpr float MAX_SOFT = 0.1f;  // Share of half transparent texels (antialiased edges) a cutout may have

        const TextureSpecification image = Texture2DCooker::LoadFromSource(absTexturePath.string());
        if(!image.Content)
            return SurfaceType::TRANSLUCENT; // Unreadable: as the file says

        const Byte* texels = static_cast<const Byte*>(image.Content);
        const size_t count = static_cast<size_t>(image.Width) * image.Height;
        size_t holes = 0, opaque = 0;
        Byte highest = 0;
        for(size_t i = 0; i < count; i++)
        {
            const Byte alpha = texels[i * 4 + 3];
            holes += alpha < HOLE_ALPHA;
            opaque += alpha >= SOLID_ALPHA;
            highest = std::max(highest, alpha);
        }
        Texture2DCooker::FreeLoadedSource(image);

        if(opaque == count || highest == 0) // Zero everywhere is an unused channel: nobody ships an invisible material
            return SurfaceType::SOLID;

        // Fewer holes than soft texels is a window in a solid texture (a car's atlas), not a leaf's edge
        const size_t soft = count - holes - opaque;
        return holes > soft && opaque > 0 && static_cast<float>(soft) <= static_cast<float>(count) * MAX_SOFT ? SurfaceType::CUTOUT : SurfaceType::TRANSLUCENT;
    }

    // Worker side: the glTF materials as cooked data, the properties laid out like Material::Set does. Texture slots are left to the main
    // thread (ImportTextures), the Use* switches to ApplyTextures once it is known which textures could be imported
    static void ExtractMaterials(const CookContext& context, cgltf_data* data, const MaterialLayout& layout, Vector<MaterialBinary::Data>& outMaterials,
                                 Vector<PendingTexture>& outTextures)
    {
        const String absPath = context.SourcePath.generic_string();

        // Images a material reads as color: never switched to linear even when another one uses them as data
        Vector<const cgltf_image*> colorImages;
        for(size_t i = 0; i < data->materials_count; i++)
        {
            const cgltf_material& mat = data->materials[i];
            for(const cgltf_texture* texture : { mat.pbr_metallic_roughness.base_color_texture.texture, mat.emissive_texture.texture })
            {
                if(texture && texture->image)
                    colorImages.push_back(texture->image);
            }
        }

        // Returns the image's path, empty when the slot stays without a texture
        auto AddTexture = [&](Uint materialIndex, const cgltf_texture_view& texView, const char* slot, const char* usage) -> Path {
            if(!texView.texture || !texView.texture->image)
                return {};

            cgltf_image* image = texView.texture->image;
            Path absTexturePath;
            if(image->buffer_view || (image->uri && strncmp(image->uri, "data:", 5) == 0))
                absTexturePath = ExtractEmbeddedImage(absPath, data, image, usage); // Files of this model only: safe on the worker
            else if(image->uri)
            {
                String uri = image->uri;
                uri.resize(cgltf_decode_uri(uri.data())); // "My%20Texture.png" -> "My Texture.png"
                absTexturePath = (Filesystem::GetParentPath(absPath) / uri).lexically_normal();
            }

            if(absTexturePath.empty())
                return {};

            const Path relTexturePath = absTexturePath.lexically_relative(context.AssetsDirectory);
            if(relTexturePath.empty() || *relTexturePath.begin() == "..")
            {
                Log<Severity::Warn>("[Mesh] Texture '{}' is outside the assets directory, skipping.", absTexturePath.string());
                return {};
            }

            const bool dataMap = strcmp(usage, "Normal") == 0 || strcmp(usage, "MetallicRoughness") == 0;
            PendingTexture& texture = outTextures.emplace_back();
            texture.Material = materialIndex;
            texture.Slot = slot;
            texture.RelativePath = relTexturePath.generic_string();
            texture.AbsolutePath = absTexturePath;
            // Extracted images carry their usage in their name already
            texture.MarkLinear = dataMap && image->uri && !image->buffer_view && strncmp(image->uri, "data:", 5) != 0 &&
                                 std::find(colorImages.begin(), colorImages.end(), image) == colorImages.end();
            return absTexturePath;
        };

        // Several materials share an image: each is decoded once
        std::map<Path, SurfaceType> blendTextures;
        std::array<Uint, 3> blendSurfaces = {}; // BLEND materials per SurfaceType they ended up with

        outMaterials.resize(data->materials_count);
        for(size_t i = 0; i < data->materials_count; i++)
        {
            if(context.IsCancelled()) // Cook drops the result
                return;

            const cgltf_material& mat = data->materials[i];
            const Uint materialIndex = static_cast<Uint>(i);
            MaterialBinary::Data& material = outMaterials[i];
            material.Name = mat.name ? mat.name : "Unnamed";
            material.Properties = layout.Defaults;
            material.DoubleSided = mat.double_sided;
            if (mat.alpha_mode == cgltf_alpha_mode_opaque)
                material.Surface = SurfaceType::SOLID;
            else if(mat.alpha_mode == cgltf_alpha_mode_mask)
            {
                material.Surface = SurfaceType::CUTOUT;
                SetProperty(material, layout.Block, "AlphaCutoff", mat.alpha_cutoff);
            }

            Path baseColorPath;
            if(mat.has_pbr_metallic_roughness)
            {
                const auto& pbr = mat.pbr_metallic_roughness;
                SetProperty(material, layout.Block, "Opacity", pbr.base_color_factor[3]);
                SetProperty(material, layout.Block, "Albedo", glm::vec3(pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2]));
                SetProperty(material, layout.Block, "Roughness", pbr.roughness_factor);
                SetProperty(material, layout.Block, "Metallic", pbr.metallic_factor);
                SetProperty(material, layout.Block, "Reflectance", 0.5f);
                baseColorPath = AddTexture(materialIndex, pbr.base_color_texture, "AlbedoMap", "BaseColor");
                AddTexture(materialIndex, pbr.metallic_roughness_texture, "RoughnessMetallicMap", "MetallicRoughness");

                // ORM packing (occlusion in the metallic-roughness image's red channel): Full PBR reads it as material AO. A separate
                // occlusion image is not imported, it would cost a texture slot on every material
                const cgltf_texture* occlusion = mat.occlusion_texture.texture;
                const cgltf_texture* packed = pbr.metallic_roughness_texture.texture;
                if(occlusion && packed && occlusion->image && occlusion->image == packed->image)
                    SetProperty(material, layout.Block, "OcclusionStrength", mat.occlusion_texture.scale);
            }
            if(mat.alpha_mode == cgltf_alpha_mode_blend)
            {
                const float opacity = mat.has_pbr_metallic_roughness ? mat.pbr_metallic_roughness.base_color_factor[3] : 1.0f;
                if(opacity < 0.99f)
                    material.Surface = SurfaceType::TRANSLUCENT;
                else if(baseColorPath.empty())
                    material.Surface = SurfaceType::SOLID;
                else
                {
                    const auto [known, isNew] = blendTextures.try_emplace(baseColorPath, SurfaceType::TRANSLUCENT);
                    if(isNew)
                        known->second = ClassifyBlendTexture(baseColorPath);
                    material.Surface = known->second;
                }
                blendSurfaces[static_cast<size_t>(material.Surface)]++;
            }
            AddTexture(materialIndex, mat.normal_texture, "NormalMap", "Normal");
            SetProperty(material, layout.Block, "UseNormalMap", 0);

            SetProperty(material, layout.Block, "Emission", glm::vec3(mat.emissive_factor[0], mat.emissive_factor[1], mat.emissive_factor[2]));
            const float emissiveStrength = mat.has_emissive_strength ? mat.emissive_strength.emissive_strength : 1.0f;
            SetProperty(material, layout.Block, "EmissionIntensity", emissiveStrength);
            AddTexture(materialIndex, mat.emissive_texture, "EmissionMap", "Emission");
        }

        const auto [solid, cutout, translucent] = blendSurfaces;
        if(solid + cutout > 0)
            Log<Severity::Info>("[MeshCooker] '{}': of {} blended materials {} are solid, {} cutout and {} translucent by their opacity", absPath,
                                solid + cutout + translucent, solid, cutout, translucent);
    }

    // Main thread: the registry. Every texture gets its ID; a new one is imported (and queued for a background cook by Import), a known one
    // gets a freshness check queued (its .import may have just changed), so the textures cook on the workers while the model is not drawn yet
    static void ImportTextures(Vector<PendingTexture>& textures)
    {
        AssetDatabase& database = AssetDatabase::Get();
        const AssetManager* assetManager = database.GetAssetManager();
        bool importedTextures = false;
        for(PendingTexture& texture : textures)
        {
            if(texture.MarkLinear)
                MarkLinearDataImage(texture.AbsolutePath);

            const bool known = assetManager->GetIDFromPath(texture.RelativePath).IsValid();
            texture.Texture = database.Import(texture.RelativePath, AssetType::TEXTURE2D, false);
            if(!texture.Texture.IsValid())
                continue;
            if(known)
                database.CookAsync(texture.Texture, CookPriority::LOW, true);
            importedTextures |= !known;
        }

        // The mesh binary references the textures by ID, which must survive an Editor restart
        if(importedTextures)
            database.SaveRegistry();
    }

    // Worker side: the imported textures go into their slots and switch their maps on (a texture that could not be imported leaves the map off)
    static void ApplyTextures(const Vector<PendingTexture>& textures, const ShaderBuffer& block, Vector<MaterialBinary::Data>& materials)
    {
        for(const PendingTexture& texture : textures)
        {
            SG_ASSERT(texture.Material < materials.size(), "[MeshCooker] A texture of a material that doesn't exist");
            if(!texture.Texture.IsValid() || texture.Material >= materials.size())
                continue;

            MaterialBinary::Data& material = materials[texture.Material];
            auto slot = std::find_if(material.Textures.begin(), material.Textures.end(), [&texture](const MaterialBinary::Data::TextureSlot& s) { return s.Name == texture.Slot; });
            if(slot == material.Textures.end())
                material.Textures.emplace_back(texture.Slot, texture.Texture);
            else
                slot->Texture = texture.Texture;

            if(strcmp(texture.Slot, "AlbedoMap") == 0)
                SetProperty(material, block, "UseAlbedoMap", 1);
            else if(strcmp(texture.Slot, "RoughnessMetallicMap") == 0)
            {
                SetProperty(material, block, "UseRoughnessMap", 1);
                SetProperty(material, block, "UseMetallicMap", 1);
            }
            else if(strcmp(texture.Slot, "NormalMap") == 0)
                SetProperty(material, block, "UseNormalMap", 1);
            else if(strcmp(texture.Slot, "EmissionMap") == 0)
                SetProperty(material, block, "UseEmissionMap", 1);
        }
    }

    static void FreeGLTF(cgltf_data* data)
    {
        cgltf_free(data);
    }

    static const float* PositionOf(const Vertex& v) { return &v.Position.x; }
    static const float* PositionOf(const SkinnedVertex& v) { return &v.Base.Position.x; }

    struct ColoredVertex // Every stream of a vertex, only while the mesh is optimized
    {
        SkinnedVertex Base;
        Uint Color;
    };
    static const float* PositionOf(const ColoredVertex& v) { return PositionOf(v.Base); }

    template <typename V>
    static void OptimizeSubmeshes(Vector<Submesh>& submeshes, Vector<Index>& allIndices, V* allVertices)
    {
        for(Submesh& sm : submeshes)
        {
            if(sm.IndexCount == 0 || sm.VertexCount == 0)
                continue;

            Uint* indices = reinterpret_cast<Uint*>(allIndices.data()) + sm.BaseIndex;
            V* vertices = allVertices + sm.BaseVertex;

            Vector<Uint> remap(sm.VertexCount);
            size_t uniqueVerts = meshopt_generateVertexRemap(remap.data(), indices, sm.IndexCount, vertices, sm.VertexCount, sizeof(V));

            if (sm.VertexCount != uniqueVerts)
                Log<Severity::Warn>("[MeshCooker] Old Vertex Count: {} | New Vertex Count: {}", sm.VertexCount, uniqueVerts);

            meshopt_remapIndexBuffer(indices, indices, sm.IndexCount, remap.data());
            meshopt_remapVertexBuffer(vertices, vertices, sm.VertexCount, sizeof(V), remap.data());
            meshopt_optimizeVertexCache(indices, indices, sm.IndexCount, uniqueVerts);
            meshopt_optimizeOverdraw(indices, indices, sm.IndexCount, PositionOf(vertices[0]), uniqueVerts, sizeof(V), 1.05f);
            meshopt_optimizeVertexFetch(vertices, indices, sm.IndexCount, vertices, uniqueVerts, sizeof(V));

            sm.VertexCount = uniqueVerts;
        }
    }

    static void OptimizeMesh(MeshSpecification& spec)
    {
        // Vertex colors: two vertices that only differ in how freely they move must not merge either
        if(!spec.VertexColors.empty())
        {
            const bool skinned = !spec.Skin.empty();
            Vector<ColoredVertex> vertices(spec.Vertices.size());
            for(size_t i = 0; i < vertices.size(); i++)
                vertices[i] = { { spec.Vertices[i], skinned ? spec.Skin[i] : VertexSkin {} }, spec.VertexColors[i] };

            OptimizeSubmeshes(spec.Submeshes, spec.Indices, vertices.data());

            for(size_t i = 0; i < vertices.size(); i++)
            {
                spec.Vertices[i] = vertices[i].Base.Base;
                spec.VertexColors[i] = static_cast<uint8_t>(vertices[i].Color);
                if(skinned)
                    spec.Skin[i] = vertices[i].Base.Skin;
            }
            return;
        }

        if(spec.Skin.empty())
        {
            OptimizeSubmeshes(spec.Submeshes, spec.Indices, spec.Vertices.data());
            return;
        }

        // The skin influences are part of a vertex's identity: two vertices only merge when their weights match too
        Vector<SkinnedVertex> vertices(spec.Vertices.size());
        for(size_t i = 0; i < vertices.size(); i++)
            vertices[i] = { spec.Vertices[i], spec.Skin[i] };

        OptimizeSubmeshes(spec.Submeshes, spec.Indices, vertices.data());

        for(size_t i = 0; i < vertices.size(); i++)
        {
            spec.Vertices[i] = vertices[i].Base;
            spec.Skin[i] = vertices[i].Skin;
        }
    }

    // (Rid) Occlusion proxy for OcclusionBuffer: every static submesh in model space, welded by position (UV/normal seams would stop the
    // simplifier at every seam), then simplified within 1% of the model's size with its open borders locked, so the proxy stays on the
    // surface instead of shrinking or bulging past it. Dense results (foliage, clutter) make poor occluders and cost raster time: dropped.
    // Only solid submeshes hide what is behind them, surfaces holds what every slot is drawn with (overrides included)
    static void BuildOccluder(MeshSpecification& spec, const Vector<SurfaceType>& surfaces)
    {
        constexpr size_t MAX_OCCLUDER_TRIANGLES = 1024;
        constexpr float MAX_ERROR = 0.01f;
        if(!spec.Skin.empty() || spec.Indices.empty())
            return;

        Vector<glm::vec3> positions;
        Vector<uint32_t> indices;
        positions.reserve(spec.Vertices.size());
        indices.reserve(spec.Indices.size() * 3);
        Vector<Uint> slots;
        for(const Submesh& sm : spec.Submeshes)
        {
            if(sm.MaterialIndex >= surfaces.size() || surfaces[sm.MaterialIndex] != SurfaceType::SOLID)
                continue;
            if(std::find(slots.begin(), slots.end(), sm.MaterialIndex) == slots.end())
                slots.push_back(sm.MaterialIndex);

            const uint32_t base = static_cast<uint32_t>(positions.size());
            for(Uint v = 0; v < sm.VertexCount; v++)
                positions.push_back(glm::vec3(sm.Transform * glm::vec4(spec.Vertices[sm.BaseVertex + v].Position, 1.0f)));
            const Uint firstTriangle = sm.BaseIndex / 3;
            for(Uint t = firstTriangle; t < firstTriangle + sm.IndexCount / 3 && t < spec.Indices.size(); t++)
            {
                const Index& index = spec.Indices[t];
                if(index.V1 >= sm.VertexCount || index.V2 >= sm.VertexCount || index.V3 >= sm.VertexCount)
                    continue;
                indices.insert(indices.end(), { base + index.V1, base + index.V2, base + index.V3 });
            }
        }
        if(indices.empty())
            return;

        Vector<uint32_t> remap(positions.size());
        const size_t uniqueCount = meshopt_generateVertexRemap(remap.data(), indices.data(), indices.size(), positions.data(), positions.size(), sizeof(glm::vec3));
        meshopt_remapIndexBuffer(indices.data(), indices.data(), indices.size(), remap.data());
        meshopt_remapVertexBuffer(positions.data(), positions.data(), positions.size(), sizeof(glm::vec3), remap.data());
        positions.resize(uniqueCount);

        const size_t target = std::min(indices.size(), MAX_OCCLUDER_TRIANGLES * 3);
        Vector<uint32_t> simplified(indices.size());
        float resultError = 0.0f;
        simplified.resize(meshopt_simplify(simplified.data(), indices.data(), indices.size(), &positions[0].x, positions.size(), sizeof(glm::vec3), target, MAX_ERROR, meshopt_SimplifyLockBorder, &resultError));
        if(simplified.empty() || simplified.size() > MAX_OCCLUDER_TRIANGLES * 3)
            return;

        // Keep only the positions the proxy still uses
        Vector<uint32_t> compact(positions.size());
        const size_t usedCount = meshopt_optimizeVertexFetchRemap(compact.data(), simplified.data(), simplified.size(), positions.size());
        meshopt_remapIndexBuffer(simplified.data(), simplified.data(), simplified.size(), compact.data());
        spec.OccluderPositions.resize(usedCount);
        meshopt_remapVertexBuffer(spec.OccluderPositions.data(), positions.data(), positions.size(), sizeof(glm::vec3), compact.data());
        spec.OccluderIndices = std::move(simplified);
        spec.OccluderMaterials = std::move(slots);
    }

    // (Rid) Real-time GI trace proxy (GIScene): every static submesh in model space whatever its surface (the tracer lets light through cutout and
    // translucent materials at runtime, by what the slot is drawn with then). Simplified per material slot, so every triangle keeps its slot, with
    // the open borders locked: door and window openings stay where they are, the seams between slots stay closed. Within 1% of a slot's size, at
    // most MAX_DEVIATION. A model still over budget is simplified harder instead of dropped (every mesh has to block light): borders may move and
    // loose parts too small for the probes to notice go. Never past MAX_DEVIATION though: a percentage of a whole street is meters, its walls
    // let light through (Bistro: 18% of the rays). A ray's cost hardly follows the triangle count, so a large level stays over budget
    static void BuildGIProxy(MeshSpecification& spec)
    {
        constexpr size_t MAX_GI_TRIANGLES = 16384;
        constexpr size_t HARD_LIMIT = 512 * 1024; // Past it accuracy gives way: a model in centimeters, or far too dense
        constexpr float MAX_DEVIATION = 0.05f;    // Meters (glTF's unit)
        constexpr float MAX_LOOSE_PART = 0.3f;    // Meters
        struct Pass
        {
            float MaxError; // Share of the slot's size
            size_t Enough;  // Triangles the pass has to get down to, else the next one runs
            bool Capped;    // MaxError ends at MAX_DEVIATION
            bool Loose;     // Moves open borders, drops loose parts
        };
        constexpr std::array<Pass, 3> PASSES = { Pass { 0.01f, MAX_GI_TRIANGLES, true, false }, Pass { 0.04f, HARD_LIMIT, true, true }, Pass { 0.04f, SIZE_MAX, false, true } };
        if(!spec.Skin.empty() || spec.Indices.empty())
            return;

        // Welded triangles of each slot, model space
        struct SlotGeometry
        {
            Uint Slot = 0;
            Vector<glm::vec3> Positions;
            Vector<uint32_t> Indices;
        };
        Vector<SlotGeometry> slots;
        size_t totalTriangles = 0;
        for(const Submesh& sm : spec.Submeshes)
        {
            if(sm.MaterialIndex > UINT16_MAX)
                continue;
            auto it = std::find_if(slots.begin(), slots.end(), [&sm](const SlotGeometry& g) { return g.Slot == sm.MaterialIndex; });
            SlotGeometry& geometry = it != slots.end() ? *it : slots.emplace_back(SlotGeometry { sm.MaterialIndex, {}, {} });

            const uint32_t base = static_cast<uint32_t>(geometry.Positions.size());
            for(Uint v = 0; v < sm.VertexCount && sm.BaseVertex + v < spec.Vertices.size(); v++)
                geometry.Positions.push_back(glm::vec3(sm.Transform * glm::vec4(spec.Vertices[sm.BaseVertex + v].Position, 1.0f)));
            const Uint firstTriangle = sm.BaseIndex / 3;
            for(Uint t = firstTriangle; t < firstTriangle + sm.IndexCount / 3 && t < spec.Indices.size(); t++)
            {
                const Index& index = spec.Indices[t];
                if(base + index.V1 >= geometry.Positions.size() || base + index.V2 >= geometry.Positions.size() || base + index.V3 >= geometry.Positions.size())
                    continue;
                geometry.Indices.insert(geometry.Indices.end(), { base + index.V1, base + index.V2, base + index.V3 });
                totalTriangles++;
            }
        }
        if(totalTriangles == 0)
            return;

        for(SlotGeometry& geometry : slots)
        {
            if(geometry.Indices.empty())
                continue;
            Vector<uint32_t> remap(geometry.Positions.size());
            const size_t uniqueCount = meshopt_generateVertexRemap(remap.data(), geometry.Indices.data(), geometry.Indices.size(), geometry.Positions.data(), geometry.Positions.size(), sizeof(glm::vec3));
            meshopt_remapIndexBuffer(geometry.Indices.data(), geometry.Indices.data(), geometry.Indices.size(), remap.data());
            meshopt_remapVertexBuffer(geometry.Positions.data(), geometry.Positions.data(), geometry.Positions.size(), sizeof(glm::vec3), remap.data());
            geometry.Positions.resize(uniqueCount);
        }

        glm::vec3 modelMin(FLT_MAX);
        glm::vec3 modelMax(-FLT_MAX);
        for(const SlotGeometry& geometry : slots)
        {
            for(const glm::vec3& position : geometry.Positions)
            {
                modelMin = glm::min(modelMin, position);
                modelMax = glm::max(modelMax, position);
            }
        }
        const glm::vec3 modelSize = modelMax - modelMin;
        const float loosePart = std::min(MAX_LOOSE_PART, std::max({ modelSize.x, modelSize.y, modelSize.z }) * 0.02f);

        // Each slot keeps its share of the budget
        const double budgetScale = std::min(1.0, static_cast<double>(MAX_GI_TRIANGLES) / static_cast<double>(totalTriangles));
        Vector<Vector<uint32_t>> simplified(slots.size());
        for(const Pass& pass : PASSES)
        {
            size_t resultTriangles = 0;
            for(size_t i = 0; i < slots.size(); i++)
            {
                const SlotGeometry& geometry = slots[i];
                Vector<uint32_t>& result = simplified[i];
                result.clear();
                if(geometry.Indices.empty())
                    continue;

                const float* positions = &geometry.Positions[0].x;
                const size_t positionCount = geometry.Positions.size();
                const float slotSize = std::max(meshopt_simplifyScale(positions, positionCount, sizeof(glm::vec3)), 1e-6f);
                const float maxError = pass.Capped ? std::min(pass.MaxError, MAX_DEVIATION / slotSize) : pass.MaxError;
                const unsigned int options = pass.Loose ? meshopt_SimplifyPrune : meshopt_SimplifyLockBorder;
                const size_t target = std::max<size_t>(3, static_cast<size_t>(static_cast<double>(geometry.Indices.size() / 3) * budgetScale) * 3);
                result.resize(geometry.Indices.size());
                result.resize(meshopt_simplify(result.data(), geometry.Indices.data(), geometry.Indices.size(), positions, positionCount, sizeof(glm::vec3), target, maxError, options, nullptr));
                if(pass.Loose && !result.empty())
                {
                    Vector<uint32_t> pruned(result.size());
                    pruned.resize(meshopt_simplifyPrune(pruned.data(), result.data(), result.size(), positions, positionCount, sizeof(glm::vec3), loosePart / slotSize));
                    result = std::move(pruned);
                }
                resultTriangles += result.size() / 3;
            }
            if(!pass.Capped)
                Log<Severity::Warn>("[MeshCooker] A model has {} triangles, its GI proxy lost accuracy ({} left): light may leak through its walls", totalTriangles, resultTriangles);
            if(resultTriangles <= pass.Enough)
                break;
        }

        for(size_t i = 0; i < slots.size(); i++)
        {
            const SlotGeometry& geometry = slots[i];
            Vector<uint32_t>& indices = simplified[i];
            if(indices.empty())
                continue;

            // Only the positions the proxy still uses
            Vector<uint32_t> compact(geometry.Positions.size());
            const size_t usedCount = meshopt_optimizeVertexFetchRemap(compact.data(), indices.data(), indices.size(), geometry.Positions.size());
            meshopt_remapIndexBuffer(indices.data(), indices.data(), indices.size(), compact.data());
            const uint32_t base = static_cast<uint32_t>(spec.GIPositions.size());
            spec.GIPositions.resize(base + usedCount);
            meshopt_remapVertexBuffer(spec.GIPositions.data() + base, geometry.Positions.data(), geometry.Positions.size(), sizeof(glm::vec3), compact.data());
            for(const uint32_t index : indices)
                spec.GIIndices.push_back(base + index);
            spec.GIMaterials.insert(spec.GIMaterials.end(), indices.size() / 3, static_cast<uint16_t>(geometry.Slot));
        }
    }

    // (Rid) Mesh LODs (SubmeshLod): up to SubmeshLods::MAX simpler copies of every submesh with at least MIN_LOD_TRIANGLES triangles, at half, a quarter and
    // an eighth of its triangles, each made from full detail (not from the level before). They reuse the submesh's vertices: only triangles are added, after
    // every full detail range, so this runs after the proxies were built from those ranges. Open borders are locked: submeshes meeting on one surface
    // (two materials) never crack apart, whatever level each one draws. A level saving under 15% over the previous one ends the chain (locked borders, already simple).
    // The renderer turns Error into pixels
    static void BuildLods(MeshSpecification& spec)
    {
        constexpr Uint MIN_LOD_TRIANGLES = 512;
        constexpr float MIN_SAVING = 0.85f;      // A level keeps at most this share of the previous level's triangles
        constexpr float MAX_RELATIVE_ERROR = 0.25f; // Of the submesh's size: far away even a large error stays under a pixel
        constexpr std::array<float, SubmeshLods::MAX> TARGET_SHARES = { 0.5f, 0.25f, 0.125f };
        // The normals count too, or a copy within a pixel at its outline could still move a highlight or a lit side: a normal turned by 0.1
        // costs like moving the surface by 5% of the submesh's size. The Error stays one number, so MaxPixelError covers the shading as well
        constexpr float NORMAL_WEIGHT = 0.5f;
        constexpr std::array<float, 3> NORMAL_WEIGHTS = { NORMAL_WEIGHT, NORMAL_WEIGHT, NORMAL_WEIGHT };

        Vector<Uint> source;
        Vector<Uint> simplified;
        for(Submesh& submesh : spec.Submeshes)
        {
            submesh.Lods = {};
            if(submesh.IndexCount / 3 < MIN_LOD_TRIANGLES || submesh.VertexCount == 0 || submesh.BaseIndex % 3 != 0 ||
               static_cast<size_t>(submesh.BaseIndex) + submesh.IndexCount > spec.Indices.size() * 3 ||
               static_cast<size_t>(submesh.BaseVertex) + submesh.VertexCount > spec.Vertices.size())
                continue;

            // A copy: spec.Indices grows below
            const Uint* first = reinterpret_cast<const Uint*>(spec.Indices.data()) + submesh.BaseIndex;
            source.assign(first, first + submesh.IndexCount);
            simplified.resize(submesh.IndexCount);

            const float* positions = &spec.Vertices[submesh.BaseVertex].Position.x;
            const float* normals = &spec.Vertices[submesh.BaseVertex].Normal.x;
            const float scale = meshopt_simplifyScale(positions, submesh.VertexCount, sizeof(Vertex));
            Uint previousCount = submesh.IndexCount;
            float previousError = 0.0f;
            for(const float share : TARGET_SHARES)
            {
                const size_t target = static_cast<size_t>(static_cast<float>(submesh.IndexCount) * share) / 3 * 3;
                float error = 0.0f;
                const size_t count = meshopt_simplifyWithAttributes(simplified.data(), source.data(), source.size(), positions, submesh.VertexCount, sizeof(Vertex), normals, sizeof(Vertex),
                                                                    NORMAL_WEIGHTS.data(), NORMAL_WEIGHTS.size(), nullptr, target, MAX_RELATIVE_ERROR, meshopt_SimplifyLockBorder, &error);
                if(count == 0 || static_cast<float>(count) > static_cast<float>(previousCount) * MIN_SAVING)
                    break;

                meshopt_optimizeVertexCache(simplified.data(), simplified.data(), count, submesh.VertexCount);

                SubmeshLod& lod = submesh.Lods.Levels[submesh.Lods.Count++];
                lod.BaseIndex = static_cast<Uint>(spec.Indices.size() * 3);
                lod.IndexCount = static_cast<Uint>(count);
                lod.Error = std::max(error * scale, previousError); // Coarser levels never claim to be more precise
                for(size_t i = 0; i < count; i += 3)
                    spec.Indices.push_back({ simplified[i], simplified[i + 1], simplified[i + 2] });

                previousCount = lod.IndexCount;
                previousError = lod.Error;
            }
        }
    }

    bool MeshCooker::Cook(const CookContext& context) const
    {
        // Main thread first: the material block's layout and what the overridden slots are drawn with (loads the override materials)
        MaterialLayout layout;
        Vector<std::pair<Uint, SurfaceType>> overrideSurfaces;
        const bool prepared = context.RunOnMainThread([&layout, &overrideSurfaces, &context]() {
            Ref<Material> material = Material::Create(*Core::GetRenderer(), "MeshCooker");
            layout.Block = material->GetReflectedBuffer();
            const MemoryBlock& defaults = material->GetCPUData();
            layout.Defaults.assign(defaults.As<Byte>(), defaults.As<Byte>() + defaults.GetSize());

            AssetManager* assetManager = Core::GetAssetManager();
            for(const auto& [slot, materialID] : context.Settings.MaterialOverrides)
            {
                if(Ref<Material> overrideMaterial = assetManager->Load<Material>(materialID))
                    overrideSurfaces.emplace_back(slot, overrideMaterial->GetSurface());
            }
        });
        if(!prepared)
            return false;

        const String sourceAbsPath = context.SourcePath.generic_string();
        cgltf_data* data = ParseGLTF(sourceAbsPath);
        if(!data)
            return false;

        MeshSpecification spec;
        if(SkeletonBuild skeletonBuild; BuildSkeleton(data, spec, skeletonBuild, sourceAbsPath))
        {
            ExtractSkinnedGeometry(data, spec, skeletonBuild);
            ExtractClips(data, spec, skeletonBuild);
            Log<Severity::Info>("[MeshCooker] '{}': {} nodes, {} joints, {} clips", sourceAbsPath, spec.Skeleton_.GetNodeCount(), spec.Skeleton_.GetPaletteSize(), spec.Clips.size());
        }
        else
            ExtractGeometry(data, spec);

        Vector<MaterialBinary::Data> materials;
        Vector<PendingTexture> textures;
        ExtractMaterials(context, data, layout, materials, textures);
        FreeGLTF(data);
        if(context.IsCancelled())
            return false;

        // The textures are registered on the main thread while the worker goes on
        if(!textures.empty() && !context.RunOnMainThread([&textures]() { ImportTextures(textures); }))
            return false;
        ApplyTextures(textures, layout.Block, materials);
        if(context.IsCancelled())
            return false;

        OptimizeMesh(spec);
        if(context.IsCancelled())
            return false;

        // Material overrides are the model's import settings (Inspector), baked into the cooked mesh
        Vector<AssetID> overrides(materials.size(), AssetID(AssetID::INVALID));
        Vector<SurfaceType> surfaces(materials.size());
        for(size_t slot = 0; slot < materials.size(); slot++)
            surfaces[slot] = materials[slot].Surface;
        for(const auto& [slot, materialID] : context.Settings.MaterialOverrides)
        {
            if(slot < overrides.size())
                overrides[slot] = materialID;
            else
                Log<Severity::Warn>("[MeshCooker] '{}' has an override for material slot {}, the model only has {}", sourceAbsPath, slot, overrides.size());
        }
        for(const auto& [slot, surface] : overrideSurfaces)
        {
            if(slot < surfaces.size())
                surfaces[slot] = surface;
        }

        BuildOccluder(spec, surfaces);
        BuildGIProxy(spec);
        if(context.Settings.GenerateLods)
            BuildLods(spec); // Last: appends triangles the proxies must not see
        if(context.IsCancelled())
            return false;

        Rapt0R::Writer payload(spec.Vertices.size() * (sizeof(Vertex) + sizeof(VertexSkin)) + spec.Indices.size() * sizeof(Index) + 4096);
        MeshBinary::Write(payload, spec, overrides, materials);
        return context.Write(MeshBinary::VERSION, payload);
    }
}
