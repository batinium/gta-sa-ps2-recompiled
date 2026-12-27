// [sa] RetroAchievements: where the sign-in token is kept (docs/ACHIEVEMENTS.md "Token store"). The launcher and the game are two
// programs that open the same store and see the same token. The PASSWORD is never stored anywhere: only the token and the user
// name. Neither ever goes to sa.ini, launcher.ini, a log, a report, a capture or a backup (tests/achievements, tools/achievements_net_check.py).
//
// Where it lives, per platform (Kind::Auto):
//   Windows   a file sealed with DPAPI (CryptProtectData, this user only, no prompt), in the achievements folder
//   macOS     a file, mode 0600, in a folder of mode 0700 (see "Why not the Keychain on a Mac" in docs/ACHIEVEMENTS.md)
//   iOS       the Keychain (kSecClassGenericPassword, available after the first unlock, this app only: the launcher and the game are one app there)
//   Android   a file sealed by an AES key in the Android Keystore (the key never leaves the Keystore), private to the app
//   Linux     the Secret Service through `secret-tool` when it is installed and answers, else a file, mode 0600
// Standard C++ plus the platform's own calls; no game headers.
#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace core::ach
{
    struct Credentials
    {
        std::string user;  // the display name RetroAchievements knows (not secret)
        std::string token; // SECRET: the connect token; wiped by wipeCredentials
    };
    void wipeCredentials(Credentials &c);

    enum class StoreKind
    {
        Auto,          // the platform's choice (above)
        PlainFile,     // mode 0600 file (the fallback everywhere; tests use it)
        SealedFile,    // a file sealed by the platform (DPAPI, the Android Keystore) when a sealer exists, else PlainFile
        SecretService, // Linux `secret-tool`
        Keychain,      // Apple Keychain (iOS; a Mac can ask for it)
    };
    const char *storeKindName(StoreKind k);

    // What a platform that seals the file supplies (Android: LauncherBridge -> the Keystore; Windows: built in). seal / unseal
    // return false on failure; nothing is then written.
    struct Sealer
    {
        std::function<bool(const std::string &plain, std::string &sealed)> seal;
        std::function<bool(const std::string &sealed, std::string &plain)> unseal;
    };
    void setSealer(Sealer s); // Android: once at start

    // Shared Android accounts must never read or write legacy plaintext token files.
    enum class SealPolicy { PlatformDefault, Required };
    bool tokenSealingAvailable();

    class TokenStore
    {
    public:
        // `dir`: the folder of the achievements files in the data home (created, mode 0700, when needed). `kind` Auto = see above.
        explicit TokenStore(std::filesystem::path dir, StoreKind kind = StoreKind::Auto, std::string service = {},
                            SealPolicy policy = SealPolicy::PlatformDefault);
        bool load(Credentials &out) const;       // false: nothing stored (or unreadable): the player is signed out
        bool save(const Credentials &c) const;   // false: could not be kept safely (nothing is written in a weaker place)
        bool erase() const;                      // sign out: every place this store may have used is cleared
        bool exists() const;                     // a token is stored (does not unseal it)
        StoreKind kind() const { return kind_; } // what Auto turned into
        std::filesystem::path file() const { return dir_ / "token.dat"; }

    private:
        std::filesystem::path dir_;
        StoreKind kind_;
        std::string service_;
        SealPolicy policy_;
    };
}
