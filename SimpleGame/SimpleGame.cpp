/*
Copyright 2022 Lee Taek Hee (Tech University of Korea)

This program is free software: you can redistribute it and/or modify
it under the terms of the What The Hell License. Do it plz.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY.
*/
#include "stdafx.h"
#include "Renderer.h"
#define GLFW_INCLUDE_NONE
#include "Dependencies/GLFW/include/GLFW/glfw3.h"
#include "Prototype.h"
#include "FrameProfiler.h"
#include "Diagnostics.h"
#include "MonitorServer.h"
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

namespace
{
    using Clock = std::chrono::steady_clock;
    constexpr auto FrameInterval = std::chrono::milliseconds(16);
    std::unique_ptr<Renderer> renderer;
    std::unique_ptr<Prototype> game;
    FrameProfiler frameProfiler;
    MonitorServer monitor;
    Clock::time_point nextMonitorSample;

    void UpdateMonitor()
    {
        const auto now = Clock::now();
        if (monitor.Running() && now >= nextMonitorSample)
        {
            monitor.Publish(game->MonitorSnapshot());
            nextMonitorSample = now + std::chrono::seconds(1);
        }
    }

    void RenderScene(GLFWwindow* window)
    {
        frameProfiler.BeginFrame();
        game->Render(*renderer);
        frameProfiler.RenderFinished();
        glfwSwapBuffers(window);
        frameProfiler.EndFrame(*renderer, game->ActorCount(), game->LoadedChunkCount(), std::cout);
    }

    void Resize(GLFWwindow*, int width, int height)
    {
        if (width > 0 && height > 0 && (width != renderer->Width() || height != renderer->Height()))
        {
            renderer->Resize(width, height);
        }
    }

    unsigned char GameKey(int key)
    {
        if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z)
        {
            return static_cast<unsigned char>('a' + key - GLFW_KEY_A);
        }
        if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9)
        {
            return static_cast<unsigned char>('0' + key - GLFW_KEY_0);
        }
        if (key >= GLFW_KEY_KP_0 && key <= GLFW_KEY_KP_9)
        {
            return static_cast<unsigned char>('0' + key - GLFW_KEY_KP_0);
        }
        switch (key)
        {
            case GLFW_KEY_SPACE:
                return ' ';
            case GLFW_KEY_TAB:
                return '\t';
            case GLFW_KEY_ENTER:
            case GLFW_KEY_KP_ENTER:
                return '\r';
            case GLFW_KEY_MINUS:
            case GLFW_KEY_KP_SUBTRACT:
                return '-';
            case GLFW_KEY_KP_ADD:
                return '+';
            case GLFW_KEY_EQUAL:
                return '=';
            case GLFW_KEY_LEFT_BRACKET:
                return '[';
            case GLFW_KEY_RIGHT_BRACKET:
                return ']';
            default:
                return 0;
        }
    }

    void Key(GLFWwindow* window, int key, int, int action, int)
    {
        if (action == GLFW_REPEAT)
        {
            return;
        }
        if (const auto mapped = GameKey(key))
        {
            game->Key(mapped, action == GLFW_PRESS);
        }
        else if (action == GLFW_PRESS)
        {
            if (key == GLFW_KEY_ESCAPE)
            {
                game->Escape();
            }
            else if (key == GLFW_KEY_F10)
            {
                game->OpenTestPanel();
            }
            else if (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F8 && game->SelectTestIsland(key - GLFW_KEY_F1))
            {
                return;
            }
#ifdef _DEBUG
            else if (key >= GLFW_KEY_F6 && key <= GLFW_KEY_F8)
            {
                game->DebugSeaThreat(key - GLFW_KEY_F6 + 1);
            }
#endif
        }
        if (game->ExitRequested())
        {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
    }

    void Scroll(GLFWwindow*, double, double vertical)
    {
        if (vertical != 0)
        {
            game->Zoom(vertical > 0 ? 1 : -1);
        }
    }

    void Mouse(GLFWwindow* window, int button, int action, int)
    {
        if (button != GLFW_MOUSE_BUTTON_LEFT || action != GLFW_PRESS)
        {
            return;
        }
        int width, height;
        glfwGetWindowSize(window, &width, &height);
        if (width <= 0 || height <= 0)
        {
            return;
        }
        double x, y;
        glfwGetCursorPos(window, &x, &y);
        // GLFW reports window coordinates. The HUD and picking use framebuffer pixels.
        game->MouseAttack(
            static_cast<int>(x * renderer->Width() / width),
            static_cast<int>(y * renderer->Height() / height),
            *renderer);
        if (game->ExitRequested())
        {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
    }

    void ClearInputOnLeave(GLFWwindow*, int active)
    {
        if (!active)
        {
            game->ClearInput();
        }
    }

    void Iconify(GLFWwindow*, int iconified)
    {
        Diagnostics::Get().Event("window_iconified=" + std::to_string(iconified) + " fps_window_reset=1");
        frameProfiler.Reset();
        if (iconified)
        {
            game->ClearInput();
        }
    }

    void WaitForFrame(HANDLE timer, Clock::duration remaining)
    {
        if (timer)
        {
            using TimerTicks = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>;
            LARGE_INTEGER due{};
            due.QuadPart = -1 - std::chrono::duration_cast<TimerTicks>(remaining).count();
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            {
                const auto ready =
                    MsgWaitForMultipleObjectsEx(1, &timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (ready == WAIT_OBJECT_0 + 1)
                {
                    glfwPollEvents();
                }
                if (ready == WAIT_OBJECT_0 || ready == WAIT_OBJECT_0 + 1)
                {
                    return;
                }
            }
        }

        // GLFW's Win32 wait truncates its timeout to milliseconds.
        const double remainingMs = std::chrono::duration<double, std::milli>(remaining).count();
        glfwWaitEventsTimeout(std::ceil(remainingMs) / 1000.0);
    }

    void Run(GLFWwindow* window)
    {
        // Wait for the deadline or input without depending on the system's coarse default timer.
        HANDLE timer = CreateWaitableTimerExW(
            nullptr,
            nullptr,
            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_MODIFY_STATE | SYNCHRONIZE);
        const bool preciseFallback = !timer && timeBeginPeriod(1) == TIMERR_NOERROR;
        Diagnostics::Get().Event(
            timer ? "frame_wait=win32_high_resolution"
                  : (preciseFallback ? "frame_wait=glfw_1ms" : "frame_wait=glfw_system"));
        auto previousFrame = Clock::now();
        auto nextFrame = previousFrame;
        while (!glfwWindowShouldClose(window))
        {
            const auto now = Clock::now();
            if (now < nextFrame)
            {
                WaitForFrame(timer, nextFrame - now);
                continue;
            }
            glfwPollEvents();
            if (glfwWindowShouldClose(window))
            {
                break;
            }
            const auto updateStart = Clock::now();
            const double dt = std::chrono::duration<double>(updateStart - previousFrame).count();
            previousFrame = updateStart;
            // Include update and rendering in the frame budget. Late frames never queue catch-up work.
            nextFrame = updateStart + FrameInterval;
            game->Update(dt, renderer->Width(), renderer->Height());
            const auto updateTime = Clock::now() - updateStart;
            UpdateMonitor();

            if (!glfwGetWindowAttrib(window, GLFW_ICONIFIED))
            {
                frameProfiler.RecordUpdate(std::chrono::duration<double, std::milli>(updateTime).count());
                RenderScene(window);
            }
        }
        if (timer)
        {
            CloseHandle(timer);
        }
        if (preciseFallback)
        {
            timeEndPeriod(1);
        }
    }
}

int main()
{
    glfwSetErrorCallback(
        [](int code, const char* description)
        {
            std::cerr << "GLFW error " << code << ": " << description << '\n';
        });
    if (!glfwInit())
    {
        return 1;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_DOUBLEBUFFER, GLFW_TRUE);
    glfwWindowHint(GLFW_DEPTH_BITS, 24);
    glfwWindowHint(GLFW_SAMPLES, 4);
    glfwWindowHint(GLFW_POSITION_X, 80);
    glfwWindowHint(GLFW_POSITION_Y, 50);
    GLFWwindow* window =
        glfwCreateWindow(1280, 800, "Uncharted - OpenGL Rendering Prototype", nullptr, nullptr);
    if (!window)
    {
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(0);
    glewExperimental = GL_TRUE;
    const GLenum status = glewInit();
    if (status != GLEW_OK || !GLEW_VERSION_3_3)
    {
        std::cerr << "OpenGL 3.3 is required. GLEW: " << glewGetErrorString(status) << '\n';
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }
    // GLEW probes may leave GL_INVALID_ENUM on a core context.
    while (glGetError() != GL_NO_ERROR)
    {
    }
    std::cout
        << "OpenGL: " << glGetString(GL_VERSION) << "\n"
        << "WASD: move | Space: boost | E: board/helm/land | F: upgrade/fish | I: inventory | K: cargo\n"
        << "O: summon tornado | P: summon kraken | B: post processing\n"
        << "T: test map | Test map: F1-F8 islands, Y overview/detail\n"
        << "J: quests | M: chart | F10: test tools | Escape: menu\n"
        << "G: chunk grid | H: HUD | V: debug HUD | R: return home\n";
    auto glInfo = [](GLenum name)
    {
        const auto* value = glGetString(name);
        return value ? reinterpret_cast<const char*>(value) : "unavailable";
    };
    Diagnostics::Get().Event(
        std::string("GL vendor=") + glInfo(GL_VENDOR) + " renderer=" + glInfo(GL_RENDERER) +
        " version=" + glInfo(GL_VERSION));
    Diagnostics::Get().Event(
        std::string("window_backend=GLFW version=") + glfwGetVersionString() +
        " frame_budget_ms=" + std::to_string(FrameInterval.count()) + " swap_interval=0");

    int width, height;
    glfwGetFramebufferSize(window, &width, &height);
    renderer = std::make_unique<Renderer>(width, height);
    if (!renderer->IsInitialized())
    {
        std::cerr << "Renderer initialization failed. Check the shader error above.\n";
        renderer.reset();
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }
    game = std::make_unique<Prototype>();
    Diagnostics::Get().Event("terrain_seed=" + std::to_string(game->TerrainSeed()));
    game->Update(0, renderer->Width(), renderer->Height());
    monitor.Start();
    UpdateMonitor();

    glfwSetFramebufferSizeCallback(window, Resize);
    glfwSetKeyCallback(window, Key);
    glfwSetScrollCallback(window, Scroll);
    glfwSetMouseButtonCallback(window, Mouse);
    glfwSetCursorEnterCallback(window, ClearInputOnLeave);
    glfwSetWindowFocusCallback(window, ClearInputOnLeave);
    glfwSetWindowIconifyCallback(window, Iconify);
    Run(window);

    monitor.Stop();
    // GPU objects must be destroyed while GLFW's OpenGL context is still current.
    game.reset();
    renderer.reset();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
