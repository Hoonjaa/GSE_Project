#include "stdafx.h"
#include "Renderer.h"
#include "Diagnostics.h"
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <iostream>
#include <map>
#include <limits>
#include <algorithm>
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace
{
    GLuint LoadUiArt(const wchar_t* filename, UINT width, UINT height)
    {
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> pixels;
        const auto path = Diagnostics::ExecutableDirectory() + L"Assets\\UI\\teal-brass\\" + filename;
        UINT actualWidth = 0, actualHeight = 0;
        if (FAILED(CoCreateInstance(
                CLSID_WICImagingFactory,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(factory.GetAddressOf()))) ||
            FAILED(factory->CreateDecoderFromFilename(
                path.c_str(),
                nullptr,
                GENERIC_READ,
                WICDecodeMetadataCacheOnDemand,
                decoder.GetAddressOf())) ||
            FAILED(decoder->GetFrame(0, frame.GetAddressOf())) ||
            FAILED(frame->GetSize(&actualWidth, &actualHeight)) || actualWidth != width ||
            actualHeight != height || FAILED(factory->CreateFormatConverter(pixels.GetAddressOf())) ||
            FAILED(pixels->Initialize(
                frame.Get(),
                GUID_WICPixelFormat32bppRGBA,
                WICBitmapDitherTypeNone,
                nullptr,
                0,
                WICBitmapPaletteTypeCustom)))
        {
            return 0;
        }
        std::vector<BYTE> rgba(width * height * 4);
        if (FAILED(pixels->CopyPixels(nullptr, width * 4, static_cast<UINT>(rgba.size()), rgba.data())))
        {
            return 0;
        }
        GLuint texture = 0;
        glGenTextures(1, &texture);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        return texture;
    }
}

// Rasterize Windows Korean glyphs once, then draw their cached coverage in OpenGL.
// The bounded atlas can be recycled after pending vertices have been flushed.
struct FontAtlas
{
    enum
    {
        Size = 1024,
        Cell = 64,
        Columns = Size / Cell,
        Capacity = Columns * Columns
    };

    struct Glyph
    {
        float advance = 0, left = 0, top = 0, width = 0, height = 0;
        float u = 0, v = 0, U = 0, V = 0;
    };

    HDC dc = nullptr;
    HFONT font = nullptr;
    HGDIOBJ previousFont = nullptr;
    GLuint texture = 0;
    int ascent = 28;
    std::map<wchar_t, Glyph> glyphs;

    FontAtlas()
    {
        dc = CreateCompatibleDC(nullptr);
        if (!dc)
        {
            return;
        }
        font = CreateFontW(
            -28,
            0,
            0,
            0,
            FW_NORMAL,
            FALSE,
            FALSE,
            FALSE,
            HANGEUL_CHARSET,
            OUT_TT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE,
            L"Malgun Gothic");
        if (!font)
        {
            return;
        }
        previousFont = SelectObject(dc, font);
        if (!previousFont || previousFont == HGDI_ERROR)
        {
            return;
        }
        TEXTMETRICW metrics = {};
        if (!GetTextMetricsW(dc, &metrics))
        {
            return;
        }
        ascent = metrics.tmAscent;
        // Detect absent Korean coverage instead of silently displaying empty boxes.
        WORD index = 0xffff;
        if (GetGlyphIndicesW(dc, L"가", 1, &index, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR ||
            index == 0xffff)
        {
            return;
        }
        glGenTextures(1, &texture);
        if (!texture)
        {
            return;
        }
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        Reset();
    }

    ~FontAtlas()
    {
        if (texture)
        {
            glDeleteTextures(1, &texture);
        }
        if (dc && previousFont && previousFont != HGDI_ERROR)
        {
            SelectObject(dc, previousFont);
        }
        if (font)
        {
            DeleteObject(font);
        }
        if (dc)
        {
            DeleteDC(dc);
        }
    }

    void Reset()
    {
        glyphs.clear();
        std::vector<unsigned char> empty(Size * Size, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, Size, Size, 0, GL_RED, GL_UNSIGNED_BYTE, empty.data());
    }

    bool Full(wchar_t ch) const
    {
        return glyphs.size() >= Capacity && glyphs.find(ch) == glyphs.end();
    }

    Glyph Get(wchar_t ch)
    {
        auto found = glyphs.find(ch);
        if (found != glyphs.end())
        {
            return found->second;
        }
        const MAT2 identity = {{0, 1}, {0, 0}, {0, 0}, {0, 1}};
        GLYPHMETRICS metrics = {};
        DWORD count = GetGlyphOutlineW(dc, ch, GGO_GRAY8_BITMAP, &metrics, 0, nullptr, &identity);
        if (count == GDI_ERROR || metrics.gmBlackBoxX > Cell - 2 || metrics.gmBlackBoxY > Cell - 2)
        {
            if (ch != L'?')
            {
                return Get(L'?');
            }
            Glyph missing;
            missing.advance = 28;
            return missing;
        }
        std::vector<unsigned char> pixels(Cell * Cell, 0);
        if (count > 0)
        {
            std::vector<unsigned char> bitmap(count);
            if (GetGlyphOutlineW(dc, ch, GGO_GRAY8_BITMAP, &metrics, count, bitmap.data(), &identity) ==
                GDI_ERROR)
            {
                return ch != L'?' ? Get(L'?') : Glyph{};
            }
            const DWORD stride = (metrics.gmBlackBoxX + 3) & ~3u;
            for (DWORD y = 0; y < metrics.gmBlackBoxY; ++y)
            {
                for (DWORD x = 0; x < metrics.gmBlackBoxX; ++x)
                {
                    pixels[(y + 1) * Cell + x + 1] = static_cast<unsigned char>(
                        (std::min)(255u, static_cast<unsigned int>(bitmap[y * stride + x]) * 255u / 64u));
                }
            }
        }
        const int slot = static_cast<int>(glyphs.size());
        const int x = slot % Columns * Cell, y = slot / Columns * Cell;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, Cell, Cell, GL_RED, GL_UNSIGNED_BYTE, pixels.data());
        Glyph glyph;
        glyph.advance = static_cast<float>(metrics.gmCellIncX);
        glyph.left = static_cast<float>(metrics.gmptGlyphOrigin.x);
        glyph.top = static_cast<float>(ascent - metrics.gmptGlyphOrigin.y);
        glyph.width = static_cast<float>(metrics.gmBlackBoxX);
        glyph.height = static_cast<float>(metrics.gmBlackBoxY);
        glyph.u = (x + 1.f) / Size;
        glyph.v = (y + 1.f) / Size;
        glyph.U = (x + 1.f + glyph.width) / Size;
        glyph.V = (y + 1.f + glyph.height) / Size;
        glyphs.emplace(ch, glyph);
        return glyph;
    }
};

namespace
{
    constexpr float Pi = 3.14159265359f;

    Color Shade(Color c, float s)
    {
        return {c.r * s, c.g * s, c.b * s};
    }

    std::string ShaderSource(const wchar_t* name)
    {
        wchar_t executable[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
        if (!length || length >= MAX_PATH)
        {
            return {};
        }
        const std::wstring path(executable, length);
        const auto folder = path.substr(0, path.find_last_of(L"/\\") + 1);
        const std::wstring shaderPath = folder + L"Shaders\\" + name;
        std::ifstream file(shaderPath.c_str(), std::ios::binary);
        if (!file)
        {
            std::cerr << "Shader file missing beside executable. Rebuild to copy Shaders.\n";
            return {};
        }
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    GLuint Compile(GLenum type, const std::string& source)
    {
        if (source.empty())
        {
            return 0;
        }
        GLuint shader = glCreateShader(type);
        if (!shader)
        {
            return 0;
        }
        const char* text = source.c_str();
        glShaderSource(shader, 1, &text, nullptr);
        glCompileShader(shader);
        GLint success = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (!success)
        {
            char log[4096] = {};
            glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
            std::cerr << log << '\n';
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    GLuint LoadProgram(const wchar_t* vertexFile, const wchar_t* fragmentFile)
    {
        const GLuint vs = Compile(GL_VERTEX_SHADER, ShaderSource(vertexFile));
        const GLuint fs = Compile(GL_FRAGMENT_SHADER, ShaderSource(fragmentFile));
        GLuint result = 0;
        if (vs && fs)
        {
            GLuint program = glCreateProgram();
            if (program)
            {
                glAttachShader(program, vs);
                glAttachShader(program, fs);
                glLinkProgram(program);
                GLint success = GL_FALSE;
                glGetProgramiv(program, GL_LINK_STATUS, &success);
                if (success)
                {
                    result = program;
                }
                else
                {
                    char log[4096] = {};
                    glGetProgramInfoLog(program, sizeof(log), nullptr, log);
                    std::cerr << log << '\n';
                    glDeleteProgram(program);
                }
            }
        }
        if (vs)
        {
            glDeleteShader(vs);
        }
        if (fs)
        {
            glDeleteShader(fs);
        }
        return result;
    }

    float LinearColor(float value)
    {
        return value <= .04045f ? value / 12.92f : std::pow((value + .055f) / 1.055f, 2.4f);
    }

}

namespace Geometry
{
    void Triangle(Mesh& m, Vec3 a, Vec3 b, Vec3 c, Color col)
    {
        m.push_back({a, col});
        m.push_back({b, col});
        m.push_back({c, col});
    }

    void Quad(Mesh& m, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Color col)
    {
        Triangle(m, a, b, c, col);
        Triangle(m, a, c, d, col);
    }

    void Box(Mesh& m, Vec3 p, Vec3 s, Color c)
    {
        float x = p.x, y = p.y, z = p.z, X = x + s.x, Y = y + s.y, Z = z + s.z;
        Quad(m, {x, Y, z}, {X, Y, z}, {X, Y, Z}, {x, Y, Z}, c);
        Quad(m, {x, y, z}, {X, y, z}, {X, Y, z}, {x, Y, z}, Shade(c, .72f));
        Quad(m, {x, y, Z}, {X, y, Z}, {X, Y, Z}, {x, Y, Z}, Shade(c, .88f));
        Quad(m, {x, y, z}, {x, y, Z}, {x, Y, Z}, {x, Y, z}, Shade(c, .65f));
        Quad(m, {X, y, z}, {X, y, Z}, {X, Y, Z}, {X, Y, z}, Shade(c, .8f));
    }

    void Cone(Mesh& m, Vec3 p, float r, float h, Color c, int sides)
    {
        for (int i = 0; i < sides; ++i)
        {
            float a = 2 * Pi * i / sides, b = 2 * Pi * (i + 1) / sides;
            Triangle(
                m,
                {p.x + r * std::cos(a), p.y, p.z + r * std::sin(a)},
                {p.x, p.y + h, p.z},
                {p.x + r * std::cos(b), p.y, p.z + r * std::sin(b)},
                Shade(c, .75f + .25f * (.5f + .5f * std::cos(a))));
        }
    }

    void Disc(Mesh& m, Vec3 p, float r, Color c, int sides)
    {
        for (int i = 0; i < sides; ++i)
        {
            float a = 2 * Pi * i / sides, b = 2 * Pi * (i + 1) / sides;
            Triangle(
                m,
                p,
                {p.x + r * std::cos(a), p.y, p.z + r * std::sin(a)},
                {p.x + r * std::cos(b), p.y, p.z + r * std::sin(b)},
                c);
        }
    }
}

Renderer::Renderer(int w, int h) : m_width(w), m_height(h)
{
    m_program = LoadProgram(L"SolidRect.vs", L"SolidRect.fs");
    m_worldProgram = LoadProgram(L"World.vs", L"World.fs");
    if (!m_program || !m_worldProgram)
    {
        return;
    }
    m_worldProjection = glGetUniformLocation(m_worldProgram, "u_ProjectionScale");
    m_worldHdr = glGetUniformLocation(m_worldProgram, "u_HdrScene");
    m_worldIntensity = glGetUniformLocation(m_worldProgram, "u_SceneIntensity");
    m_worldLight = glGetUniformLocation(m_worldProgram, "u_SceneLight");
    glUseProgram(m_worldProgram);
    glUniform1i(glGetUniformLocation(m_worldProgram, "u_JointMatrices"), 3);
    GLint maxTexels = 0;
    glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE, &maxTexels);
    glGenTextures(1, &m_skinTexture);
    glGenBuffers(1, &m_skinBuffer);
    if (m_skinTexture && m_skinBuffer)
    {
        m_jointCapacity = static_cast<size_t>(maxTexels) / 4;
        glBindBuffer(GL_TEXTURE_BUFFER, m_skinBuffer);
        glBufferData(GL_TEXTURE_BUFFER, sizeof(JointMatrix), nullptr, GL_STREAM_DRAW);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_BUFFER, m_skinTexture);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, m_skinBuffer);
        glActiveTexture(GL_TEXTURE0);
    }
    glGenVertexArrays(1, &m_vao);
    glGenBuffers(1, &m_vbo);
    glGenBuffers(1, &m_instanceVbo);
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(
        0,
        3,
        GL_FLOAT,
        GL_FALSE,
        sizeof(Vertex),
        reinterpret_cast<void*>(offsetof(Vertex, position)));
    glVertexAttribPointer(
        1,
        3,
        GL_FLOAT,
        GL_FALSE,
        sizeof(Vertex),
        reinterpret_cast<void*>(offsetof(Vertex, color)));
    glVertexAttribPointer(
        2,
        2,
        GL_FLOAT,
        GL_FALSE,
        sizeof(Vertex),
        reinterpret_cast<void*>(offsetof(Vertex, uv)));
    m_font.reset(new FontAtlas());
    m_fontReady = m_font->texture != 0;
    if (!m_fontReady)
    {
        std::cerr << "Korean font initialization failed. Install the Windows Malgun Gothic font.\n";
    }
    glUseProgram(m_program);
    glUniform1i(glGetUniformLocation(m_program, "u_Font"), 0);
    glUniform1i(glGetUniformLocation(m_program, "u_Panel"), 1);
    glUniform1i(glGetUniformLocation(m_program, "u_Compass"), 2);
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE)
    {
        m_uiArt[0] = LoadUiArt(L"panel.png", 746, 271);
        m_uiArt[1] = LoadUiArt(L"compass.png", 251, 256);
        if (SUCCEEDED(apartment))
        {
            CoUninitialize();
        }
    }
    if (!HasArt(UiArt::Panel) || !HasArt(UiArt::Compass))
    {
        Diagnostics::Get().Event("ui_art_missing expected=Assets/UI/teal-brass");
    }
    m_post.reset(new PostProcessing(
        LoadProgram(L"PostProcess.vs", L"PostProcess.fs"),
        LoadProgram(L"PostProcess.vs", L"Blur.fs")));
    glUseProgram(m_program);
    m_batch.reserve(300000);
    Resize(w, h);
}

Renderer::~Renderer()
{
    glDeleteTextures(static_cast<GLsizei>(m_uiArt.size()), m_uiArt.data());
    for (const auto& entry : m_meshCache)
    {
        glDeleteBuffers(1, &entry.second.vbo);
        glDeleteBuffers(1, &entry.second.skinVbo);
        glDeleteVertexArrays(1, &entry.second.vao);
    }
    if (m_worldProgram)
    {
        glDeleteProgram(m_worldProgram);
    }
    glDeleteTextures(1, &m_skinTexture);
    glDeleteBuffers(1, &m_skinBuffer);
    if (m_instanceVbo)
    {
        glDeleteBuffers(1, &m_instanceVbo);
    }
    m_font.reset();
    m_post.reset();
    if (m_vbo)
    {
        glDeleteBuffers(1, &m_vbo);
    }
    if (m_vao)
    {
        glDeleteVertexArrays(1, &m_vao);
    }
    if (m_program)
    {
        glDeleteProgram(m_program);
    }
}

void Renderer::Resize(int w, int h)
{
    m_width = w > 0 ? w : 1;
    m_height = h > 0 ? h : 1;
    if (m_post)
    {
        m_post->Resize(m_width, m_height);
    }
    glViewport(0, 0, m_width, m_height);
}

void Renderer::SetPostProcessing(const PostProcessingSettings& settings)
{
    m_postSettings = settings;
    auto bounded = [](float value, float fallback, float low, float high)
    {
        if (!std::isfinite(value))
        {
            value = fallback;
        }
        return (std::max)(low, (std::min)(high, value));
    };
    m_postSettings.exposure = bounded(settings.exposure, 1.f, .1f, 4.f);
    m_postSettings.sceneIntensity = bounded(settings.sceneIntensity, 2.f, .1f, 8.f);
    m_postSettings.vignetteStrength = bounded(settings.vignetteStrength, .24f, 0.f, .8f);
    m_postSettings.blurRadius = bounded(settings.blurRadius, 3.f, 0.f, 12.f);
    m_postSettings.blurStrength = bounded(settings.blurStrength, .85f, 0.f, 1.f);
    m_postSettings.blurStart = bounded(settings.blurStart, .42f, 0.f, .95f);
    m_postSettings.blurEnd = bounded(settings.blurEnd, .98f, m_postSettings.blurStart + .01f, 1.5f);
}

void Renderer::SetSceneLight(float brightness)
{
    m_sceneLight = std::isfinite(brightness) ? (std::max)(.1f, (std::min)(1.5f, brightness)) : 1.f;
}

void Renderer::Begin(float zoom)
{
    m_statistics.Reset();
    m_batchRecords.clear();
    // Unloaded chunks must not retain GPU memory in an endlessly growing world.
    for (auto it = m_meshCache.begin(); it != m_meshCache.end();)
    {
        if (it->first.expired())
        {
            Diagnostics::Get().Event(
                "gpu_cache_evict id=" + std::to_string(it->second.id) + " asset=" + it->second.name);
            glDeleteBuffers(1, &it->second.vbo);
            glDeleteBuffers(1, &it->second.skinVbo);
            glDeleteVertexArrays(1, &it->second.vao);
            it = m_meshCache.erase(it);
            ++m_statistics.gpuCacheEvictions;
        }
        else
        {
            ++it;
        }
    }
    m_zoom = zoom;
    m_batch.clear();
    m_triangleCount = 0;
    m_overlay = false;
    m_hdrScene = m_postSettings.enabled && PostProcessingAvailable();
    glDisable(GL_FRAMEBUFFER_SRGB);
    if (m_hdrScene)
    {
        m_post->BeginScene();
        glClearColor(
            LinearColor(.055f) * m_postSettings.sceneIntensity * m_sceneLight,
            LinearColor(.40f) * m_postSettings.sceneIntensity * m_sceneLight,
            LinearColor(.51f) * m_postSettings.sceneIntensity * m_sceneLight,
            1);
    }
    else
    {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, m_width, m_height);
        glClearColor(.055f * m_sceneLight, .40f * m_sceneLight, .51f * m_sceneLight, 1);
    }
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
}

void Renderer::Submit(const Mesh& mesh, Vec3 o, float rotation)
{
    m_statistics.dynamicVertices += mesh.size();
    const float c = std::cos(rotation), s = std::sin(rotation);
    for (const Vertex& v : mesh)
    {
        const float x = v.position.x * c - v.position.z * s + o.x;
        const float z = v.position.x * s + v.position.z * c + o.z;
        const float y = v.position.y + o.y;
        // Orthographic isometric basis. Relative coordinates avoid float drift.
        Vec3 clip = {
            (x - z) * .70710678f * m_zoom * 2 / m_width,
            (y * .81649658f - (x + z) * .40824829f) * m_zoom * 2 / m_height,
            -(x + y + z) * .57735027f / 2048.f};
        m_batch.push_back({clip, v.color});
    }
}

void Renderer::Submit(const CachedMesh& mesh, Vec3 offset, float rotation)
{
    Submit(mesh, offset, rotation, {1, 1, 1}, MeshAnimation::None, 0);
}

void Renderer::Submit(
    const CachedMesh& mesh,
    Vec3 offset,
    float rotation,
    Vec3 scale,
    MeshAnimation animation,
    float animationTime,
    const JointPalette* pose)
{
    if (!mesh.m_vertices || mesh.m_vertices->empty())
    {
        return;
    }
    // UI is order-dependent: do not sort cached geometry across UI batches.
    if (m_overlay)
    {
        Flush();
    }
    const MeshKey key(mesh.m_vertices);
    auto found = m_meshCache.find(key);
    if (found == m_meshCache.end())
    {
        GpuMesh gpu;
        gpu.id = m_nextMeshId++;
        gpu.name = mesh.m_name;
        found = m_meshCache.emplace(key, std::move(gpu)).first;
        ++m_statistics.gpuCacheMisses;
    }
    else
    {
        ++m_statistics.gpuCacheHits;
    }
    auto& gpu = found->second;
    if (gpu.instances.empty())
    {
        gpu.pendingOwner = mesh.m_vertices;
        gpu.pendingSkin = mesh.m_skin;
        m_pendingOrder.push_back(key);
    }
    MeshInstance instance;
    instance.offset = offset;
    instance.rotation = {std::cos(rotation), std::sin(rotation)};
    instance.scale = scale;
    instance.animation = {static_cast<float>(animation), animationTime};
    if (mesh.m_skin && pose && !pose->empty())
    {
        const auto foundPose = m_paletteBases.find(pose);
        if (foundPose != m_paletteBases.end())
        {
            instance.paletteBase = foundPose->second;
        }
        else if (pose->size() <= m_jointCapacity - m_jointUpload.size())
        {
            instance.paletteBase = static_cast<float>(m_jointUpload.size());
            m_paletteBases.emplace(pose, instance.paletteBase);
            m_jointUpload.insert(m_jointUpload.end(), pose->begin(), pose->end());
        }
    }
    gpu.instances.push_back(instance);
    ++m_statistics.submissions;
    if (m_overlay)
    {
        FlushWorld();
    }
}

void Renderer::FlushWorld()
{
    if (m_pendingOrder.empty())
    {
        return;
    }
    glUseProgram(m_worldProgram);
    glUniform2f(m_worldProjection, m_zoom * 2 / m_width, m_zoom * 2 / m_height);
    glUniform1i(m_worldHdr, m_hdrScene && !m_overlay);
    glUniform1f(m_worldIntensity, m_postSettings.sceneIntensity);
    glUniform1f(m_worldLight, m_overlay ? 1.f : m_sceneLight);
    if (!m_jointUpload.empty())
    {
        const auto bytes = m_jointUpload.size() * sizeof(JointMatrix);
        glBindBuffer(GL_TEXTURE_BUFFER, m_skinBuffer);
        glBufferData(GL_TEXTURE_BUFFER, static_cast<GLsizeiptr>(bytes), m_jointUpload.data(), GL_STREAM_DRAW);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_BUFFER, m_skinTexture);
        glActiveTexture(GL_TEXTURE0);
        m_statistics.streamUploadBytes += bytes;
    }
    for (const auto& key : m_pendingOrder)
    {
        auto& gpu = m_meshCache.find(key)->second;
        if (!gpu.vao)
        {
            glGenVertexArrays(1, &gpu.vao);
            glGenBuffers(1, &gpu.vbo);
            if (gpu.pendingSkin)
            {
                glGenBuffers(1, &gpu.skinVbo);
            }
            if (!gpu.vao || !gpu.vbo || (gpu.pendingSkin && !gpu.skinVbo))
            {
                glDeleteVertexArrays(1, &gpu.vao);
                glDeleteBuffers(1, &gpu.vbo);
                glDeleteBuffers(1, &gpu.skinVbo);
                gpu.vao = gpu.vbo = gpu.skinVbo = 0;
                std::cerr << "Mesh GPU allocation failed: " << gpu.name << '\n';
                Diagnostics::Get().Event(
                    "gpu_mesh_allocation_failed id=" + std::to_string(gpu.id) + " asset=" + gpu.name);
                gpu.instances.clear();
                gpu.pendingOwner.reset();
                gpu.pendingSkin.reset();
                continue;
            }
            gpu.count = static_cast<GLsizei>(gpu.pendingOwner->size());
            glBindVertexArray(gpu.vao);
            glBindBuffer(GL_ARRAY_BUFFER, gpu.vbo);
            const auto bytes = gpu.pendingOwner->size() * sizeof(Vertex);
            glBufferData(
                GL_ARRAY_BUFFER,
                static_cast<GLsizeiptr>(bytes),
                gpu.pendingOwner->data(),
                GL_STATIC_DRAW);
            m_statistics.staticUploadBytes += bytes;
            Diagnostics::Get().Event(
                "gpu_mesh_upload id=" + std::to_string(gpu.id) + " asset=" + gpu.name +
                " vertices=" + std::to_string(gpu.count) + " bytes=" + std::to_string(bytes));
            auto attribute = [](GLuint location, GLint count, GLsizei stride, size_t offset, GLuint divisor)
            {
                glEnableVertexAttribArray(location);
                glVertexAttribPointer(
                    location,
                    count,
                    GL_FLOAT,
                    GL_FALSE,
                    stride,
                    reinterpret_cast<void*>(offset));
                glVertexAttribDivisor(location, divisor);
            };
            attribute(0, 3, sizeof(Vertex), offsetof(Vertex, position), 0);
            attribute(1, 3, sizeof(Vertex), offsetof(Vertex, color), 0);
            attribute(2, 2, sizeof(Vertex), offsetof(Vertex, uv), 0);
            if (gpu.pendingSkin)
            {
                glBindBuffer(GL_ARRAY_BUFFER, gpu.skinVbo);
                const auto skinBytes = gpu.pendingSkin->size() * sizeof(SkinInfluence);
                glBufferData(
                    GL_ARRAY_BUFFER,
                    static_cast<GLsizeiptr>(skinBytes),
                    gpu.pendingSkin->data(),
                    GL_STATIC_DRAW);
                attribute(7, 4, sizeof(SkinInfluence), offsetof(SkinInfluence, joints), 0);
                attribute(8, 4, sizeof(SkinInfluence), offsetof(SkinInfluence, weights), 0);
                m_statistics.staticUploadBytes += skinBytes;
            }
            glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
            attribute(3, 3, sizeof(MeshInstance), offsetof(MeshInstance, offset), 1);
            attribute(4, 2, sizeof(MeshInstance), offsetof(MeshInstance, rotation), 1);
            attribute(5, 3, sizeof(MeshInstance), offsetof(MeshInstance, scale), 1);
            attribute(6, 2, sizeof(MeshInstance), offsetof(MeshInstance, animation), 1);
            attribute(9, 1, sizeof(MeshInstance), offsetof(MeshInstance, paletteBase), 1);
        }
        glBindVertexArray(gpu.vao);
        glBindBuffer(GL_ARRAY_BUFFER, m_instanceVbo);
        const auto bytes = gpu.instances.size() * sizeof(MeshInstance);
        // Orphan the previous instance payload; static vertex buffers remain untouched.
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), gpu.instances.data(), GL_STREAM_DRAW);
        m_statistics.instanceUploadBytes += bytes;
        m_statistics.instances += gpu.instances.size();
        m_statistics
            .DrawInstances(GL_TRIANGLES, gpu.count, static_cast<GLsizei>(gpu.instances.size()), m_overlay);
        m_triangleCount += static_cast<size_t>(gpu.count) / 3 * gpu.instances.size();
        m_batchRecords.push_back({gpu.id, gpu.name, static_cast<size_t>(gpu.count), gpu.instances.size()});
        gpu.instances.clear();
        gpu.pendingOwner.reset();
        gpu.pendingSkin.reset();
    }
    m_pendingOrder.clear();
    m_jointUpload.clear();
    m_paletteBases.clear();
}

Vec2 Renderer::Project(Vec3 p) const
{
    return {
        m_width * .5f + (p.x - p.z) * .70710678f * m_zoom,
        m_height * .5f - (p.y * .81649658f - (p.x + p.z) * .40824829f) * m_zoom};
}

Vec3 Renderer::ScreenGround(int x, int y, float height) const
{
    const float horizontal = (x - m_width * .5f) / m_zoom;
    const float vertical = (m_height * .5f - y) / m_zoom;
    const float sum = (height * .81649658f - vertical) / .40824829f;
    const float difference = horizontal / .70710678f;
    return {(sum + difference) * .5f, height, (sum - difference) * .5f};
}

void Renderer::Flush()
{
    if (m_batch.empty())
    {
        return;
    }
    glUseProgram(m_program);
    glUniform1i(glGetUniformLocation(m_program, "u_HdrScene"), m_hdrScene && !m_overlay);
    glUniform1f(glGetUniformLocation(m_program, "u_SceneIntensity"), m_postSettings.sceneIntensity);
    glUniform1f(glGetUniformLocation(m_program, "u_SceneLight"), m_overlay ? 1.f : m_sceneLight);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_font ? m_font->texture : 0);
    if (m_overlay)
    {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, m_uiArt[0]);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, m_uiArt[1]);
        glActiveTexture(GL_TEXTURE0);
    }
    glBindVertexArray(m_vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(
        GL_ARRAY_BUFFER,
        static_cast<GLsizeiptr>(m_batch.size() * sizeof(Vertex)),
        m_batch.data(),
        GL_STREAM_DRAW);
    m_statistics.streamUploadBytes += m_batch.size() * sizeof(Vertex);
    if (m_overlay)
    {
        m_statistics.uiVertices += m_batch.size();
    }
    m_statistics.DrawStream(GL_TRIANGLES, 0, static_cast<GLsizei>(m_batch.size()), m_overlay);
    m_triangleCount += m_batch.size() / 3;
    m_batch.clear();
}

void Renderer::PresentScene()
{
    if (m_overlay)
    {
        return;
    }
    FlushWorld();
    Flush();
    if (m_hdrScene)
    {
        m_post->Composite(m_postSettings, m_statistics);
    }
    m_overlay = true;
}

void Renderer::BeginOverlay()
{
    PresentScene();
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::Panel(float x, float y, float w, float h, Color c)
{
    const float l = 2 * x / m_width - 1, r = 2 * (x + w) / m_width - 1;
    const float t = 1 - 2 * y / m_height, b = 1 - 2 * (y + h) / m_height;
    Geometry::Quad(m_batch, {l, t, 0}, {r, t, 0}, {r, b, 0}, {l, b, 0}, c);
}

void Renderer::DimOverlay(float opacity)
{
    const Vertex a{{-1, 1, 0}, {}, {-1, opacity}}, b{{1, 1, 0}, {}, {-1, opacity}};
    const Vertex c{{1, -1, 0}, {}, {-1, opacity}}, d{{-1, -1, 0}, {}, {-1, opacity}};
    m_batch.insert(m_batch.end(), {a, b, c, a, c, d});
}

void Renderer::Sprite(UiArt art, float x, float y, float w, float h, Vec2 uvMin, Vec2 uvMax)
{
    if (!HasArt(art))
    {
        return;
    }
    const float l = 2 * x / m_width - 1, r = 2 * (x + w) / m_width - 1;
    const float t = 1 - 2 * y / m_height, b = 1 - 2 * (y + h) / m_height;
    const float band = art == UiArt::Panel ? 2.f : 4.f;
    const Color white{1, 1, 1};
    const Vertex a{{l, t, 0}, white, {band + uvMin.x, uvMin.y}};
    const Vertex e{{r, t, 0}, white, {band + uvMax.x, uvMin.y}};
    const Vertex f{{r, b, 0}, white, {band + uvMax.x, uvMax.y}};
    const Vertex d{{l, b, 0}, white, {band + uvMin.x, uvMax.y}};
    m_batch.insert(m_batch.end(), {a, e, f, a, f, d});
}

void Renderer::Text(
    float x,
    float y,
    const std::string& text,
    Color c,
    float scale,
    float maxWidth,
    float maxHeight)
{
    if (!m_fontReady || text.empty() || scale <= 0 ||
        text.size() > static_cast<size_t>((std::numeric_limits<int>::max)()))
    {
        return;
    }
    const int length = MultiByteToWideChar(
        CP_UTF8,
        MB_ERR_INVALID_CHARS,
        text.data(),
        static_cast<int>(text.size()),
        nullptr,
        0);
    if (length <= 0)
    {
        std::cerr << "Text requires valid UTF-8 input.\n";
        return;
    }
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(
        CP_UTF8,
        MB_ERR_INVALID_CHARS,
        text.data(),
        static_cast<int>(text.size()),
        &wide[0],
        length);
    const float bottom = maxHeight > 0 ? (std::min)(float(m_height), y + maxHeight) : float(m_height);
    const float factor = scale * 9.f / 28.f;
    const float left = x,
                right = maxWidth > 0 ? (std::min)(x + maxWidth, float(m_width - 8)) : float(m_width - 8);
    for (size_t i = 0; i < wide.size(); ++i)
    {
        wchar_t ch = wide[i];
        if (ch == L'\r')
        {
            continue;
        }
        if (ch == L'\n')
        {
            x = left;
            y += 12 * scale;
            continue;
        }
        if (ch == L'\t')
        {
            ch = L' ';
        }
        // The prototype supports Korean/BMP glyphs; replace one supplementary code point once.
        if (ch >= 0xd800 && ch <= 0xdbff)
        {
            if (i + 1 < wide.size() && wide[i + 1] >= 0xdc00 && wide[i + 1] <= 0xdfff)
            {
                ++i;
            }
            ch = L'?';
        }
        if (m_font->Full(ch))
        {
            Flush();
            m_font->Reset();
        }
        const auto glyph = m_font->Get(ch);
        const float advance = glyph.advance * factor;
        if (x + advance > right)
        {
            if (maxWidth <= 0 || advance > right - left)
            {
                break;
            }
            x = left;
            y += 12 * scale;
        }
        if (y + 9 * scale > bottom)
        {
            break;
        }
        if (glyph.width > 0 && glyph.height > 0)
        {
            const float l = 2 * (x + glyph.left * factor) / m_width - 1;
            const float r = l + 2 * glyph.width * factor / m_width;
            const float t = 1 - 2 * (y + glyph.top * factor) / m_height;
            const float b = t - 2 * glyph.height * factor / m_height;
            const Vertex a = {{l, t, 0}, c, {glyph.u, glyph.v}}, d = {{l, b, 0}, c, {glyph.u, glyph.V}};
            const Vertex e = {{r, t, 0}, c, {glyph.U, glyph.v}}, f = {{r, b, 0}, c, {glyph.U, glyph.V}};
            m_batch.insert(m_batch.end(), {a, e, f, a, f, d});
        }
        x += advance;
    }
}

void Renderer::End()
{
    PresentScene();
    Flush();
}
