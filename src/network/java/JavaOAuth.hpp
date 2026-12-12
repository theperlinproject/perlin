#pragma once
#include <string>
#include <string_view>
#include <utility>

namespace perlin::java {
    inline constexpr std::string_view kJavaAppId = "00000000402b5328";
    inline constexpr std::string_view kJavaTitleId = "1794566092";
    // Java authentication uses one Live Connect public client identity. Saved
    // refresh tokens issued to other identities must not be reused.
    inline std::string OAuthForm(std::string_view value) {
        constexpr char hex[] = "0123456789ABCDEF";
        std::string out;
        for (unsigned char c : value) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                c == '_' || c == '.' || c == '~')
                out += char(c);
            else {
                out += '%';
                out += hex[c >> 4];
                out += hex[c & 15];
            }
        }
        return out;
    }
    struct OAuthRequest {
        std::string host, path, body;
    };
    struct OAuthClient {
        static std::string Scope() {
            return "service::user.auth.xboxlive.com::MBI_SSL";
        }
        static OAuthRequest DeviceCode() {
            return {"login.live.com", "/oauth20_connect.srf",
                    "client_id=" + OAuthForm(kJavaAppId) + "&scope=" + OAuthForm(Scope()) +
                        "&response_type=device_code"};
        }
        static OAuthRequest Poll(std::string_view code) {
            return Token("grant_type=urn%3Aietf%3Aparams%3Aoauth%3Agrant-type%3Adevice_code&client_id=" +
                         OAuthForm(kJavaAppId) + "&device_code=" + OAuthForm(code));
        }
        static OAuthRequest Refresh(std::string_view token) {
            return Token("grant_type=refresh_token&client_id=" + OAuthForm(kJavaAppId) +
                         "&refresh_token=" + OAuthForm(token) + "&scope=" + OAuthForm(Scope()));
        }
        static std::string RpsTicket(std::string_view token) {
            return "t=" + std::string(token);
        }

    private:
        static OAuthRequest Token(std::string body) {
            return {"login.live.com", "/oauth20_token.srf", std::move(body)};
        }
    };
    inline std::string DeviceVerificationUrl(std::string url) {
        // Older Microsoft responses may contain the HTTP version of their code page.
        if (url == "http://www.microsoft.com/link" || url == "http://microsoft.com/link" ||
            url == "http://www.microsoft.com/devicelogin" || url == "http://microsoft.com/devicelogin")
            url.insert(4, "s");
        if (!url.starts_with("https://"))
            return {};
        const auto end = url.find_first_of("/?#", 8);
        const auto host = std::string_view(url).substr(8, end == std::string::npos ? end : end - 8);
        if (host != "www.microsoft.com" && host != "microsoft.com" && host != "login.live.com" &&
            host != "login.microsoftonline.com" && host != "aka.ms")
            return {};
        return url;
    }
}
