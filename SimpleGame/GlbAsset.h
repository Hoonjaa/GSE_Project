#pragma once
#include "Renderer.h"
#include <map>
#include <string>

namespace Glb
{
    enum class Property
    {
        Translation,
        Rotation,
        Scale
    };
    enum class Interpolation
    {
        Step,
        Linear,
        Cubic
    };

    struct Node
    {
        int parent = -1;
        std::array<float, 3> translation{}, scale{{1, 1, 1}};
        std::array<float, 4> rotation{{0, 0, 0, 1}};
        JointMatrix matrix{};
        bool hasMatrix = false;
    };

    struct Track
    {
        size_t node = 0;
        Property property = Property::Translation;
        Interpolation interpolation = Interpolation::Linear;
        std::vector<float> times;
        std::vector<std::array<float, 4>> values;
    };

    class Rig
    {
    public:
        void AddClip(std::string name, std::vector<Track> tracks);
        void Prepare();
        bool HasClip(const std::string& name) const;
        const JointPalette* Pose(const std::string& name, float seconds, bool loop) const;

        const JointPalette* Rest() const
        {
            return &m_rest;
        }

        std::vector<Node> nodes;
        std::vector<size_t> parentsFirst, joints;
        JointPalette inverseBind;

    private:
        struct Clip
        {
            float duration = 0;
            std::vector<Track> tracks;
            mutable std::map<unsigned, JointPalette> frames;
        };

        JointPalette Evaluate(const std::vector<Track>& tracks, float seconds) const;
        std::map<std::string, Clip> m_clips;
        JointPalette m_rest;
    };

    struct Part
    {
        Mesh vertices;
        std::vector<SkinInfluence> skin;
    };

    struct Asset
    {
        std::map<std::string, Part> parts;
        std::map<std::string, size_t> sockets;
        std::map<std::string, Vec3> markers;
        std::shared_ptr<Rig> rig;
        CachedMesh Combine(const std::vector<std::string>& names, const std::string& key) const;
    };

    CachedMesh Attach(Mesh vertices, const std::string& key, size_t joint);
    std::shared_ptr<const Asset> Load(const std::wstring& path);
}
