// Serialize the short playtime migration and import operations across processes.
// Keep the lock file in place: removing it could let two processes lock different files.
#pragma once

#include <chrono>
#include <filesystem>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace sa_util::playtime
{
    class MetadataLock
    {
      public:
        explicit MetadataLock(const std::filesystem::path &dir)
        {
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            if (ec)
                return;
            const auto file = dir / ".lock";
            // A suspended process must not hold up game startup indefinitely.
            for (int i = 0; i < 50; ++i)
            {
#ifdef _WIN32
                handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle != INVALID_HANDLE_VALUE)
                    return;
                if (GetLastError() != ERROR_SHARING_VIOLATION)
                    return;
#else
                fd = open(file.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
                if (fd < 0)
                    return;
                if (flock(fd, LOCK_EX | LOCK_NB) == 0)
                    return;
                const int error = errno;
                close(fd);
                fd = -1;
                if (error != EWOULDBLOCK && error != EAGAIN && error != EINTR)
                    return;
#endif
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }

        MetadataLock(const MetadataLock &) = delete;
        MetadataLock &operator=(const MetadataLock &) = delete;
        ~MetadataLock()
        {
#ifdef _WIN32
            if (handle != INVALID_HANDLE_VALUE)
                CloseHandle(handle);
#else
            if (fd >= 0)
                close(fd);
#endif
        }

        explicit operator bool() const
        {
#ifdef _WIN32
            return handle != INVALID_HANDLE_VALUE;
#else
            return fd >= 0;
#endif
        }

      private:
#ifdef _WIN32
        HANDLE handle = INVALID_HANDLE_VALUE;
#else
        int fd = -1;
#endif
    };
}
