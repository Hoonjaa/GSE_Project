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
        Json seafaring = ReadCatalog(root + L"Seafaring\\SeafaringCatalog.json", "SeafaringCatalog");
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

        std::shared_ptr<const Glb::Asset> Read(const Json& entry, const wchar_t* folder) const
        {
            const auto path = RelativePath(entry.at("file").get<std::string>());
            return Glb::Load(root + folder + path);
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

    std::vector<std::string> MeshNames(const Json& list)
    {
        std::vector<std::string> names;
        for (const auto& row : list)
        {
            names.push_back(row.at("mesh").get<std::string>());
        }
        return names;
    }

    Vec3 FaceGameForward(Vec3 position)
    {
        return {-position.x, position.y, -position.z};
    }

    CachedMesh ShipMesh(const Glb::Asset& source, const Json& meshes, const char* key)
    {
        Mesh ship;
        for (const auto& name : MeshNames(meshes))
        {
            for (auto vertex : source.parts.at(name).vertices)
            {
                vertex.position = FaceGameForward(vertex.position);
                ship.push_back(vertex);
            }
        }
        if (ship.empty())
        {
            throw std::runtime_error("missing ship geometry");
        }
        return CachedMesh(std::move(ship), key);
    }

    std::array<Vec2, 2> DeckBounds(const Mesh& part, float deckHeight)
    {
        // Use the lower footprint of the fittings at deck level.
        const float top = deckHeight + .2f;
        const auto base = std::find_if(
            part.begin(),
            part.end(),
            [top](const Vertex& vertex)
            {
                return vertex.position.y <= top;
            });
        if (base == part.end())
        {
            throw std::runtime_error("missing deck obstacle geometry");
        }
        const auto start = FaceGameForward(base->position);
        Vec2 low = {start.x, start.z}, high = low;
        for (auto vertex = base; vertex != part.end(); ++vertex)
        {
            if (vertex->position.y > top)
            {
                continue;
            }
            const auto p = FaceGameForward(vertex->position);
            low = {(std::min)(low.x, p.x), (std::min)(low.y, p.z)};
            high = {(std::max)(high.x, p.x), (std::max)(high.y, p.z)};
        }
        return {{low, high}};
    }

    std::vector<Vec2> DeckHull(const Mesh& deck)
    {
        std::vector<Vec2> points;
        for (const auto& vertex : deck)
        {
            const auto p = FaceGameForward(vertex.position);
            points.push_back({p.x, p.z});
        }
        std::sort(
            points.begin(),
            points.end(),
            [](Vec2 a, Vec2 b)
            {
                return a.x < b.x || (a.x == b.x && a.y < b.y);
            });
        points.erase(
            std::unique(
                points.begin(),
                points.end(),
                [](Vec2 a, Vec2 b)
                {
                    return a.x == b.x && a.y == b.y;
                }),
            points.end());
        if (points.size() < 3)
        {
            return {};
        }
        std::vector<Vec2> hull;
        const auto add = [&](Vec2 p, size_t minimum)
        {
            while (hull.size() >= minimum)
            {
                const auto a = hull[hull.size() - 2], b = hull.back();
                if ((b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x) > 1e-6f)
                {
                    break;
                }
                hull.pop_back();
            }
            hull.push_back(p);
        };
        for (const auto p : points)
        {
            add(p, 2);
        }
        const auto upper = hull.size() + 1;
        for (auto it = points.rbegin() + 1; it != points.rend(); ++it)
        {
            add(*it, upper);
        }
        hull.pop_back();
        return hull.size() >= 3 ? hull : std::vector<Vec2>{};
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
        const auto grip = asset.sockets.find(entry.value("equipmentSocket", std::string("Socket_Grip_R")));
        if (grip != asset.sockets.end())
        {
            model.grip = grip->second;
        }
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
                const auto asset = assets.Read(entry, L"Animation\\");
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
            const auto asset = assets.Read(entry, L"");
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
                    assets.npcParts = assets.Read(entry, L"Animation\\");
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
                    const auto part = assets.Read(StaticEntry(assets.meshes, name), L"");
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

std::shared_ptr<const HarborModel> HarborAssets::Player()
{
    auto& assets = Assets();
    return assets.Load(
        "glb_player",
        [&]
        {
            const auto& entry = assets.animations.at("player");
            const auto source = assets.Read(entry, L"Animation\\");
            return Animated(*source, entry, MeshNames(entry.at("meshes")), "glb_player");
        });
}

std::shared_ptr<const HarborModel> HarborAssets::PirateCrew(unsigned index)
{
    auto& assets = Assets();
    const auto key = "glb_pirate_crew_" + std::to_string(index);
    return assets.Load(
        key,
        [&]
        {
            const auto& pirate = assets.seafaring.at("pirates");
            const auto& entry = pirate.at("crew");
            static const auto source = assets.Read(entry, L"Seafaring\\");
            const auto& preset = entry.at("presets").at(index);
            std::vector<std::string> names;
            for (const auto& name : preset.at("parts"))
            {
                names.push_back(name.get<std::string>());
            }
            auto model = Animated(*source, entry, names, key);
            try
            {
                const auto& gear = pirate.at("props").at("GEAR_Pirate_Cutlass");
                static const auto sword = assets.Read(gear, L"Seafaring\\");
                static const auto equipped = model.HandItem(
                    sword->parts.at(gear.at("mesh").get<std::string>()).vertices,
                    "glb_pirate_cutlass");
                model.equipment = equipped;
            }
            catch (const std::exception& error)
            {
                Diagnostics::Get().Event(
                    std::string("asset_fallback id=pirate_cutlass reason=") + error.what());
            }
            return model;
        });
}

const HarborAssets::PlayerShipAsset& HarborAssets::PlayerShip()
{
    static const PlayerShipAsset data = []
    {
        try
        {
            auto& assets = Assets();
            const auto& entry = assets.seafaring.at("playerShip");
            const auto source = assets.Read(entry, L"Seafaring\\");
            const auto marker = [&](const char* name)
            {
                return FaceGameForward(source->markers.at(name));
            };

            PlayerShipAsset result;
            result.helm = marker("MRK_PlayerShip_Helm");
            result.helmStand = marker("MRK_PlayerShip_HelmStand");
            result.companions = {{marker("MRK_PlayerShip_Companion_A"), marker("MRK_PlayerShip_Companion_B")}};
            const float deckHeight = result.helmStand.y;
            result.cabinBounds = DeckBounds(source->parts.at("SHP_Player_Cabin").vertices, deckHeight);
            result.helmBaseBounds = DeckBounds(source->parts.at("SHP_Player_HelmStand").vertices, deckHeight);
            result.ship = ShipMesh(*source, entry.at("meshes"), "glb_player_starter_sloop");
            Diagnostics::Get().Event("asset_loaded id=glb_player_starter_sloop");
            return result;
        }
        catch (const std::exception& error)
        {
            Diagnostics::Get().Event(
                std::string("asset_fallback id=glb_player_starter_sloop reason=") + error.what());
            return PlayerShipAsset{};
        }
    }();
    return data;
}

const HarborAssets::PirateShipAsset& HarborAssets::PirateShip()
{
    static const PirateShipAsset data = []
    {
        PirateShipAsset result;
        auto& assets = Assets();
        try
        {
            const auto& pirate = assets.seafaring.at("pirates");
            const auto& entry = pirate.at("ship");
            const auto source = assets.Read(entry, L"Seafaring\\");
            result.loot = FaceGameForward(source->markers.at("MRK_Pirate_LootChest"));
            result.crew = {
                {FaceGameForward(source->markers.at("MRK_Pirate_Crew_PosX")),
                 FaceGameForward(source->markers.at("MRK_Pirate_Crew_NegX"))}};
            result.deckHull = DeckHull(source->parts.at("SHP_Pirate_Deck").vertices);
            result.ship = ShipMesh(*source, entry.at("meshes"), "glb_pirate_cutter");
            const auto& chest = pirate.at("props").at("PRP_Pirate_LootChest");
            const auto prop = assets.Read(chest, L"Seafaring\\");
            result.chest = prop->Combine({chest.at("mesh").get<std::string>()}, "glb_pirate_chest");
            Diagnostics::Get().Event("asset_loaded id=glb_pirate_cutter");
        }
        catch (const std::exception& error)
        {
            Diagnostics::Get().Event(
                std::string("asset_fallback id=glb_pirate_cutter reason=") + error.what());
        }
        return result;
    }();
    return data;
}

std::shared_ptr<const HarborAssets::IslandAsset> HarborAssets::Island(unsigned id)
{
    static std::map<unsigned, std::shared_ptr<const IslandAsset>> cache;
    const auto cached = cache.emplace(id, nullptr);
    if (cached.second)
    {
        try
        {
            auto& assets = Assets();
            const auto& entry = Named(assets.seafaring.at("islands").at("shapes"), "id", id);
            const auto source = assets.Read(entry, L"Seafaring\\");
            auto island = std::make_shared<IslandAsset>();
            for (const auto& name : MeshNames(entry.at("meshes")))
            {
                if (name.find("_Terrain") != std::string::npos)
                {
                    island->land = source->parts.at(name).vertices;
                }
                else if (name.find("_Shoals") != std::string::npos)
                {
                    island->shoals = source->parts.at(name).vertices;
                }
            }
            island->harbor = source->markers.at(entry.at("harborMarker").at("node").get<std::string>());
            if (island->land.empty())
            {
                throw std::runtime_error("missing island terrain");
            }
            cached.first->second = std::move(island);
            Diagnostics::Get().Event("asset_loaded id=glb_island_" + std::to_string(id));
        }
        catch (const std::exception& error)
        {
            Diagnostics::Get().Event(
                "asset_fallback id=glb_island_" + std::to_string(id) + " reason=" + error.what());
        }
    }
    return cached.first->second;
}

CachedMesh HarborModel::HandItem(Mesh vertices, const std::string& key) const
{
    return grip == static_cast<size_t>(-1) ? CachedMesh{} : Glb::Attach(std::move(vertices), key, grip);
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

void ModelPlayback::Render(
    Renderer& renderer,
    Vec3 position,
    float rotation,
    float hitFlash,
    const CachedMesh* held) const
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
        const auto& item = held ? *held : m_model->equipment;
        if (item)
        {
            renderer.Submit(
                item,
                position,
                rotation + headingOffset,
                {1, 1, 1},
                MeshAnimation::HitFlash,
                hitFlash,
                pose);
        }
    }
}
