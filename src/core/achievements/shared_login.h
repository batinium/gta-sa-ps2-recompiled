// A player can opt into one sign-in across supported titles. Each login gets an immutable location.
// A stale process can neither adopt another player's key nor sign that player out.
#pragma once

#include "core/achievements/store.h"

#include <filesystem>
#include <string>
#include <utility>

namespace core::ach
{
    class SharedLogin
    {
        using Path = std::filesystem::path;
        Path root_;
        SealPolicy policy_;
        std::string key_;
        std::string active() const;
        TokenStore store(const std::string &key, StoreKind kind) const
        {
            return TokenStore(root_ / key, kind, "DiscTailor-" + key, policy_);
        }
    public:
        SharedLogin(Path root, SealPolicy policy) : root_(std::move(root)), policy_(policy) {}
        SharedLogin detached() const { return SharedLogin(root_, policy_); }
        bool available() const { return root_.is_absolute() && (policy_ != SealPolicy::Required || tokenSealingAvailable()); }
        bool linked() const { return !key_.empty(); }
        bool current() const { return !linked() || active() == key_; }

        // A refusal belongs to one immutable login, never to the next person who signs in.
        bool refused() const;
        void markRefused() const;

        // Local sign-ins always win. Never migrate or copy a player's previous token.
        bool attach(TokenStore &target, std::string &name);

        bool publish(TokenStore &target, const Credentials &c);

        bool revoke(TokenStore &target);
    };
}
