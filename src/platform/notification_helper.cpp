// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#include "notification_helper.h"
#include <nuski/core/process.h>
#ifdef _WIN32
#include <windows.h>

#include <mmsystem.h>
#endif
namespace fractureget {
NotificationHelper::NotificationHelper(nuski::EventLoop &loop, nuski::ui::ToastHost &host)
    : host_(host)
#ifdef __linux__
      ,
      bus_(loop), notification_(bus_,
                                [] {
                                    nuski::desktop::NotificationOptions opts;
                                    opts.appName = "FractureGet";
                                    return opts;
                                }())
#endif
{
    (void)loop;
}
nuski::desktop::DbusSession *NotificationHelper::bus() {
#ifdef __linux__
    return &bus_;
#else
    return nullptr;
#endif
}
void NotificationHelper::show(std::string title, std::string message) {
    auto deliver = [weak = host_, title, message](std::uint32_t id) {
        if (!id)
            weak.invoke([&](auto &host) { host.show(title, message); });
    };
#ifdef __linux__
    nuski::desktop::NotificationRequest request;
    request.title = title;
    request.body = message;
    request.suppressSound = true;
    if (notification_.send(std::move(request), deliver))
        return;
#endif
    deliver(0);
}
bool NotificationHelper::play(const std::filesystem::path &wav) {
    std::error_code ec;
    if (wav.extension() != ".wav" || !std::filesystem::is_regular_file(wav, ec))
        return false;
#ifdef _WIN32
    return PlaySoundW(wav.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT) != 0;
#elif defined(__APPLE__)
    return nuski::core::Process::spawnDetached("afplay", {wav.string()});
#else
    return nuski::core::Process::spawnDetached("paplay", {wav.string()}) ||
           nuski::core::Process::spawnDetached("aplay", {"-q", wav.string()});
#endif
}
} // namespace fractureget
