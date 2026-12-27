// See spawn.h.
#include "util/spawn.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <mutex>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace sa_spawn
{
    #if defined(_WIN32)
    Output run(const std::vector<std::string> &args, const std::string &stdinText, size_t maxOut, int timeoutSeconds, const std::atomic<bool> *cancel)
    {
        Output out;
        auto wide = [](const std::string &s) { return std::filesystem::u8path(s).wstring(); }; // UTF-8 to UTF-16 (the project's one way: util/u8path.h)
        if (args[0].empty())
            return out;
        const bool absolute = std::filesystem::u8path(args[0]).is_absolute(); // a full path: that file and no other (no search order)
        std::wstring cmd = absolute ? L"\"" + wide(args[0]) + L"\"" : wide(args[0].find('.') == std::string::npos ? args[0] + ".exe" : args[0]);
        for (size_t i = 1; i < args.size(); ++i)
            cmd += L" \"" + wide(args[i]) + L"\""; // only fixed words: no user text on this line
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr;
        if (!CreatePipe(&inR, &inW, &sa, 0) || !CreatePipe(&outR, &outW, &sa, 0))
            return out;
        SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inR;
        si.hStdOutput = outW;
        si.hStdError = nul;
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(absolute ? wide(args[0]).c_str() : nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(inR);
        CloseHandle(outW);
        if (nul != INVALID_HANDLE_VALUE)
            CloseHandle(nul);
        if (!ok)
        {
            CloseHandle(inW);
            CloseHandle(outR);
            return out;
        }
        out.spawned = true;
        DWORD wrote = 0;
        WriteFile(inW, stdinText.data(), static_cast<DWORD>(stdinText.size()), &wrote, nullptr);
        CloseHandle(inW);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds + 3);
        char buf[8192];
        for (;;)
        {
            DWORD avail = 0;
            if (!PeekNamedPipe(outR, nullptr, 0, nullptr, &avail, nullptr))
                break; // the pipe closed: curl ended
            if (avail)
            {
                DWORD got = 0;
                if (!ReadFile(outR, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) || !got)
                    break;
                out.bytes.append(buf, got);
                if (out.bytes.size() > maxOut)
                {
                    out.tooLarge = true;
                    TerminateProcess(pi.hProcess, 1);
                    break;
                }
            }
            else if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0 && !avail)
            {
                // ended: take what is left, then stop
                DWORD left = 0;
                if (PeekNamedPipe(outR, nullptr, 0, nullptr, &left, nullptr) && left)
                    continue;
                break;
            }
            if (cancel && cancel->load())
            {
                out.cancelled = true;
                TerminateProcess(pi.hProcess, 1);
                break;
            }
            if (std::chrono::steady_clock::now() > deadline)
            {
                out.timedOut = true;
                TerminateProcess(pi.hProcess, 1);
                break;
            }
        }
        WaitForSingleObject(pi.hProcess, 2000);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        out.exitCode = static_cast<int>(code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(outR);
        return out;
    }

    bool Fed::start(const std::vector<std::string> &args, const std::string &log)
    {
        finish();
        auto wide = [](const std::string &s) { return std::filesystem::u8path(s).wstring(); };
        std::wstring cmd;
        for (const std::string &a : args)
            cmd += (cmd.empty() ? L"\"" : L" \"") + wide(a) + L"\"";
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE inR = nullptr, inW = nullptr;
        if (!CreatePipe(&inR, &inW, nullptr, 1u << 20))
            return false;
        SetHandleInformation(inR, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        const HANDLE out = CreateFileW(wide(log).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inR;
        si.hStdOutput = out;
        si.hStdError = out;
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(wide(args[0]).c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(inR);
        if (out != INVALID_HANDLE_VALUE)
            CloseHandle(out);
        if (!ok)
        {
            CloseHandle(inW);
            return false;
        }
        CloseHandle(pi.hThread);
        m_process = reinterpret_cast<intptr_t>(pi.hProcess);
        m_input = reinterpret_cast<intptr_t>(inW);
        return true;
    }

    bool Fed::write(const void *data, size_t size)
    {
        const char *p = static_cast<const char *>(data);
        while (m_process && size > 0)
        {
            DWORD wrote = 0;
            if (!WriteFile(reinterpret_cast<HANDLE>(m_input), p, static_cast<DWORD>(std::min<size_t>(size, 1u << 20)), &wrote, nullptr) || !wrote)
                return false;
            p += wrote;
            size -= wrote;
        }
        return m_process != 0;
    }

    int Fed::finish()
    {
        if (!m_process)
            return -1;
        CloseHandle(reinterpret_cast<HANDLE>(m_input));
        const HANDLE process = reinterpret_cast<HANDLE>(m_process);
        m_process = 0;
        DWORD code = 1;
        WaitForSingleObject(process, INFINITE);
        GetExitCodeProcess(process, &code);
        CloseHandle(process);
        return static_cast<int>(code);
    }
    #else
    // [bully] Unless the game has a handler of its own that keeps it running and names the writer (src/debug/crash.cpp)
    static void ignoreClosedPipes()
    {
        struct sigaction now{};
        if (sigaction(SIGPIPE, nullptr, &now) == 0 && now.sa_handler == SIG_DFL)
            std::signal(SIGPIPE, SIG_IGN);
    }

    Output run(const std::vector<std::string> &args, const std::string &stdinText, size_t maxOut, int timeoutSeconds, const std::atomic<bool> *cancel)
    {
        Output out;
        static std::once_flag once;
        std::call_once(once, ignoreClosedPipes); // a curl that ended early must not kill the process
        int in[2] = {-1, -1}, op[2] = {-1, -1};
        if (pipe(in) != 0 || pipe(op) != 0)
            return out;
        for (int fd : {in[0], in[1], op[0], op[1]})
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, in[0], 0);
        posix_spawn_file_actions_adddup2(&fa, op[1], 1);
        posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
        std::vector<char *> argv;
        for (const std::string &a : args)
            argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        pid_t pid = 0;
        const int rc = posix_spawnp(&pid, args[0].c_str(), &fa, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&fa);
        close(in[0]);
        close(op[1]);
        if (rc != 0)
        {
            close(in[1]);
            close(op[0]);
            return out;
        }
        out.spawned = true;
        // the configuration in, then the pipe closed (curl reads to the end of the file)
        size_t off = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds + 3);
        while (off < stdinText.size())
        {
            const ssize_t w = write(in[1], stdinText.data() + off, stdinText.size() - off);
            if (w <= 0)
                break;
            off += static_cast<size_t>(w);
        }
        close(in[1]);
        char buf[8192];
        for (;;)
        {
            pollfd p{op[0], POLLIN, 0};
            const int pr = poll(&p, 1, 50);
            if (pr > 0)
            {
                const ssize_t n = read(op[0], buf, sizeof(buf));
                if (n <= 0)
                    break; // curl closed its output
                out.bytes.append(buf, static_cast<size_t>(n));
                if (out.bytes.size() > maxOut)
                {
                    out.tooLarge = true;
                    kill(pid, SIGKILL);
                    break;
                }
            }
            if (cancel && cancel->load())
            {
                out.cancelled = true;
                kill(pid, SIGKILL);
                break;
            }
            if (std::chrono::steady_clock::now() > deadline)
            {
                out.timedOut = true;
                kill(pid, SIGKILL);
                break;
            }
        }
        close(op[0]);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        out.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        return out;
    }

    bool Fed::start(const std::vector<std::string> &args, const std::string &log)
    {
        finish();
        static std::once_flag once;
        std::call_once(once, ignoreClosedPipes); // a program that ended early: an error from write, not the end of the game
        int in[2] = {-1, -1};
        if (pipe(in) != 0)
            return false;
        for (int fd : in)
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, in[0], 0);
        posix_spawn_file_actions_addopen(&fa, 1, log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        posix_spawn_file_actions_adddup2(&fa, 1, 2);
        std::vector<char *> argv;
        for (const std::string &a : args)
            argv.push_back(const_cast<char *>(a.c_str()));
        argv.push_back(nullptr);
        pid_t pid = 0;
        const int rc = posix_spawn(&pid, args[0].c_str(), &fa, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&fa);
        close(in[0]);
        if (rc != 0)
        {
            close(in[1]);
            return false;
        }
        m_process = pid;
        m_input = in[1];
        return true;
    }

    bool Fed::write(const void *data, size_t size)
    {
        const char *p = static_cast<const char *>(data);
        while (m_process && size > 0)
        {
            const ssize_t n = ::write(static_cast<int>(m_input), p, size);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return false;
            p += n;
            size -= static_cast<size_t>(n);
        }
        return m_process != 0;
    }

    int Fed::finish()
    {
        if (!m_process)
            return -1;
        close(static_cast<int>(m_input));
        const pid_t pid = static_cast<pid_t>(m_process);
        m_process = 0;
        int status = 0;
        while (waitpid(pid, &status, 0) < 0)
            if (errno != EINTR)
                return -1;
        return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    }
    #endif
}
