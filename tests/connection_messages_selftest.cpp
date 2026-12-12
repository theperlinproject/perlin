#include "client/selftest/Check.hpp"
#include "client/ui/ConnectionMessages.hpp"

int main() {
    perlin::selftest::Checker t("connection_messages_selftest");
    using perlin::friends::ListResult;
    using perlin::ui::ConnectionFailureMessage;
    using perlin::ui::FriendsFailureMessage;
    using perlin::ui::RealmsListFailureMessage;
    t.Check(ConnectionFailureMessage(
                "sign-in failed: cannot reach Microsoft sign-in (Could not establish connection)") ==
                "Check your internet connection and try signing in again.",
            "network sign-in recovery");
    t.Check(ConnectionFailureMessage("online login failed: the sign-in code expired before it was entered") ==
                "The sign-in code expired. Try again to get a new code.",
            "expired sign-in code recovery");
    t.Check(ConnectionFailureMessage("handshake timed out in state 5").contains("The connection timed out."),
            "connection timeout");
    t.Check(FriendsFailureMessage(ListResult::SignInFailed,
                                  "cannot reach login.live.com (Could not establish connection)") ==
                "Check your internet connection and try signing in again.",
            "friends sign-in network recovery");
    t.Check(FriendsFailureMessage(ListResult::SignInFailed, "no saved login") ==
                "Try signing in again with your Microsoft account.",
            "missing saved login recovery");
    t.Check(FriendsFailureMessage(ListResult::Unreachable, "").contains("Check your internet connection"),
            "friends service unreachable");
    t.Check(FriendsFailureMessage(ListResult::AccessDenied, "HTTP 403")
                .contains("Check your Xbox privacy settings"),
            "friends service access denied");
    t.Check(FriendsFailureMessage(ListResult::ServiceError, "HTTP 500") ==
                "Couldn't load your Xbox friends. Try refreshing in a moment.",
            "friends service error");
    t.Check(RealmsListFailureMessage("could not reach Realms").contains("Check your internet connection"),
            "Realms service unreachable");
    t.Check(RealmsListFailureMessage("Realms answered HTTP 401: Unauthorized").starts_with("Sign in again"),
            "Realms asks for another sign-in when authorization expires");
    t.Check(
        RealmsListFailureMessage("Realms answered HTTP 403").contains("Check your Xbox multiplayer settings"),
        "Realms explains access denied");
    t.Check(RealmsListFailureMessage("Realms answered HTTP 500: internal detail") ==
                "Couldn't load your Realms. Try refreshing in a moment.",
            "Realms service error");

    return t.Finish();
}
