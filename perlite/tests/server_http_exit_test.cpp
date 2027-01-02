#include "network/http/Http.hpp"

#include <httplib.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    struct TrustedText : httplib::ClientImpl {
        static std::string Read() {
            httplib::ClientImpl client("localhost");
            perlin::http::TrustAfterRedirect(client);
            return client.*(&TrustedText::ca_cert_pem_);
        }
    };

    // The key refresh may still start a request while the process ends.
    struct RequestAtExit {
        std::string before;

        ~RequestAtExit() {
            if (TrustedText::Read() == before)
                return;
            std::fputs("FAIL: the trusted roots are gone before the last request\n", stderr);
            std::_Exit(1);
        }
    };
}

int main() {
    static RequestAtExit last;
    last.before = TrustedText::Read();
    return 0;
}
