#pragma once

#include "client/systems/i18n/Lang.hpp"
#include "network/Friends.hpp"

#include <string_view>

namespace perlin::ui {
    inline std::string SignInFailureMessage(std::string_view error) {
        using i18n::TrOr;
        if (error.starts_with("cannot reach "))
            return TrOr("perlin.sign_in.unreachable",
                        "Check your internet connection and try signing in again.");
        if (error == "the sign-in code expired before it was entered")
            return TrOr("perlin.sign_in.expired_code",
                        "The sign-in code expired. Try again to get a new code.");
        if (error == "sign-in cancelled")
            return TrOr("perlin.sign_in.cancelled", "Sign-in was cancelled. Try again when you're ready.");
        if (error.starts_with("this Microsoft account has no Xbox profile yet"))
            return TrOr("perlin.sign_in.no_xbox_profile",
                        "Create an Xbox profile at xbox.com, then sign in again.");
        if (error.contains("Microsoft family settings") || error.contains("adult verification") ||
            error.contains("Microsoft family group"))
            return TrOr("perlin.sign_in.family",
                        "Ask your Microsoft family organizer to review your account's Xbox settings.");
        if (error == "this Xbox account has been banned")
            return TrOr("perlin.sign_in.banned", "This Xbox account has been banned.");
        if (error == "Xbox Live is not available in your country")
            return TrOr("perlin.sign_in.region", "Xbox Live is unavailable in your country.");
        if (error.starts_with("this account's Xbox profile needs attention"))
            return TrOr("perlin.sign_in.profile",
                        "Review your Xbox profile at account.xbox.com and try again.");
        return TrOr("perlin.sign_in.retry", "Try signing in again with your Microsoft account.");
    }

    inline std::string ConnectionFailureMessage(std::string_view error) {
        using i18n::TrOr;
        for (const std::string_view prefix : {"sign-in failed: ", "online login failed: "}) {
            if (error.starts_with(prefix))
                return SignInFailureMessage(error.substr(prefix.size()));
        }
        if (error.starts_with("transport: cannot resolve "))
            return TrOr("perlin.disconnect.address",
                        "The server address couldn't be found. Check the address and try again.");
        if (error.starts_with("handshake timed out"))
            return TrOr("perlin.disconnect.timeout",
                        "The connection timed out. Check that the server is online and try again.");
        if (error.starts_with("resource pack download failed"))
            return TrOr("perlin.disconnect.packs",
                        "The server's resource packs couldn't be downloaded. Try joining again.");
        if (error.starts_with("transport: ") || error == "failed to send RequestNetworkSettings")
            return TrOr("perlin.disconnect.transport",
                        "Check the server address and your internet connection, then try again.");
        return TrOr("perlin.disconnect.retry",
                    "Try joining again. Check the Perlin log if the problem continues.");
    }

    inline std::string FriendsFailureMessage(friends::ListResult result, std::string_view error) {
        using i18n::TrOr;
        switch (result) {
        case friends::ListResult::SignInFailed:
            return SignInFailureMessage(error);
        case friends::ListResult::Unreachable:
            return TrOr("perlin.friends.unreachable",
                        "Couldn't reach Xbox friends. Check your internet connection and refresh.");
        case friends::ListResult::AccessDenied:
            return TrOr("perlin.friends.access_denied",
                        "Xbox denied access to your friends list. Check your Xbox privacy settings.");
        case friends::ListResult::ServiceError:
            return TrOr("perlin.friends.failed",
                        "Couldn't load your Xbox friends. Try refreshing in a moment.");
        case friends::ListResult::Success:
            return {};
        }
        return {};
    }

    inline std::string RealmsListFailureMessage(std::string_view error) {
        using i18n::TrOr;
        if (error == "could not reach Realms")
            return TrOr("perlin.realms.unreachable",
                        "Couldn't reach Realms. Check your internet connection and refresh.");
        if (error == "Realms answered HTTP 401" || error.starts_with("Realms answered HTTP 401:"))
            return TrOr("perlin.realms.sign_in",
                        "Sign in again with your Microsoft account to refresh your Realms list.");
        if (error == "Realms answered HTTP 403" || error.starts_with("Realms answered HTTP 403:"))
            return TrOr("perlin.realms.access_denied",
                        "Realms denied access. Check your Xbox multiplayer settings.");
        return TrOr("perlin.realms.failed", "Couldn't load your Realms. Try refreshing in a moment.");
    }
}
