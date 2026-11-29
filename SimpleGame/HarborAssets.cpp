#include "stdafx.h"
#include "HarborAssets.h"
#include "Diagnostics.h"
#include "Dependencies/nlohmann/json.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace
{
    using Json = nlohmann::json;
    constexpr float Pi = 3.14159265359f;

    std::wstring RelativePath(const std::string& path)
    {
        if (path.empty() || path.size() > 512 || path.front() == '/' ||
            path.find_first_of("\\:") != std::string::npos || path.find('\0') != std::string::npos)
        {
            throw std::runtime_error("invalid catalog path");
        }
        for (size_t start = 0, end = 0; end != std::string::npos; start = end + 1)
        {
            end = path.find('/', start);
            const auto segment = path.substr(start, end - start);
            if (segment.empty() || segment == "." || segment == "..")
            {
                throw std::runtime_error("invalid catalog path component");
            }
        }
        const auto count = static_cast<int>(path.size());
        const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), count, nullptr, 0);
        if (size <= 0)
        {
            throw std::runtime_error("invalid catalog path encoding");
        }
        std::wstring result(size, L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), count, &result[0], size);
        std::replace(result.begin(), result.end(), L'/', L'\\');
        return result;
    }

    Json ReadCatalog(const std::wstring& path, const char* label)
    {
        try
        {
            std::ifstream input(path.c_str(), std::ios::binary | std::ios::ate);
            const std::streamoff size = input.tellg();
            if (!input || size <= 0 || size > 2 * 1024 * 1024)
            {
                throw std::runtime_error("catalog missing or too large");
            }
            input.seekg(0);
            auto catalog = Json::parse(input);
            if (catalog.at("version") != 1)
            {
                throw std::runtime_error("unsupported catalog version");
            }
            return catalog;
        }
        catch (const std::exception& error)
        {
            Diagnostics::Get().Event(
                std::string("asset_catalog_failed name=") + label + " reason=" + error.what());
            return {};
        }
    }

    class Library
    {
    public:
        std::wstring root = Diagnostics::ExecutableDirectory() + L"Assets\\Models\\Harbor\\";
        Json meshes = ReadCatalog(root + L"MeshCatalog.json", "MeshCatalog");
        Json animations = ReadCatalog(root + L"Animation\\AnimationCatalog.json", "AnimationCatalog");
        std::shared_ptr<const Glb::Asset> npcParts;
        bool triedNpcParts = false;
        std::map<std::string, std::shared_ptr<const HarborModel>> models;

        std::shared_ptr<const HarborModel> Load(
            const std::string& key,
            const std::function<HarborModel()>& load)
        {
            auto entry = models.emplace(key, nullptr);
            if (entry.second)
            {
                const auto start = std::chrono::steady_clock::now();
                try
                {
                    entry.first->second = std::make_shared<const HarborModel>(load());
                    const double ms =
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                            .count();
                    Diagnostics::Get().Event("asset_loaded id=" + key + " cpu_ms=" + std::to_string(ms));
                }
                catch (const std::exception& error)
                {
                    Diagnostics::Get().Event("asset_fallback id=" + key + " reason=" + error.what());
                }
            }
            return entry.first->second;
        }

        std::shared_ptr<const Glb::Asset> Read(const Json& entry, bool animated) const
        {
            const auto path = RelativePath(entry.at("file").get<std::string>());
            return Glb::Load(root + (animated ? L"Animation\\" : L"") + path);
        }
    };

    Library& Assets()
    {
        static Library assets;
        return assets;
    }

    const Json& Named(const Json& list, const char* field, const Json& wanted)
    {
        for (const auto& entry : list)
        {
            if (entry.at(field) == wanted)
            {
                return entry;
            }
        }
        throw std::runtime_error(std::string("no catalog entry for ") + wanted.dump());
    }

    const Json& StaticEntry(const Json& catalog, const std::string& id)
    {
        for (const auto& entry : catalog.at("environment"))
        {
            if (entry.at("mesh") == id)
            {
                return entry;
            }
        }
        const auto& ship = catalog.at("ship");
        if (ship.at("hull").at("mesh") == id)
        {
            return ship.at("hull");
        }
        for (const auto& sail : ship.at("sails"))
        {
            if (sail.at("mesh") == id)
            {
                return sail;
            }
        }
        for (const auto& slot : catalog.at("npc").at("slots"))
        {
            for (const auto& part : slot)
            {
                if (part.at("mesh") == id)
                {
                    return part;
                }
            }
        }
        throw std::runtime_error("unknown static mesh " + id);
    }

    HarborModel Animated(
        const Glb::Asset& asset,
        const Json& entry,
        const std::vector<std::string>& parts,
        const std::string& key)
    {
        if (!asset.rig)
        {
            throw std::runtime_error("skinned catalog entry has no rig");
        }
        HarborModel model;
        model.mesh = asset.Combine(parts, key);
        model.rig = asset.rig;
        // Gameplay actors face -Z at heading zero. The authored models face +Z.
        model.headingOffset = Pi;
        model.movementHeadingOffset = entry.value("movementAxisGLB", std::string{}) == "+X" ? -Pi * .5f : Pi;
        const auto& clips = entry.at("clips");
        for (auto clip = clips.begin(); clip != clips.end(); ++clip)
        {
            std::string name = clip.key();
            if (!asset.rig->HasClip(name))
            {
                name = clip->at("action").get<std::string>();
                if (!asset.rig->HasClip(name))
                {
                    throw std::runtime_error("missing GLB clip " + clip.key());
                }
            }
            const float seconds = clip->at("seconds").get<float>();
            const float meters = clip->value("metersPerCycle", 0.f);
            if (!std::isfinite(seconds) || seconds <= 0 || !std::isfinite(meters) || meters < 0)
            {
                throw std::runtime_error("invalid clip playback metadata");
            }
            model.clips.emplace(
                clip.key(),
                HarborModel::Clip{name, seconds, meters, clip->at("loop").get<bool>()});
        }
        return model;
    }

    std::shared_ptr<const HarborModel> Creature(
        const std::string& key,
        const char* section,
        const char* field,
        const Json& wanted)
    {
        auto& assets = Assets();
        return assets.Load(
            key,
            [&]
            {
                const auto& entry = Named(assets.animations.at(section), field, wanted);
                const auto asset = assets.Read(entry, true);
                return Animated(*asset, entry, {entry.at("mesh").get<std::string>()}, key);
            });
    }
}

CachedMesh HarborAssets::Static(const std::string& id)
{
    auto& assets = Assets();
    const auto model = assets.Load(
        "glb_" + id,
        [&]
        {
            const auto& entry = StaticEntry(assets.meshes, id);
            const auto asset = assets.Read(entry, false);
            HarborModel result;
            result.mesh = asset->Combine({id}, "glb_" + id);
            return result;
        });
    return model ? model->mesh : CachedMesh{};
}

std::shared_ptr<const HarborModel> HarborAssets::Npc(IslandKey island, unsigned role)
{
    auto& assets = Assets();
    if (assets.meshes.is_null())
    {
        return nullptr;
    }
    const Json* preset = nullptr;
    try
    {
        const auto& definition = assets.meshes.at("npc");
        for (const auto& entry : definition.at("presets"))
        {
            if (!entry.contains("npcKey") || entry.at("npcKey").at("role") != role)
            {
                continue;
            }
            const auto& origin = entry.at("npcKey").at("island");
            const IslandKey key{origin.at("x").get<std::int64_t>(), origin.at("z").get<std::int64_t>()};
            if (key == island)
            {
                preset = &entry;
                break;
            }
            if (key == IslandKey{0, 0})
            {
                preset = &entry;
            }
        }
        if (!preset)
        {
            return nullptr;
        }
        const std::string key = "glb_npc_" + preset->at("id").get<std::string>();
        const auto& selection = preset->at("parts");
        const auto& slots = definition.at("slots");
        std::vector<std::string> names;
        for (auto slot = slots.begin(); slot != slots.end(); ++slot)
        {
            const auto& part = Named(*slot, "index", selection.at(slot.key()));
            if (part.at("mesh").is_string())
            {
                const auto name = part.at("mesh").get<std::string>();
                if (!name.empty())
                {
                    names.push_back(name);
                }
            }
        }
        const auto animated = assets.Load(
            key,
            [&]
            {
                const auto& entry = assets.animations.at("npc");
                if (!assets.triedNpcParts)
                {
                    assets.triedNpcParts = true;
                    assets.npcParts = assets.Read(entry, true);
                }
                if (!assets.npcParts)
                {
                    throw std::runtime_error("NPC rig could not be loaded");
                }
                return Animated(*assets.npcParts, entry, names, key);
            });
        if (animated)
        {
            return animated;
        }
        return assets.Load(
            key + "_static",
            [&]
            {
                Glb::Asset combined;
                for (const auto& name : names)
                {
                    const auto part = assets.Read(StaticEntry(assets.meshes, name), false);
                    combined.parts.emplace(name, part->parts.at(name));
                }
                HarborModel model;
                model.mesh = combined.Combine(names, key + "_static");
                model.headingOffset = model.movementHeadingOffset = Pi;
                return model;
            });
    }
    catch (const std::exception& error)
    {
        Diagnostics::Get().Event(std::string("asset_npc_preset_failed reason=") + error.what());
        return nullptr;
    }
}

std::shared_ptr<const HarborModel> HarborAssets::Monster(unsigned id)
{
    return Creature("glb_monster_" + std::to_string(id), "monsters", "id", id);
}

std::shared_ptr<const HarborModel> HarborAssets::Marine(const std::string& id)
{
    return Creature("glb_marine_" + id, "marine", "asset", id);
}

const HarborModel::Clip* HarborModel::FindClip(const std::string& name) const
{
    const auto found = clips.find(name);
    return found == clips.end() ? nullptr : &found->second;
}

const HarborModel::Clip* HarborModel::Locomotion(bool moving, bool fast) const
{
    if (moving)
    {
        for (const auto* name :
             {fast ? "Run" : "Walk", fast ? "FlyFast" : "Fly", fast ? "GlideFast" : "Glide"})
        {
            if (const auto* clip = FindClip(name))
            {
                return clip;
            }
        }
        if (fast)
        {
            return Locomotion(true, false);
        }
    }
    return FindClip("Idle");
}

void ModelPlayback::Start(const HarborModel::Clip* clip)
{
    if (m_clip != clip)
    {
        m_clip = clip;
        m_time = 0;
    }
}

void ModelPlayback::SetModel(std::shared_ptr<const HarborModel> model)
{
    if (m_model != model)
    {
        m_model = std::move(model);
        m_clip = m_model ? m_model->FindClip("Idle") : nullptr;
        m_time = 0;
        m_moving = false;
    }
}

void ModelPlayback::Move(float dt, bool moving, bool fast, float speed)
{
    if (!m_model)
    {
        return;
    }
    Start(m_model->Locomotion(moving, fast));
    m_moving = moving;
    if (moving && m_clip && m_clip->metersPerCycle > 0 && speed > 0)
    {
        const float rate = speed * m_clip->seconds / m_clip->metersPerCycle;
        dt *= (std::max)(.35f, (std::min)(2.5f, rate));
    }
    Advance(dt);
}

void ModelPlayback::Play(const std::string& clip)
{
    m_clip = m_model ? m_model->FindClip(clip) : nullptr;
    m_time = 0;
    m_moving = false;
}

void ModelPlayback::Advance(float dt)
{
    if (m_clip)
    {
        m_time += dt;
        if (m_clip->loop && m_time >= m_clip->seconds)
        {
            m_time = std::fmod(m_time, m_clip->seconds);
        }
        else if (!m_clip->loop)
        {
            m_time = (std::min)(m_time, m_clip->seconds);
        }
    }
}

void ModelPlayback::AdvanceThenIdle(float dt)
{
    Advance(dt);
    if (m_clip && !m_clip->loop && m_time >= m_clip->seconds)
    {
        Start(m_model->FindClip("Idle"));
    }
}

void ModelPlayback::Render(Renderer& renderer, Vec3 position, float rotation, float hitFlash) const
{
    if (m_model)
    {
        const JointPalette* pose = nullptr;
        if (m_model->rig)
        {
            pose = m_clip ? m_model->rig->Pose(m_clip->name, m_time, m_clip->loop) : m_model->rig->Rest();
        }
        const float headingOffset = m_moving ? m_model->movementHeadingOffset : m_model->headingOffset;
        renderer.Submit(
            m_model->mesh,
            position,
            rotation + headingOffset,
            {1, 1, 1},
            MeshAnimation::HitFlash,
            hitFlash,
            pose);
    }
}
