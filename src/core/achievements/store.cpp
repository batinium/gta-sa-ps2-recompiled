// [sa] See core/achievements/store.h and docs/ACHIEVEMENTS.md "Token store".
#include "core/achievements/store.h"
#include "core/achievements/client.h" // product

#include "util/file_io.h"
#include "util/https.h" // wipe
#include "util/spawn.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <system_error>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

namespace core::ach
{
    namespace fs = std::filesystem;
    namespace
    {
        std::mutex g_sealerMutex;
        Sealer g_sealer;

        [[maybe_unused]] bool hasSealer() // (Windows seals with DPAPI)
        {
            std::lock_guard<std::mutex> lk(g_sealerMutex);
            return g_sealer.seal && g_sealer.unseal;
        }

        // "RA1\n<user>\n<token>\n"
        bool encodeCredentials(const Credentials &c, std::string &out)
        {
            auto plain = [](const std::string &s) { return !s.empty() && s.size() < 256 && std::none_of(s.begin(), s.end(), [](unsigned char ch) { return ch < 0x20 || ch == 0x7F; }); };
            if (!plain(c.user) || !plain(c.token))
                return false;
            out = "RA1\n" + c.user + "\n" + c.token + "\n";
            return true;
        }
        bool decodeCredentials(const std::string &text, Credentials &c)
        {
            if (text.compare(0, 4, "RA1\n") != 0)
                return false;
            const size_t u = text.find('\n', 4);
            const size_t t = u == std::string::npos ? u : text.find('\n', u + 1);
            if (u == std::string::npos || t == std::string::npos || u == 4 || t == u + 1)
                return false;
            c.user = text.substr(4, u - 4);
            c.token = text.substr(u + 1, t - u - 1);
            return true;
        }

        // ---- the file (mode 0600 in a folder of mode 0700; created with that mode: it is never readable by others, not even briefly) ----
        bool writeSecretFile(const fs::path &file, const std::string &bytes)
        {
            std::error_code ec;
            fs::create_directories(file.parent_path(), ec);
#if defined(_WIN32)
            return sa_util::writeFileAtomic(file, bytes); // %LOCALAPPDATA% is the user's own: the folder's rights are the user's only
#else
            ::chmod(file.parent_path().c_str(), 0700);
            const fs::path tmp = file.string() + ".tmp";
            ::unlink(tmp.c_str());
            const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
            if (fd < 0)
                return false;
            bool ok = true;
            size_t off = 0;
            while (ok && off < bytes.size())
            {
                const ssize_t w = ::write(fd, bytes.data() + off, bytes.size() - off);
                ok = w > 0;
                off += ok ? static_cast<size_t>(w) : 0;
            }
            ok = ok && ::fsync(fd) == 0;
            ::close(fd);
            if (!ok || ::rename(tmp.c_str(), file.c_str()) != 0)
            {
                ::unlink(tmp.c_str());
                return false;
            }
            ::chmod(file.c_str(), 0600);
            return true;
#endif
        }

        // ---- the sealers ----------------------------------------------------------------------------------------------------------
        bool seal(const std::string &plain, std::string &sealed)
        {
#if defined(_WIN32)
            DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE *>(const_cast<char *>(plain.data()))}, out{};
            if (!CryptProtectData(&in, std::wstring(product().begin(), product().end()).append(L" RetroAchievements").c_str(), nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
                return false;
            sealed.assign(reinterpret_cast<char *>(out.pbData), out.cbData);
            LocalFree(out.pbData);
            return true;
#else
            std::lock_guard<std::mutex> lk(g_sealerMutex);
            return g_sealer.seal && g_sealer.seal(plain, sealed);
#endif
        }
        bool unseal(const std::string &sealed, std::string &plain)
        {
#if defined(_WIN32)
            DATA_BLOB in{static_cast<DWORD>(sealed.size()), reinterpret_cast<BYTE *>(const_cast<char *>(sealed.data()))}, out{};
            if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
                return false;
            plain.assign(reinterpret_cast<char *>(out.pbData), out.cbData);
            SecureZeroMemory(out.pbData, out.cbData);
            LocalFree(out.pbData);
            return true;
#else
            std::lock_guard<std::mutex> lk(g_sealerMutex);
            return g_sealer.unseal && g_sealer.unseal(sealed, plain);
#endif
        }

        // ---- the Secret Service (Linux): `secret-tool`, the secret on its standard input / output only ---------------------------------
        std::vector<std::string> secretTool(std::vector<std::string> a, const std::string &service)
        {
            a.insert(a.end(), {"service", service, "account", "retroachievements"});
            return a;
        }
        [[maybe_unused]] bool secretToolAnswers([[maybe_unused]] const std::string &service)
        {
#if defined(__linux__)
            const std::vector<std::string> a = secretTool({"secret-tool", "lookup"}, service);
            const sa_spawn::Output o = sa_spawn::run(a, "", 4096, 5);
            return o.spawned && !o.timedOut; // exit 1 with no output = "not found", which is an answer; no D-Bus shows as an exit 1 too, a save then fails and the file is used
#else
            return false;
#endif
        }
        bool secretStore(const std::string &text, const std::string &service)
        {
            const std::vector<std::string> a = secretTool({"secret-tool", "store", "--label=" + service + " RetroAchievements"}, service);
            std::string in = text;
            const sa_spawn::Output o = sa_spawn::run(a, in, 4096, 10);
            sa_https::wipe(in);
            return o.spawned && !o.timedOut && o.exitCode == 0;
        }
        bool secretLoad(std::string &text, const std::string &service)
        {
            const std::vector<std::string> a = secretTool({"secret-tool", "lookup"}, service);
            const sa_spawn::Output o = sa_spawn::run(a, "", 4096, 10);
            if (!o.spawned || o.timedOut || o.exitCode != 0 || o.bytes.empty())
                return false;
            text = o.bytes;
            return true;
        }
        void secretClear(const std::string &service)
        {
            const std::vector<std::string> a = secretTool({"secret-tool", "clear"}, service);
            sa_spawn::run(a, "", 4096, 10);
        }

        // ---- the Apple Keychain -----------------------------------------------------------------------------------------------------
#if defined(__APPLE__)
        CFMutableDictionaryRef keychainQuery()
        {
            CFMutableDictionaryRef q = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
            CFStringRef service = CFStringCreateWithCString(nullptr, ("io.github.batinium." + product() + ".RetroAchievements").c_str(), kCFStringEncodingUTF8);
            CFStringRef account = CFStringCreateWithCString(nullptr, "token", kCFStringEncodingUTF8);
            CFDictionarySetValue(q, kSecAttrService, service);
            CFDictionarySetValue(q, kSecAttrAccount, account);
            CFRelease(service);
            CFRelease(account);
            return q;
        }
        bool keychainStore(const std::string &text)
        {
            CFMutableDictionaryRef del = keychainQuery();
            SecItemDelete(del);
            CFRelease(del);
            CFMutableDictionaryRef add = keychainQuery();
            CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(text.data()), static_cast<CFIndex>(text.size()));
            CFDictionarySetValue(add, kSecValueData, data);
            CFDictionarySetValue(add, kSecAttrAccessible, kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly); // not in a backup, not on another device
            const OSStatus st = SecItemAdd(add, nullptr);
            CFRelease(data);
            CFRelease(add);
            return st == errSecSuccess;
        }
        bool keychainLoad(std::string &text)
        {
            CFMutableDictionaryRef q = keychainQuery();
            CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
            CFDictionarySetValue(q, kSecMatchLimit, kSecMatchLimitOne);
            CFTypeRef result = nullptr;
            const OSStatus st = SecItemCopyMatching(q, &result);
            CFRelease(q);
            if (st != errSecSuccess || !result)
                return false;
            CFDataRef data = static_cast<CFDataRef>(result);
            text.assign(reinterpret_cast<const char *>(CFDataGetBytePtr(data)), static_cast<size_t>(CFDataGetLength(data)));
            CFRelease(result);
            return true;
        }
        void keychainClear()
        {
            CFMutableDictionaryRef q = keychainQuery();
            SecItemDelete(q);
            CFRelease(q);
        }
#endif
    } // namespace

    bool tokenSealingAvailable()
    {
#if defined(_WIN32)
        return true;
#else
        return hasSealer();
#endif
    }

    void wipeCredentials(Credentials &c)
    {
        sa_https::wipe(c.token);
        c.user.clear();
    }

    void setSealer(Sealer s)
    {
        std::lock_guard<std::mutex> lk(g_sealerMutex);
        g_sealer = std::move(s);
    }

    const char *storeKindName(StoreKind k)
    {
        static const char *const kNames[] = {"auto", "file-0600", "sealed-file", "secret-service", "keychain"};
        const size_t i = static_cast<size_t>(k);
        return i < sizeof kNames / sizeof kNames[0] ? kNames[i] : kNames[1];
    }

    TokenStore::TokenStore(fs::path dir, StoreKind kind, std::string service, SealPolicy policy) :
        dir_(std::move(dir)), kind_(kind), service_(service.empty() ? product() : std::move(service)), policy_(policy)
    {
        if (policy_ == SealPolicy::Required)
        {
            kind_ = StoreKind::SealedFile;
            return;
        }
        if (kind_ == StoreKind::Auto)
        {
#if defined(_WIN32) || defined(__ANDROID__)
            kind_ = StoreKind::SealedFile;
#elif defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
            kind_ = StoreKind::Keychain;
#elif defined(__linux__)
            kind_ = secretToolAnswers(service_) ? StoreKind::SecretService : StoreKind::PlainFile;
#else
            kind_ = StoreKind::PlainFile;
#endif
        }
        if (kind_ == StoreKind::SealedFile && !tokenSealingAvailable())
            kind_ = StoreKind::PlainFile; // no sealer registered (yet): the 0600 file in the app's private folder
#if !defined(__APPLE__)
        if (kind_ == StoreKind::Keychain)
            kind_ = StoreKind::PlainFile;
#endif
    }

    bool TokenStore::save(const Credentials &c) const
    {
        std::string text;
        if (!encodeCredentials(c, text))
            return false;
        bool ok = false;
        switch (kind_)
        {
        case StoreKind::SecretService:
            ok = secretStore(text, service_);
            if (ok)
            {
                std::error_code ec;
                fs::remove(file(), ec); // the file of an earlier fallback is gone
            }
            else if (service_ == product())
                ok = writeSecretFile(file(), "P" + text); // no keychain service after all: the 0600 file
            break;
        case StoreKind::SealedFile:
        {
            std::string sealed;
            ok = seal(text, sealed);
            if (ok && policy_ == SealPolicy::Required)
            {
                // A shared key is published only after the platform can open its own sealed value.
                std::string check;
                ok = !sealed.empty() && unseal(sealed, check) && check == text;
                sa_https::wipe(check);
            }
            ok = ok && writeSecretFile(file(), "S" + sealed);
            sa_https::wipe(sealed);
            break;
        }
        case StoreKind::Keychain:
#if defined(__APPLE__)
            ok = keychainStore(text);
#endif
            break;
        default:
            ok = writeSecretFile(file(), "P" + text);
            break;
        }
        sa_https::wipe(text);
        return ok;
    }

    bool TokenStore::load(Credentials &out) const
    {
        std::string text, raw;
        bool ok = false;
        if (kind_ == StoreKind::SecretService && secretLoad(text, service_))
            ok = true;
        else if (kind_ == StoreKind::Keychain)
        {
#if defined(__APPLE__)
            ok = keychainLoad(text);
#endif
        }
        if (!ok && kind_ != StoreKind::Keychain && sa_util::readFile(file(), raw) && raw.size() > 2)
        {
            if (raw[0] == 'P' && policy_ == SealPolicy::PlatformDefault)
            {
                text = raw.substr(1);
                ok = true;
            }
            else if (raw[0] == 'S' && tokenSealingAvailable())
                ok = unseal(raw.substr(1), text);
        }
        sa_https::wipe(raw);
        Credentials c;
        ok = ok && decodeCredentials(text, c);
        sa_https::wipe(text);
        if (!ok)
            return false;
        out = std::move(c);
        return true;
    }

    bool TokenStore::exists() const
    {
        if (policy_ == SealPolicy::Required)
            return tokenSealingAvailable() && sa_util::openRead(file()).get() == 'S';
        std::error_code ec;
        if (kind_ == StoreKind::Keychain || kind_ == StoreKind::SecretService)
        {
            Credentials c;
            const bool has = load(c);
            wipeCredentials(c);
            if (has || kind_ == StoreKind::Keychain)
                return has;
        }
        return fs::is_regular_file(file(), ec);
    }

    bool TokenStore::erase() const
    {
        std::error_code ec;
        fs::remove(file(), ec);
        fs::remove(file().string() + ".tmp", ec);
#if defined(__APPLE__)
        if (kind_ == StoreKind::Keychain) // only when this store uses it: a Mac's default never touches the Keychain
            keychainClear();
#endif
        if (kind_ == StoreKind::SecretService)
            secretClear(service_);
        return !fs::exists(file(), ec);
    }
}
