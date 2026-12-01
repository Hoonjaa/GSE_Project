#include "stdafx.h"
#include "GlbAsset.h"
#define CGLTF_IMPLEMENTATION
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996) // cgltf defines ANSI file helpers. Harbor opens GLBs with wide paths.
#endif
#include "Dependencies/cgltf/cgltf.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace
{
    constexpr size_t MaxFileBytes = 64 * 1024 * 1024;
    constexpr size_t MaxNodes = 512, MaxJoints = 256, MaxVertices = 1500000;
    constexpr float MaxClipSeconds = 120;

    void Require(bool valid, const char* message)
    {
        if (!valid)
        {
            throw std::runtime_error(message);
        }
    }

    void ReadFloat(const cgltf_accessor* accessor, size_t index, float* values, size_t size)
    {
        Require(
            accessor && !accessor->is_sparse && index < accessor->count &&
                cgltf_accessor_read_float(accessor, index, values, size),
            "unsupported accessor");
        Require(
            std::all_of(
                values,
                values + size,
                [](float v)
                {
                    return std::isfinite(v);
                }),
            "non-finite accessor");
    }

    const cgltf_accessor* Attribute(const cgltf_primitive& primitive, cgltf_attribute_type type)
    {
        return cgltf_find_accessor(&primitive, type, 0);
    }

    float Srgb(float v)
    {
        v = (std::max)(0.f, (std::min)(1.f, v));
        return v <= .0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.f / 2.4f) - .055f;
    }

    void ReadPrimitive(Glb::Part& part, const cgltf_primitive& primitive, const cgltf_node& node)
    {
        Require(
            primitive.type == cgltf_primitive_type_triangles && !primitive.has_draco_mesh_compression &&
                primitive.targets_count == 0,
            "expected uncompressed triangle mesh");
        const auto* positions = Attribute(primitive, cgltf_attribute_type_position);
        const auto* colors = Attribute(primitive, cgltf_attribute_type_color);
        const auto* joints = Attribute(primitive, cgltf_attribute_type_joints);
        const auto* weights = Attribute(primitive, cgltf_attribute_type_weights);
        Require(positions && positions->type == cgltf_type_vec3, "missing POSITION");
        Require(
            !colors || colors->type == cgltf_type_vec3 || colors->type == cgltf_type_vec4,
            "invalid COLOR_0 type");
        Require(
            !node.skin || (joints && weights && joints->type == cgltf_type_vec4 &&
                           weights->type == cgltf_type_vec4 && !joints->is_sparse),
            "missing skin weights");
        Require(
            !cgltf_find_accessor(&primitive, cgltf_attribute_type_joints, 1),
            "over four joint influences");
        Require(!primitive.indices || !primitive.indices->is_sparse, "sparse indices unsupported");
        const size_t count = primitive.indices ? primitive.indices->count : positions->count;
        Require(
            count > 0 && count % 3 == 0 && count <= MaxVertices - part.vertices.size(),
            "invalid triangle count");

        float transform[16];
        cgltf_node_transform_world(&node, transform);
        const auto* material = primitive.material;
        const float white[]{1, 1, 1, 1};
        const auto* factor = material && material->has_pbr_metallic_roughness
                                 ? material->pbr_metallic_roughness.base_color_factor
                                 : white;
        Require(
            !material || (material->alpha_mode == cgltf_alpha_mode_opaque &&
                          !material->pbr_metallic_roughness.base_color_texture.texture),
            "textured/transparent material is outside this renderer's import format");

        // Decode each indexed vertex once, then expand to the renderer's triangle stream.
        Require(positions->count <= MaxVertices, "vertex count limit");
        Mesh vertices(positions->count);
        std::vector<SkinInfluence> skin(node.skin ? positions->count : 0);
        for (size_t i = 0; i < vertices.size(); ++i)
        {
            float p[3], c[]{1, 1, 1, 1};
            ReadFloat(positions, i, p, 3);
            if (colors)
            {
                ReadFloat(colors, i, c, cgltf_num_components(colors->type));
            }
            auto& vertex = vertices[i];
            vertex.color = {Srgb(c[0] * factor[0]), Srgb(c[1] * factor[1]), Srgb(c[2] * factor[2])};
            if (!node.skin)
            {
                vertex.position = {
                    transform[0] * p[0] + transform[4] * p[1] + transform[8] * p[2] + transform[12],
                    transform[1] * p[0] + transform[5] * p[1] + transform[9] * p[2] + transform[13],
                    transform[2] * p[0] + transform[6] * p[1] + transform[10] * p[2] + transform[14]};
                continue;
            }
            // For skinned nodes the joint palette defines the world-space bind transform.
            vertex.position = {p[0], p[1], p[2]};
            auto& influence = skin[i];
            cgltf_uint indices[4]{};
            Require(i < joints->count && cgltf_accessor_read_uint(joints, i, indices, 4), "invalid JOINTS_0");
            ReadFloat(weights, i, influence.weights.data(), 4);
            float sum = 0;
            for (size_t n = 0; n < 4; ++n)
            {
                Require(indices[n] < node.skin->joints_count && influence.weights[n] >= 0, "invalid joint");
                influence.joints[n] = static_cast<float>(indices[n]);
                sum += influence.weights[n];
            }
            Require(sum > 1e-8f && std::isfinite(sum), "zero or invalid skin weight");
            for (auto& weight : influence.weights)
            {
                weight /= sum;
            }
        }
        part.vertices.reserve(part.vertices.size() + count);
        if (node.skin)
        {
            part.skin.reserve(part.skin.size() + count);
        }
        for (size_t triangle = 0; triangle < count; ++triangle)
        {
            const size_t index =
                primitive.indices ? cgltf_accessor_read_index(primitive.indices, triangle) : triangle;
            Require(index < vertices.size(), "index out of bounds");
            part.vertices.push_back(vertices[index]);
            if (node.skin)
            {
                part.skin.push_back(skin[index]);
            }
        }
    }

    void ReadTrack(
        const cgltf_data& data,
        const cgltf_animation_channel& channel,
        std::vector<Glb::Track>& tracks)
    {
        Glb::Track track;
        size_t components = 3;
        switch (channel.target_path)
        {
            case cgltf_animation_path_type_translation:
                track.property = Glb::Property::Translation;
                break;
            case cgltf_animation_path_type_scale:
                track.property = Glb::Property::Scale;
                break;
            case cgltf_animation_path_type_rotation:
                track.property = Glb::Property::Rotation;
                components = 4;
                break;
            default:
                throw std::runtime_error("unsupported animation channel");
        }
        Require(
            channel.target_node && !channel.target_node->has_matrix && channel.sampler,
            "invalid animation channel");
        track.node = cgltf_node_index(&data, channel.target_node);
        const auto& sampler = *channel.sampler;
        size_t outputMultiplier = 1;
        if (sampler.interpolation == cgltf_interpolation_type_step)
        {
            track.interpolation = Glb::Interpolation::Step;
        }
        else if (sampler.interpolation == cgltf_interpolation_type_cubic_spline)
        {
            track.interpolation = Glb::Interpolation::Cubic;
            outputMultiplier = 3;
        }
        Require(
            sampler.input && sampler.output && sampler.input->type == cgltf_type_scalar &&
                sampler.input->count > 0 && sampler.input->count <= 36000 &&
                sampler.output->count == sampler.input->count * outputMultiplier &&
                cgltf_num_components(sampler.output->type) == components,
            "invalid animation sampler");
        track.times.resize(sampler.input->count);
        track.values.resize(sampler.output->count);
        float previous = -1;
        for (size_t i = 0; i < track.times.size(); ++i)
        {
            float& time = track.times[i];
            ReadFloat(sampler.input, i, &time, 1);
            Require(time >= 0 && time <= MaxClipSeconds && time > previous, "invalid keyframe time");
            previous = time;
        }
        for (size_t i = 0; i < track.values.size(); ++i)
        {
            ReadFloat(sampler.output, i, track.values[i].data(), components);
        }
        tracks.push_back(std::move(track));
    }

    std::shared_ptr<Glb::Rig> ReadRig(
        const cgltf_data& data,
        const cgltf_skin& skin,
        std::map<std::string, size_t>& sockets)
    {
        Require(skin.joints_count > 0 && skin.joints_count <= MaxJoints, "joint count limit");
        auto rig = std::make_shared<Glb::Rig>();
        rig->nodes.resize(data.nodes_count);
        std::vector<std::pair<size_t, size_t>> order;
        for (size_t i = 0; i < data.nodes_count; ++i)
        {
            const auto& from = data.nodes[i];
            auto& to = rig->nodes[i];
            to.parent = from.parent ? static_cast<int>(cgltf_node_index(&data, from.parent)) : -1;
            to.hasMatrix = from.has_matrix != 0;
            std::copy_n(from.translation, 3, to.translation.begin());
            std::copy_n(from.rotation, 4, to.rotation.begin());
            std::copy_n(from.scale, 3, to.scale.begin());
            std::copy_n(from.matrix, 16, to.matrix.begin());
            size_t depth = 0;
            for (auto p = from.parent; p; p = p->parent)
            {
                Require(++depth < data.nodes_count, "node cycle");
            }
            order.emplace_back(depth, i);
        }
        std::sort(order.begin(), order.end());
        for (const auto& node : order)
        {
            rig->parentsFirst.push_back(node.second);
        }
        for (size_t i = 0; i < skin.joints_count; ++i)
        {
            rig->joints.push_back(cgltf_node_index(&data, skin.joints[i]));
            JointMatrix inverse{};
            if (skin.inverse_bind_matrices)
            {
                Require(skin.inverse_bind_matrices->type == cgltf_type_mat4, "invalid inverse bind data");
                ReadFloat(skin.inverse_bind_matrices, i, inverse.data(), inverse.size());
            }
            else
            {
                inverse[0] = inverse[5] = inverse[10] = inverse[15] = 1;
            }
            rig->inverseBind.push_back(inverse);
        }
        for (size_t i = 0; i < data.nodes_count; ++i)
        {
            const char* name = data.nodes[i].name;
            if (!name || std::strncmp(name, "Socket_", 7) != 0)
            {
                continue;
            }
            Require(rig->joints.size() < MaxJoints, "socket palette limit");
            Require(sockets.emplace(name, rig->joints.size()).second, "duplicate socket");
            rig->joints.push_back(i);
            rig->inverseBind.push_back({{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}});
        }
        for (size_t i = 0; i < data.animations_count; ++i)
        {
            const auto& animation = data.animations[i];
            Require(animation.name && *animation.name && !rig->HasClip(animation.name), "invalid clip name");
            std::vector<Glb::Track> tracks;
            for (size_t j = 0; j < animation.channels_count; ++j)
            {
                ReadTrack(data, animation.channels[j], tracks);
            }
            rig->AddClip(animation.name, std::move(tracks));
        }
        rig->Prepare();
        return rig;
    }

    void ReadNode(Glb::Asset& asset, const cgltf_node& node, const cgltf_skin*& skin)
    {
        if (node.name && !node.mesh &&
            (std::strncmp(node.name, "MRK_", 4) == 0 || std::strstr(node.name, "_Marker")))
        {
            float matrix[16];
            cgltf_node_transform_world(&node, matrix);
            asset.markers.emplace(node.name, Vec3{matrix[12], matrix[13], matrix[14]});
        }
        if (node.mesh)
        {
            const char* name = node.name ? node.name : node.mesh->name;
            Require(name && *name, "mesh requires a name");
            auto inserted = asset.parts.emplace(name, Glb::Part{});
            Require(inserted.second, "duplicate mesh node name");
            if (node.skin)
            {
                Require(!skin || skin == node.skin, "one shared skin per GLB is supported");
                skin = node.skin;
            }
            for (size_t i = 0; i < node.mesh->primitives_count; ++i)
            {
                ReadPrimitive(inserted.first->second, node.mesh->primitives[i], node);
            }
        }
        for (size_t i = 0; i < node.children_count; ++i)
        {
            ReadNode(asset, *node.children[i], skin);
        }
    }
}

std::shared_ptr<const Glb::Asset> Glb::Load(const std::wstring& path)
{
    std::ifstream input(path.c_str(), std::ios::binary | std::ios::ate);
    const std::streamoff length = input.tellg();
    Require(
        input && length > 0 && length <= static_cast<std::streamoff>(MaxFileBytes),
        "GLB missing or too large");
    input.seekg(0);
    std::vector<char> bytes(static_cast<size_t>(length));
    Require(bool(input.read(bytes.data(), static_cast<std::streamsize>(length))), "could not read GLB");

    cgltf_options options{};
    options.type = cgltf_file_type_glb;
    cgltf_data* result = nullptr;
    Require(
        cgltf_parse(&options, bytes.data(), bytes.size(), &result) == cgltf_result_success,
        "invalid GLB");
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(result, cgltf_free);
    Require(
        data->file_type == cgltf_file_type_glb && data->nodes_count <= MaxNodes && data->buffers_count == 1 &&
            !data->buffers[0].uri && !data->extensions_required_count,
        "expected a self-contained GLB without required extensions");
    Require(
        cgltf_load_buffers(&options, data.get(), nullptr) == cgltf_result_success &&
            cgltf_validate(data.get()) == cgltf_result_success,
        "invalid GLB buffers");
    const auto* scene = data->scene ? data->scene : data->scenes_count ? data->scenes : nullptr;
    Require(scene && scene->nodes_count > 0, "GLB has no scene");
    auto asset = std::make_shared<Asset>();
    const cgltf_skin* skin = nullptr;
    for (size_t i = 0; i < scene->nodes_count; ++i)
    {
        ReadNode(*asset, *scene->nodes[i], skin);
    }
    Require(!asset->parts.empty(), "GLB has no named meshes");
    if (skin)
    {
        asset->rig = ReadRig(*data, *skin, asset->sockets);
    }
    return asset;
}

CachedMesh Glb::Attach(Mesh vertices, const std::string& key, size_t joint)
{
    SkinInfluence influence{};
    influence.joints[0] = static_cast<float>(joint);
    influence.weights[0] = 1;
    std::vector<SkinInfluence> skin(vertices.size(), influence);
    return CachedMesh(std::move(vertices), std::move(skin), key);
}

CachedMesh Glb::Asset::Combine(const std::vector<std::string>& names, const std::string& key) const
{
    Mesh vertices;
    std::vector<SkinInfluence> skin;
    for (const auto& name : names)
    {
        const auto& part = parts.at(name);
        Require(part.vertices.size() <= MaxVertices - vertices.size(), "assembled mesh is too large");
        vertices.insert(vertices.end(), part.vertices.begin(), part.vertices.end());
        if (rig)
        {
            if (part.skin.empty())
            {
                skin.resize(vertices.size());
            }
            else
            {
                skin.insert(skin.end(), part.skin.begin(), part.skin.end());
            }
        }
    }
    Require(!vertices.empty(), "empty mesh assembly");
    return rig ? CachedMesh(std::move(vertices), std::move(skin), key) : CachedMesh(std::move(vertices), key);
}
