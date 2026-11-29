#include "stdafx.h"
#include "GlbAsset.h"
#include <algorithm>
#include <cmath>

namespace
{
    using Value = std::array<float, 4>;
    constexpr float SampleRate = 30.f;

    Value Normalize(Value q)
    {
        const float length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        if (length <= 1e-8f)
        {
            return {{0, 0, 0, 1}};
        }
        for (auto& x : q)
        {
            x /= length;
        }
        return q;
    }

    Value Slerp(const Value& a, Value b, float t)
    {
        float dot = 0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            dot += a[i] * b[i];
        }
        if (dot < 0)
        {
            dot = -dot;
            for (auto& component : b)
            {
                component = -component;
            }
        }
        float from = 1 - t, to = t;
        if (dot < .9995f)
        {
            const float arc = std::acos(dot);
            const float divisor = std::sin(arc);
            from = std::sin((1 - t) * arc) / divisor;
            to = std::sin(t * arc) / divisor;
        }
        for (size_t i = 0; i < a.size(); ++i)
        {
            b[i] = a[i] * from + b[i] * to;
        }
        return Normalize(b);
    }

    Value Sample(const Glb::Track& track, float time)
    {
        const bool cubic = track.interpolation == Glb::Interpolation::Cubic;
        const auto value = [&](size_t i) -> const Value&
        {
            return track.values[cubic ? i * 3 + 1 : i];
        };
        const auto next = std::upper_bound(track.times.begin(), track.times.end(), time);
        if (next == track.times.begin())
        {
            return value(0);
        }
        if (next == track.times.end())
        {
            return value(track.times.size() - 1);
        }
        const size_t right = static_cast<size_t>(next - track.times.begin()), left = right - 1;
        if (track.interpolation == Glb::Interpolation::Step)
        {
            return value(left);
        }
        const float span = track.times[right] - track.times[left];
        const float t = (time - track.times[left]) / span;
        const auto& a = value(left);
        const auto& b = value(right);
        if (!cubic && track.property == Glb::Property::Rotation)
        {
            return Slerp(a, b, t);
        }
        Value result{};
        for (size_t i = 0; i < result.size(); ++i)
        {
            if (cubic)
            {
                const float t2 = t * t, t3 = t2 * t;
                result[i] = (2 * t3 - 3 * t2 + 1) * a[i] +
                            (t3 - 2 * t2 + t) * span * track.values[left * 3 + 2][i] +
                            (-2 * t3 + 3 * t2) * b[i] + (t3 - t2) * span * track.values[right * 3][i];
            }
            else
            {
                result[i] = a[i] + (b[i] - a[i]) * t;
            }
        }
        return track.property == Glb::Property::Rotation ? Normalize(result) : result;
    }

    JointMatrix Local(const Glb::Node& node)
    {
        if (node.hasMatrix)
        {
            return node.matrix;
        }
        const auto q = Normalize(node.rotation);
        const float x = q[0], y = q[1], z = q[2], w = q[3];
        const auto& s = node.scale;
        const auto& t = node.translation;
        return {
            {(1 - 2 * (y * y + z * z)) * s[0],
             2 * (x * y + w * z) * s[0],
             2 * (x * z - w * y) * s[0],
             0,
             2 * (x * y - w * z) * s[1],
             (1 - 2 * (x * x + z * z)) * s[1],
             2 * (y * z + w * x) * s[1],
             0,
             2 * (x * z + w * y) * s[2],
             2 * (y * z - w * x) * s[2],
             (1 - 2 * (x * x + y * y)) * s[2],
             0,
             t[0],
             t[1],
             t[2],
             1}};
    }

    JointMatrix Multiply(const JointMatrix& lhs, const JointMatrix& rhs)
    {
        JointMatrix result{};
        for (size_t column = 0; column < 16; column += 4)
        {
            for (size_t row = 0; row < 4; ++row)
            {
                for (size_t k = 0; k < 4; ++k)
                {
                    result[column + row] += lhs[k * 4 + row] * rhs[column + k];
                }
            }
        }
        return result;
    }
}

JointPalette Glb::Rig::Evaluate(const std::vector<Track>& tracks, float seconds) const
{
    auto local = nodes;
    for (const auto& track : tracks)
    {
        const auto value = Sample(track, seconds);
        auto& node = local[track.node];
        switch (track.property)
        {
            case Property::Translation:
                std::copy_n(value.begin(), 3, node.translation.begin());
                break;
            case Property::Rotation:
                node.rotation = value;
                break;
            case Property::Scale:
                std::copy_n(value.begin(), 3, node.scale.begin());
                break;
        }
    }
    JointPalette world(nodes.size());
    for (auto id : parentsFirst)
    {
        const auto matrix = Local(local[id]);
        const int parent = local[id].parent;
        world[id] = parent >= 0 ? Multiply(world[parent], matrix) : matrix;
    }
    JointPalette pose;
    pose.reserve(joints.size());
    for (size_t i = 0; i < joints.size(); ++i)
    {
        pose.push_back(Multiply(world[joints[i]], inverseBind[i]));
    }
    return pose;
}

void Glb::Rig::AddClip(std::string name, std::vector<Track> tracks)
{
    Clip clip;
    for (const auto& track : tracks)
    {
        clip.duration = (std::max)(clip.duration, track.times.back());
    }
    clip.tracks = std::move(tracks);
    m_clips.emplace(std::move(name), std::move(clip));
}

void Glb::Rig::Prepare()
{
    m_rest = Evaluate({}, 0);
}

bool Glb::Rig::HasClip(const std::string& name) const
{
    return m_clips.find(name) != m_clips.end();
}

const JointPalette* Glb::Rig::Pose(const std::string& name, float seconds, bool loop) const
{
    const auto found = m_clips.find(name);
    if (found == m_clips.end())
    {
        return &m_rest;
    }
    const auto& clip = found->second;
    const float time = std::isfinite(seconds) ? (std::max)(0.f, seconds) : 0.f;
    const float at =
        loop && clip.duration > 0 ? std::fmod(time, clip.duration) : (std::min)(clip.duration, time);
    // Preserve the exact last pose of one-shot clips even when the duration is off the sample grid.
    const auto frame = static_cast<unsigned>(
        at == clip.duration ? std::ceil(at * SampleRate) : std::floor(at * SampleRate + .0001f));
    auto cached = clip.frames.find(frame);
    if (cached == clip.frames.end())
    {
        cached =
            clip.frames.emplace(frame, Evaluate(clip.tracks, (std::min)(clip.duration, frame / SampleRate)))
                .first;
    }
    return &cached->second;
}
