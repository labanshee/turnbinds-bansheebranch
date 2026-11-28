#pragma once

#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include "common.hpp"
#include "game.hpp"
#include "mouse_move_state.hpp"

enum class Bind
{
    LEFT,
    RIGHT,
    SPEED,
    CYCLE,
    COUNT
};

struct EngineSettings
{
    int binds[std::to_underlying(Bind::COUNT)] = {};
    std::vector<double> yawspeeds;
    double sensitivity = 1.0;
    double anglespeedkey = 1.0;
    double yaw = 0.022;
    double rate = 1000.0;
    double sleep = 3500.0;
    bool enabled = false;
    bool game_only = false;
    std::vector<std::wstring> games;
};

enum class EngineStatus
{
    DISABLED,
    WAITING_FOR_GAME,
    CURSOR_VISIBLE,
    ACTIVE
};

// Runs the turning loop on its own thread, so that drawing the window can
// never get in the way of mouse timing.
struct Engine
{
    ~Engine()
    {
        stop();
    }

    void start()
    {
        if (thread_.joinable()) {
            return;
        }
        wake_ = CreateEventW(nullptr, false, false, nullptr);
        running_ = true;
        thread_ = std::thread([this] { run(); });
    }

    void stop()
    {
        if (!thread_.joinable()) {
            return;
        }
        running_ = false;
        SetEvent(wake_);
        thread_.join();
        CloseHandle(wake_);
    }

    void update(EngineSettings settings)
    {
        {
            std::lock_guard lock(mutex_);
            settings_ = std::move(settings);
        }
        ++generation_;
        if (wake_ != nullptr) {
            SetEvent(wake_);
        }
    }

    int current() const
    {
        return current_;
    }

    void set_current(int current)
    {
        current_ = current;
    }

    EngineStatus status() const
    {
        return status_;
    }

    bool turning() const
    {
        return turning_;
    }

private:
    void run()
    {
        using namespace common;

        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        win32::set_timer_resolution(1);

        EngineSettings settings;
        unsigned generation = 0;

        game::ForegroundProcess foreground;
        long long foreground_time = 0;
        bool in_game = false;

        bool active = false;
        std::array<bool, std::to_underlying(Bind::COUNT)> binds_down = {};
        MouseMoveState mouse_move_state;

        while (running_) {
            auto time = win32::performance_counter();

            if (generation != generation_) {
                std::lock_guard lock(mutex_);
                settings = settings_;
                generation = generation_;
                foreground_time = 0;
            }

            if (foreground_time == 0 || time - foreground_time >= win32::performance_counter_frequency() / 20) {
                foreground_time = time;
                in_game = !settings.game_only;
                if (!in_game) {
                    auto &process = foreground.poll();
                    for (auto &game : settings.games) {
                        in_game = in_game || (game == process);
                    }
                }
            }

            auto cursor_visible = win32::CursorVisibilityObserver::visible();
            auto prev_active = active;
            active =
                settings.enabled &&
                !settings.yawspeeds.empty() &&
                in_game &&
                !cursor_visible;

            status_ =
                !settings.enabled ? EngineStatus::DISABLED :
                !in_game ? EngineStatus::WAITING_FOR_GAME :
                cursor_visible ? EngineStatus::CURSOR_VISIBLE :
                EngineStatus::ACTIVE;

            if (!active) {
                turning_ = false;
                WaitForSingleObject(wake_, 30);
                continue;
            }

            decltype(binds_down) prev_binds_down;
            if (!prev_active) {
                for (int i = 0; i < std::size(binds_down); ++i) {
                    binds_down[i] = win32::is_key_down(settings.binds[i]);
                }
                prev_binds_down = binds_down;
            } else {
                prev_binds_down = binds_down;
                for (int i = 0; i < std::size(binds_down); ++i) {
                    binds_down[i] = win32::is_key_down(settings.binds[i]);
                }
            }

            int count = settings.yawspeeds.size();
            int current = current_;
            if (current < 0 || current >= count) {
                current = 0;
                current_ = current;
            }
            if (!prev_binds_down[std::to_underlying(Bind::CYCLE)] && binds_down[std::to_underlying(Bind::CYCLE)]) {
                current = (current + 1) % count;
                current_ = current;
            }

            auto amount = mouse_move_state.update(
                !prev_active,
                binds_down[std::to_underlying(Bind::LEFT)],
                binds_down[std::to_underlying(Bind::RIGHT)],
                binds_down[std::to_underlying(Bind::SPEED)],
                settings.rate,
                settings.yawspeeds[current],
                settings.anglespeedkey,
                settings.sensitivity,
                settings.yaw);
            if (amount != 0) {
                win32::move_mouse_by(amount, 0);
            }
            turning_ = (binds_down[std::to_underlying(Bind::LEFT)] != binds_down[std::to_underlying(Bind::RIGHT)]);

            win32::delay_execution_by(settings.sleep);
        }

        turning_ = false;
    }

    std::thread thread_;
    HANDLE wake_ = nullptr;
    std::atomic<bool> running_ = false;

    std::mutex mutex_;
    EngineSettings settings_;
    std::atomic<unsigned> generation_ = 1;

    std::atomic<int> current_ = 0;
    std::atomic<EngineStatus> status_ = EngineStatus::DISABLED;
    std::atomic<bool> turning_ = false;
};
