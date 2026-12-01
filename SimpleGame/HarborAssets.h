#pragma once
#include "GlbAsset.h"
#include "IslandKey.h"

struct HarborModel
{
    struct Clip
    {
        std::string name;
        float seconds = 0, metersPerCycle = 0;
        bool loop = false;
    };

    CachedMesh mesh;
    CachedMesh equipment;
    std::shared_ptr<const Glb::Rig> rig;
    std::map<std::string, Clip> clips;
    float headingOffset = 0;
    float movementHeadingOffset = 0;
    size_t grip = static_cast<size_t>(-1);

    const Clip* FindClip(const std::string& name) const;
    const Clip* Locomotion(bool moving, bool fast) const;
    CachedMesh HandItem(Mesh vertices, const std::string& key) const;
};

class ModelPlayback
{
public:
    void SetModel(std::shared_ptr<const HarborModel> model);
    void Move(float dt, bool moving, bool fast = false, float speed = 0);
    void Play(const std::string& clip);
    void Advance(float dt);
    void AdvanceThenIdle(float dt);
    void Render(
        Renderer& renderer,
        Vec3 position,
        float rotation,
        float hitFlash = 0,
        const CachedMesh* held = nullptr) const;

    explicit operator bool() const
    {
        return static_cast<bool>(m_model);
    }

private:
    void Start(const HarborModel::Clip* clip);
    std::shared_ptr<const HarborModel> m_model;
    const HarborModel::Clip* m_clip = nullptr;
    float m_time = 0;
    bool m_moving = false;
};

namespace HarborAssets
{
    struct PlayerShipAsset
    {
        CachedMesh ship;
        Vec3 helm{}, helmStand{};
        std::array<Vec3, 2> companions{};
        std::array<Vec2, 2> cabinBounds{}, helmBaseBounds{};
    };

    struct PirateShipAsset
    {
        CachedMesh ship, chest;
        std::vector<Vec2> deckHull;
        Vec3 loot{.65f, 1.07f, .4f};
        std::array<Vec3, 2> crew{{{-.65f, 1.05f, -1.1f}, {.65f, 1.05f, -1.1f}}};
    };

    struct IslandAsset
    {
        Mesh land, shoals;
        Vec3 harbor{};
    };

    CachedMesh Static(const std::string& id);
    std::shared_ptr<const HarborModel> Npc(IslandKey island, unsigned role);
    std::shared_ptr<const HarborModel> Monster(unsigned id);
    std::shared_ptr<const HarborModel> Marine(const std::string& id);
    std::shared_ptr<const HarborModel> Player();
    const PlayerShipAsset& PlayerShip();
    std::shared_ptr<const HarborModel> PirateCrew(unsigned index);
    const PirateShipAsset& PirateShip();
    std::shared_ptr<const IslandAsset> Island(unsigned id);
}
